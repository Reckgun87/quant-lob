#pragma once

#include "order.hpp"
#include "order_book.hpp"

#include <cstdint>
#include <functional>
#include <vector>

namespace quant_lob {

struct Trade {
    std::uint64_t trade_id;
    std::uint64_t timestamp_ns;
    std::uint64_t price;             // resting (maker) price
    std::uint64_t quantity;
    std::uint64_t aggressor_order_id;
    std::uint64_t resting_order_id;
    Side aggressor_side;
};

using TradeCallback = std::function<void(const Trade&)>;
// (order_id, new_status, cumulative filled quantity)
using OrderUpdateCallback =
    std::function<void(std::uint64_t order_id, OrderStatus status, std::uint64_t filled_qty)>;

// Single-threaded price-time priority matching engine.
//
// Order lifecycle and callbacks:
//  - Every accepted order emits New first.
//  - Resting orders emit PartiallyFilled / Filled as they are hit.
//  - Fully filled incoming orders emit Filled; partially filled remainder
//    rests in the book and emits PartiallyFilled.
//  - Cancels emit Cancelled with the quantity filled so far.
//  - Market orders that find no liquidity at all are rejected (return 0,
//    emit Rejected). Any unfilled remainder of a market order is cancelled
//    (IOC); only the filled part is reported.
//
// Complexity: insert/cancel O(1) amortised (price-level lookup is O(1),
// best-price update is O(1) except when the best level empties, where the
// bitset finds the next occupied level without scanning empty ticks).
// Matching is O(fills). Pool exhaustion or invalid input returns 0.
class MatchingEngine final {
public:
    explicit MatchingEngine(std::uint64_t max_price_ticks = OrderBook::DEFAULT_PRICE_TICKS,
                            PoolAllocator<Order> alloc = {},
                            std::uint64_t max_levels = OrderBook::DEFAULT_MAX_LEVELS,
                            bool record_trades = true);

    ~MatchingEngine() = default;

    MatchingEngine(const MatchingEngine&) = delete;
    MatchingEngine& operator=(const MatchingEngine&) = delete;
    MatchingEngine(MatchingEngine&&) = delete;
    MatchingEngine& operator=(MatchingEngine&&) = delete;

    void set_trade_callback(TradeCallback cb) { trade_callback_ = std::move(cb); }
    void set_order_update_callback(OrderUpdateCallback cb) {
        order_update_callback_ = std::move(cb);
    }

    // Submit a limit order. Returns the order id, or 0 if rejected.
    [[nodiscard]] std::uint64_t submit_limit_order(std::uint64_t client_id,
                                                   std::uint64_t price, std::uint64_t qty,
                                                   Side side, std::uint64_t timestamp_ns);

    // Submit a market order (IOC). Returns the order id if any quantity
    // traded, or 0 if there was no liquidity on the opposite side.
    [[nodiscard]] std::uint64_t submit_market_order(std::uint64_t client_id, std::uint64_t qty,
                                                    Side side, std::uint64_t timestamp_ns);

    // Cancel a resting order by id. Returns true if it was still open.
    bool cancel_order(std::uint64_t order_id) noexcept;

    [[nodiscard]] const OrderBook& book() const noexcept { return book_; }
    [[nodiscard]] const std::vector<Trade>& trades() const noexcept { return trades_; }
    void clear_trades() noexcept { trades_.clear(); }

    [[nodiscard]] std::uint64_t total_orders_submitted() const noexcept {
        return total_orders_submitted_;
    }
    [[nodiscard]] std::uint64_t total_trades_executed() const noexcept {
        return total_trades_executed_;
    }
    [[nodiscard]] std::uint64_t total_volume_matched() const noexcept {
        return total_volume_matched_;
    }

private:
    // Match incoming against the opposite side; returns remaining quantity.
    std::uint64_t match_order(Order* incoming, std::uint64_t timestamp_ns);
    void execute_trade(Order* aggressor, Order* resting, std::uint64_t qty,
                       std::uint64_t timestamp_ns);
    void notify_trade(const Trade& trade);
    void notify_order_update(std::uint64_t order_id, OrderStatus status, std::uint64_t filled);

    OrderBook book_;
    PoolAllocator<Order> alloc_;
    TradeCallback trade_callback_;
    OrderUpdateCallback order_update_callback_;

    // order_id -> resting Order* (null for completed/cancelled/unknown ids).
    std::vector<Order*> order_map_;

    std::uint64_t next_order_id_ = 1;
    std::uint64_t next_trade_id_ = 1;
    bool record_trades_ = true;
    std::vector<Trade> trades_;

    std::uint64_t total_orders_submitted_ = 0;
    std::uint64_t total_trades_executed_ = 0;
    std::uint64_t total_volume_matched_ = 0;
};

}  // namespace quant_lob
