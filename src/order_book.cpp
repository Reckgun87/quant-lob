#include "quant_lob/order_book.hpp"

#include <bit>
#include <memory>
#include <new>

namespace quant_lob {

namespace {

inline void set_bit(std::vector<std::uint64_t>& bits, std::uint64_t i) noexcept {
    bits[i >> 6] |= (std::uint64_t{1} << (i & 63));
}

inline void clear_bit(std::vector<std::uint64_t>& bits, std::uint64_t i) noexcept {
    bits[i >> 6] &= ~(std::uint64_t{1} << (i & 63));
}

inline bool test_bit(const std::vector<std::uint64_t>& bits, std::uint64_t i) noexcept {
    return (bits[i >> 6] >> (i & 63)) & 1u;
}

// Highest index <= from with a set bit, or 0 if none (price 0 is never used).
std::uint64_t highest_set_at_or_below(const std::vector<std::uint64_t>& bits,
                                      std::uint64_t from) noexcept {
    std::size_t word = static_cast<std::size_t>(from >> 6);
    if (word >= bits.size()) {
        word = bits.size() - 1;
        from = (static_cast<std::uint64_t>(word) << 6) + 63;
    }
    const unsigned offset = static_cast<unsigned>(from & 63);
    std::uint64_t w = bits[word] & (~std::uint64_t{0} >> (63 - offset));
    for (;;) {
        if (w != 0) {
            return (static_cast<std::uint64_t>(word) << 6) +
                   static_cast<std::uint64_t>(63 - std::countl_zero(w));
        }
        if (word == 0) return 0;
        w = bits[--word];
    }
}

// Lowest index >= from with a set bit, or (max_price + 1) if none.
std::uint64_t lowest_set_at_or_above(const std::vector<std::uint64_t>& bits,
                                     std::uint64_t from, std::uint64_t max_price) noexcept {
    if (from > max_price) return max_price + 1;
    std::size_t word = static_cast<std::size_t>(from >> 6);
    const unsigned offset = static_cast<unsigned>(from & 63);
    std::uint64_t w = bits[word] & (~std::uint64_t{0} << offset);
    for (;;) {
        if (w != 0) {
            const std::uint64_t result =
                (static_cast<std::uint64_t>(word) << 6) +
                static_cast<std::uint64_t>(std::countr_zero(w));
            return result > max_price ? max_price + 1 : result;
        }
        if (++word >= bits.size()) return max_price + 1;
        w = bits[word];
    }
}

}  // namespace

OrderBook::OrderBook(std::uint64_t max_price_ticks, PoolAllocator<Order> alloc,
                     std::uint64_t max_levels)
    : max_price_(max_price_ticks),
      alloc_(alloc),
      level_pool_(sizeof(PriceLevel), max_levels),
      level_alloc_(&level_pool_),
      levels_(max_price_ticks + 1, nullptr),
      bid_bits_(static_cast<std::size_t>(max_price_ticks / 64) + 2, 0),
      ask_bits_(static_cast<std::size_t>(max_price_ticks / 64) + 2, 0),
      best_bid_(0),
      best_ask_(max_price_ticks + 1) {}

OrderBook::~OrderBook() {
    for (PriceLevel* level : levels_) {
        if (level) {
            std::destroy_at(level);
            level_alloc_.deallocate(level, 1);
        }
    }
}

PriceLevel* OrderBook::get_or_create_level(std::uint64_t price) noexcept {
    if (price == 0 || price > max_price_) return nullptr;
    PriceLevel*& level = levels_[static_cast<std::size_t>(price)];
    if (!level) {
        try {
            level = level_alloc_.allocate(1);
            std::construct_at(level, price, alloc_);
        } catch (...) {
            return nullptr;  // level pool exhausted
        }
    }
    return level;
}

void OrderBook::set_bid_bit(std::uint64_t price) noexcept { set_bit(bid_bits_, price); }
void OrderBook::clear_bid_bit(std::uint64_t price) noexcept { clear_bit(bid_bits_, price); }
void OrderBook::set_ask_bit(std::uint64_t price) noexcept { set_bit(ask_bits_, price); }
void OrderBook::clear_ask_bit(std::uint64_t price) noexcept { clear_bit(ask_bits_, price); }

std::uint64_t OrderBook::highest_bid_at_or_below(std::uint64_t price) const noexcept {
    return highest_set_at_or_below(bid_bits_, price);
}

std::uint64_t OrderBook::lowest_ask_at_or_above(std::uint64_t price) const noexcept {
    return lowest_set_at_or_above(ask_bits_, price, max_price_);
}

void OrderBook::refresh_best_bid(std::uint64_t changed_price) noexcept {
    PriceLevel* level = levels_[static_cast<std::size_t>(changed_price)];
    if (level && !level->empty()) {
        if (changed_price > best_bid_) best_bid_ = changed_price;
        return;
    }
    // The changed level is empty (bit already cleared by caller).
    if (changed_price == best_bid_) {
        best_bid_ = changed_price > 1 ? highest_bid_at_or_below(changed_price - 1) : 0;
    }
}

void OrderBook::refresh_best_ask(std::uint64_t changed_price) noexcept {
    PriceLevel* level = levels_[static_cast<std::size_t>(changed_price)];
    if (level && !level->empty()) {
        if (changed_price < best_ask_) best_ask_ = changed_price;
        return;
    }
    if (changed_price == best_ask_) {
        best_ask_ = lowest_ask_at_or_above(changed_price + 1);
    }
}

void OrderBook::link_order(Order* order) noexcept {
    PriceLevel* level = levels_[static_cast<std::size_t>(order->price)];
    level->push_back(order);
    if (order->side == Side::Buy) {
        set_bid_bit(order->price);
        refresh_best_bid(order->price);
    } else {
        set_ask_bit(order->price);
        refresh_best_ask(order->price);
    }
    ++total_orders_;
    ++sequence_;
}

void OrderBook::unlink_order(Order* order) noexcept {
    PriceLevel* level = levels_[static_cast<std::size_t>(order->price)];
    level->remove(order);
    const bool emptied = level->empty();
    if (order->side == Side::Buy) {
        if (emptied) clear_bid_bit(order->price);
        refresh_best_bid(order->price);
    } else {
        if (emptied) clear_ask_bit(order->price);
        refresh_best_ask(order->price);
    }
    --total_orders_;
    ++sequence_;
}

std::uint64_t OrderBook::add_order(std::uint64_t client_id, std::uint64_t price,
                                   std::uint64_t qty, Side side,
                                   std::uint64_t timestamp_ns) {
    if (price == 0 || price > max_price_ || qty == 0) return 0;
    PriceLevel* level = get_or_create_level(price);
    if (!level) return 0;

    const std::uint64_t order_id = next_order_id_++;
    try {
        level->emplace(order_id, client_id, price, qty, side,
                                      OrderType::Limit, timestamp_ns);
        if (side == Side::Buy) {
            set_bid_bit(price);
            refresh_best_bid(price);
        } else {
            set_ask_bit(price);
            refresh_best_ask(price);
        }
        ++total_orders_;
        ++sequence_;
        return order_id;
    } catch (...) {
        return 0;  // order pool exhausted
    }
}

std::uint64_t OrderBook::bid_volume() const noexcept {
    if (best_bid_ == 0) return 0;
    PriceLevel* level = levels_[static_cast<std::size_t>(best_bid_)];
    return level ? level->volume() : 0;
}

std::uint64_t OrderBook::ask_volume() const noexcept {
    if (best_ask_ > max_price_) return 0;
    PriceLevel* level = levels_[static_cast<std::size_t>(best_ask_)];
    return level ? level->volume() : 0;
}

std::vector<OrderBook::DepthLevel> OrderBook::bid_depth(std::uint64_t levels) const {
    std::vector<DepthLevel> result;
    if (levels == 0 || best_bid_ == 0) return result;
    result.reserve(static_cast<std::size_t>(levels));

    std::uint64_t price = best_bid_;
    while (price > 0 && result.size() < levels) {
        const PriceLevel* level = levels_[static_cast<std::size_t>(price)];
        if (level && !level->empty()) {
            result.push_back({price, level->volume(), level->order_count()});
            if (result.size() == levels) break;
        }
        price = price - 1 > 0 ? highest_bid_at_or_below(price - 1) : 0;
    }
    return result;
}

std::vector<OrderBook::DepthLevel> OrderBook::ask_depth(std::uint64_t levels) const {
    std::vector<DepthLevel> result;
    if (levels == 0 || best_ask_ > max_price_) return result;
    result.reserve(static_cast<std::size_t>(levels));

    std::uint64_t price = best_ask_;
    while (price <= max_price_ && result.size() < levels) {
        const PriceLevel* level = levels_[static_cast<std::size_t>(price)];
        if (level && !level->empty()) {
            result.push_back({price, level->volume(), level->order_count()});
            if (result.size() == levels) break;
        }
        price = lowest_ask_at_or_above(price + 1);
    }
    return result;
}

}  // namespace quant_lob
