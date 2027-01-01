#include "quant_lob/order_book.hpp"
#include <algorithm>

namespace quant_lob {

PriceLevel* OrderBook::get_or_create_level(uint64_t price) noexcept {
    if (price > max_price_) return nullptr;
    PriceLevel*& level = levels_[price];
    if (!level) {
        level = new PriceLevel(price, alloc_);
    }
    return level;
}

void OrderBook::update_best_bid(uint64_t changed_price) noexcept {
    if (changed_price > best_bid_) {
        // New level is better than current best
        best_bid_ = changed_price;
    } else if (changed_price == best_bid_) {
        // Current best might have been emptied
        if (levels_[best_bid_] == nullptr || levels_[best_bid_]->empty()) {
            best_bid_ = find_next_bid(best_bid_ - 1);
        }
    }
    // If changed_price < best_bid_, no change needed
}

void OrderBook::update_best_ask(uint64_t changed_price) noexcept {
    if (changed_price < best_ask_) {
        // New level is better than current best
        best_ask_ = changed_price;
    } else if (changed_price == best_ask_) {
        // Current best might have been emptied
        if (levels_[best_ask_] == nullptr || levels_[best_ask_]->empty()) {
            best_ask_ = find_next_ask(best_ask_ + 1);
        }
    }
    // If changed_price > best_ask_, no change needed
}

uint64_t OrderBook::find_next_bid(uint64_t from_price) const noexcept {
    for (uint64_t p = from_price; p > 0; --p) {
        if (levels_[p] && !levels_[p]->empty()) {
            return p;
        }
        if (p == 0) break; // Prevent underflow
    }
    return 0;
}

uint64_t OrderBook::find_next_ask(uint64_t from_price) const noexcept {
    for (uint64_t p = from_price; p <= max_price_; ++p) {
        if (levels_[p] && !levels_[p]->empty()) {
            return p;
        }
    }
    return max_price_ + 1; // Sentinel for "no ask"
}

uint64_t OrderBook::add_order(uint64_t client_id, uint64_t price, uint64_t qty,
                              Side side, uint64_t timestamp_ns) {
    if (price == 0 || price > max_price_ || qty == 0) {
        return 0; // Invalid parameters
    }

    PriceLevel* level = get_or_create_level(price);
    if (!level) {
        return 0;
    }

    // Generate order ID (in practice, this comes from matching engine)
    static std::atomic<uint64_t> global_order_id{1};
    uint64_t order_id = global_order_id.fetch_add(1, std::memory_order_relaxed);

    Order* order = level->emplace(order_id, client_id, price, qty, side, OrderType::Limit, timestamp_ns);
    if (!order) {
        return 0;
    }

    ++total_orders_;
    ++sequence_;

    // Update best bid/ask
    if (side == Side::Buy) {
        update_best_bid(price);
    } else {
        update_best_ask(price);
    }

    return order_id;
}

bool OrderBook::cancel_order(Order* order) noexcept {
    if (!order) return false;
    if (order->price == 0 || order->price > max_price_) return false;

    PriceLevel* level = levels_[order->price];
    if (!level) return false;

    level->remove(order);
    level->destroy(order);
    --total_orders_;
    ++sequence_;

    // Update best bid/ask if this level was at the top
    if (order->side == Side::Buy) {
        update_best_bid(order->price);
    } else {
        update_best_ask(order->price);
    }

    return true;
}

bool OrderBook::cancel_order(uint64_t order_id, Order* order) noexcept {
    (void)order_id; // Not used with pointer-based cancel
    return cancel_order(order);
}

std::vector<OrderBook::DepthLevel> OrderBook::bid_depth(uint64_t levels) const noexcept {
    std::vector<DepthLevel> result;
    result.reserve(levels);
    uint64_t count = 0;
    for (uint64_t p = best_bid_; p > 0 && count < levels; --p) {
        if (levels_[p] && !levels_[p]->empty()) {
            uint64_t vol = 0;
            for (const Order* o = levels_[p]->front(); o; o = o->next) {
                vol += o->remaining_qty;
            }
            result.push_back({p, vol, levels_[p]->order_count()});
            ++count;
        }
        if (p == 0) break;
    }
    return result;
}

std::vector<OrderBook::DepthLevel> OrderBook::ask_depth(uint64_t levels) const noexcept {
    std::vector<DepthLevel> result;
    result.reserve(levels);
    uint64_t count = 0;
    for (uint64_t p = best_ask_; p <= max_price_ && count < levels; ++p) {
        if (levels_[p] && !levels_[p]->empty()) {
            uint64_t vol = 0;
            for (const Order* o = levels_[p]->front(); o; o = o->next) {
                vol += o->remaining_qty;
            }
            result.push_back({p, vol, levels_[p]->order_count()});
            ++count;
        }
    }
    return result;
}

} // namespace quant_lob