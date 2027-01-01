#pragma once

#include "order.hpp"
#include "price_level.hpp"
#include "memory_pool.hpp"
#include <array>
#include <cstdint>
#include <optional>
#include <vector>
#include <algorithm>

namespace quant_lob {

// Forward declaration
class MatchingEngine;

// Limit Order Book with O(1) insert, cancel, and match operations.
// 
// Design notes:
// - Uses a sparse array of PriceLevel pointers (indexed by price tick)
// - Best bid/ask tracked via cached indices, updated incrementally
// - No locks — single-threaded matching engine owns the book
// - Price levels allocated from a pool on first use
// - Cancel uses direct pointer lookup (Order* stored in client map)
class OrderBook final {
public:
    // Configuration constants
    static constexpr uint64_t MAX_PRICE_TICKS = 10'000'000;  // Supports prices up to 1,000,000.0000
    static constexpr uint64_t DEFAULT_PRICE_TICKS = 1'000'000;

    explicit OrderBook(uint64_t max_price_ticks = DEFAULT_PRICE_TICKS,
                       PoolAllocator<Order> alloc = {})
        : max_price_(max_price_ticks),
          levels_(max_price_ticks + 1, nullptr),
          alloc_(alloc),
          best_bid_(0),
          best_ask_(max_price_ticks + 1),
          sequence_(0) {}

    ~OrderBook() {
        for (auto* level : levels_) {
            delete level;
        }
    }

    OrderBook(const OrderBook&) = delete;
    OrderBook& operator=(const OrderBook&) = delete;
    OrderBook(OrderBook&&) = delete;
    OrderBook& operator=(OrderBook&&) = delete;

    // Submit a new limit order. Returns order_id on success, 0 on rejection.
    // O(1) — allocates order, links into price level, updates best bid/ask.
    [[nodiscard]] uint64_t add_order(uint64_t client_id, uint64_t price, uint64_t qty,
                                     Side side, uint64_t timestamp_ns);

    // Cancel an existing order by pointer. O(1).
    // Returns true if order was found and cancelled.
    bool cancel_order(Order* order) noexcept;

    // Cancel by order_id (requires external lookup map). O(1) with pointer.
    bool cancel_order(uint64_t order_id, Order* order) noexcept;

    // Get best bid price (0 if no bids)
    [[nodiscard]] uint64_t best_bid() const noexcept { return best_bid_; }

    // Get best ask price (MAX_PRICE_TICKS+1 if no asks)
    [[nodiscard]] uint64_t best_ask() const noexcept { return best_ask_; }

    // Get spread in ticks
    [[nodiscard]] uint64_t spread() const noexcept {
        if (best_bid_ == 0 || best_ask_ > max_price_) return max_price_;
        return best_ask_ - best_bid_;
    }

    // Get mid price (average of best bid/ask)
    [[nodiscard]] uint64_t mid_price() const noexcept {
        if (best_bid_ == 0 || best_ask_ > max_price_) return 0;
        return (best_bid_ + best_ask_) / 2;
    }

    // Get volume at best bid
    [[nodiscard]] uint64_t bid_volume() const noexcept {
        if (best_bid_ == 0) return 0;
        return levels_[best_bid_] ? levels_[best_bid_]->order_count() : 0;
    }

    // Get volume at best ask
    [[nodiscard]] uint64_t ask_volume() const noexcept {
        if (best_ask_ > max_price_) return 0;
        return levels_[best_ask_] ? levels_[best_ask_]->order_count() : 0;
    }

    // Get depth snapshot for top N levels
    struct DepthLevel {
        uint64_t price;
        uint64_t volume;
        uint64_t order_count;
    };

    std::vector<DepthLevel> bid_depth(uint64_t levels) const noexcept;
    std::vector<DepthLevel> ask_depth(uint64_t levels) const noexcept;

    // Total orders in book
    [[nodiscard]] uint64_t total_orders() const noexcept { return total_orders_; }

    // Current sequence number (increments on each mutation)
    [[nodiscard]] uint64_t sequence() const noexcept { return sequence_; }

    // Maximum price tick value
    [[nodiscard]] uint64_t max_price() const noexcept { return max_price_; }

    // Friend for matching engine to access internals
    friend class MatchingEngine;

private:
    // Get or create price level for a price
    PriceLevel* get_or_create_level(uint64_t price) noexcept;

    // Update best bid after potential change
    void update_best_bid(uint64_t changed_price) noexcept;

    // Update best ask after potential change
    void update_best_ask(uint64_t changed_price) noexcept;

    // Scan for next best bid (used when level empties)
    uint64_t find_next_bid(uint64_t from_price) const noexcept;

    // Scan for next best ask (used when level empties)
    uint64_t find_next_ask(uint64_t from_price) const noexcept;

    const uint64_t max_price_;
    std::vector<PriceLevel*> levels_;  // Sparse array: price -> PriceLevel*
    PoolAllocator<Order> alloc_;
    uint64_t best_bid_;
    uint64_t best_ask_;
    uint64_t total_orders_ = 0;
    uint64_t sequence_ = 0;
};

} // namespace quant_lob