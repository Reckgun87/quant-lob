#pragma once

#include "memory_pool.hpp"
#include "order.hpp"
#include "price_level.hpp"

#include <cstdint>
#include <memory>
#include <vector>

namespace quant_lob {

class MatchingEngine;

// Single-instrument limit order book.
//
// Storage:
//  - levels_: sparse array indexed by price tick (price -> PriceLevel*).
//    PriceLevel objects are carved from a pre-sized pool on first use and
//    reused for the lifetime of the book; no allocation happens per order.
//  - bid_bits_ / ask_bits_: one bit per price tick marking non-empty levels,
//    so best-level lookup and depth iteration jump directly between occupied
//    levels instead of scanning empty ticks. Typical lookup is O(1); the
//    worst case is O(max_price / 64) words when the book is nearly empty.
//  - each PriceLevel stores its orders in an intrusive FIFO list and tracks
//    aggregate volume, so best-level volume is O(1).
//
// The book is single-threaded: it is mutated only by its owning engine.
class OrderBook final {
public:
    static constexpr std::uint64_t DEFAULT_PRICE_TICKS = 1'000'000;
    static constexpr std::uint64_t DEFAULT_MAX_LEVELS = 1u << 16;

    explicit OrderBook(std::uint64_t max_price_ticks = DEFAULT_PRICE_TICKS,
                       PoolAllocator<Order> alloc = {},
                       std::uint64_t max_levels = DEFAULT_MAX_LEVELS);
    ~OrderBook();

    OrderBook(const OrderBook&) = delete;
    OrderBook& operator=(const OrderBook&) = delete;
    OrderBook(OrderBook&&) = delete;
    OrderBook& operator=(OrderBook&&) = delete;

    // Add a resting limit order without matching (lower-level API).
    // Returns the assigned order id, or 0 if the book is full / input invalid.
    std::uint64_t add_order(std::uint64_t client_id, std::uint64_t price,
                            std::uint64_t qty, Side side, std::uint64_t timestamp_ns);

    [[nodiscard]] std::uint64_t max_price() const noexcept { return max_price_; }
    [[nodiscard]] std::uint64_t best_bid() const noexcept { return best_bid_; }
    // Sentinel max_price() + 1 when there are no bids/asks.
    [[nodiscard]] std::uint64_t best_ask() const noexcept { return best_ask_; }

    // Ask - bid in ticks, or max_price() when either side is empty.
    [[nodiscard]] std::uint64_t spread() const noexcept {
        if (best_bid_ == 0 || best_ask_ > max_price_) return max_price_;
        return best_ask_ - best_bid_;
    }

    // Average of best bid and ask, 0 when either side is empty.
    [[nodiscard]] std::uint64_t mid_price() const noexcept {
        if (best_bid_ == 0 || best_ask_ > max_price_) return 0;
        return (best_bid_ + best_ask_) / 2;
    }

    // Aggregate resting volume at the best level (0 if that side is empty).
    [[nodiscard]] std::uint64_t bid_volume() const noexcept;
    [[nodiscard]] std::uint64_t ask_volume() const noexcept;

    struct DepthLevel {
        std::uint64_t price;
        std::uint64_t volume;
        std::uint64_t order_count;
    };

    // Top-N depth snapshot, best price first. Allocates the returned vector.
    [[nodiscard]] std::vector<DepthLevel> bid_depth(std::uint64_t levels) const;
    [[nodiscard]] std::vector<DepthLevel> ask_depth(std::uint64_t levels) const;

    [[nodiscard]] std::uint64_t total_orders() const noexcept { return total_orders_; }
    [[nodiscard]] std::uint64_t sequence() const noexcept { return sequence_; }

private:
    friend class MatchingEngine;

    [[nodiscard]] PriceLevel* get_or_create_level(std::uint64_t price) noexcept;
    void set_bid_bit(std::uint64_t price) noexcept;
    void clear_bid_bit(std::uint64_t price) noexcept;
    void set_ask_bit(std::uint64_t price) noexcept;
    void clear_ask_bit(std::uint64_t price) noexcept;

    [[nodiscard]] std::uint64_t highest_bid_at_or_below(std::uint64_t price) const noexcept;
    [[nodiscard]] std::uint64_t lowest_ask_at_or_above(std::uint64_t price) const noexcept;

    // Engine internals: link/unlink already-constructed orders and keep
    // best-price state, the level bitsets and counters consistent.
    void link_order(Order* order) noexcept;
    void unlink_order(Order* order) noexcept;  // unlinks only; caller destroys
    void refresh_best_bid(std::uint64_t changed_price) noexcept;
    void refresh_best_ask(std::uint64_t changed_price) noexcept;

    const std::uint64_t max_price_;
    PoolAllocator<Order> alloc_;

    // Pool for PriceLevel objects (one per distinct price ever touched).
    BlockPool level_pool_;
    PoolAllocator<PriceLevel> level_alloc_;
    std::vector<PriceLevel*> levels_;

    // One bit per price tick for occupied bid/ask levels.
    std::vector<std::uint64_t> bid_bits_;
    std::vector<std::uint64_t> ask_bits_;

    std::uint64_t best_bid_ = 0;
    std::uint64_t best_ask_ = 0;
    std::uint64_t total_orders_ = 0;
    std::uint64_t sequence_ = 0;
    std::uint64_t next_order_id_ = 1;
};

}  // namespace quant_lob
