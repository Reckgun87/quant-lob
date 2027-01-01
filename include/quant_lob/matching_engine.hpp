#pragma once

#include "order_book.hpp"
#include "order.hpp"
#include <cstdint>
#include <vector>
#include <functional>

namespace quant_lob {

// Trade execution result
struct Trade {
    uint64_t trade_id;
    uint64_t timestamp_ns;
    uint64_t price;
    uint64_t quantity;
    uint64_t aggressor_order_id;  // Incoming order
    uint64_t resting_order_id;    // Book order
    Side aggressor_side;          // Side of incoming order
};

// Callback for trade notifications
using TradeCallback = std::function<void(const Trade&)>;

// Callback for order status updates
using OrderUpdateCallback = std::function<void(uint64_t order_id, OrderStatus status, uint64_t filled_qty)>;

// High-performance matching engine.
// Single-threaded, event-driven design.
// All operations are O(1) amortized except market order matching
// which walks price levels (bounded by book depth).
class MatchingEngine final {
public:
    explicit MatchingEngine(uint64_t max_price_ticks = OrderBook::DEFAULT_PRICE_TICKS,
                            PoolAllocator<Order> alloc = {})
        : book_(max_price_ticks, alloc),
          trade_callback_(nullptr),
          order_update_callback_(nullptr),
          next_order_id_(1),
          next_trade_id_(1) {}

    ~MatchingEngine() = default;

    MatchingEngine(const MatchingEngine&) = delete;
    MatchingEngine& operator=(const MatchingEngine&) = delete;
    MatchingEngine(MatchingEngine&&) = delete;
    MatchingEngine& operator=(MatchingEngine&&) = delete;

    // Set trade notification callback
    void set_trade_callback(TradeCallback cb) noexcept {
        trade_callback_ = std::move(cb);
    }

    // Set order update callback
    void set_order_update_callback(OrderUpdateCallback cb) noexcept {
        order_update_callback_ = std::move(cb);
    }

    // Submit a limit order. Returns order_id (0 if rejected).
    // For limit orders: adds to book if not fully matched.
    [[nodiscard]] uint64_t submit_limit_order(uint64_t client_id, uint64_t price,
                                              uint64_t qty, Side side,
                                              uint64_t timestamp_ns);

    // Submit a market order. Returns order_id (0 if rejected).
    // Market orders match immediately against opposite side.
    [[nodiscard]] uint64_t submit_market_order(uint64_t client_id, uint64_t qty,
                                               Side side, uint64_t timestamp_ns);

    // Cancel an order by ID. Returns true if cancelled.
    bool cancel_order(uint64_t order_id) noexcept;

    // Get order book reference for read-only access
    [[nodiscard]] const OrderBook& book() const noexcept { return book_; }

    // Get recent trades (for testing/debugging)
    [[nodiscard]] const std::vector<Trade>& trades() const noexcept { return trades_; }

    // Clear trade history (for benchmarks)
    void clear_trades() noexcept { trades_.clear(); }

    // Statistics
    [[nodiscard]] uint64_t total_orders_submitted() const noexcept { return total_orders_submitted_; }
    [[nodiscard]] uint64_t total_trades_executed() const noexcept { return total_trades_executed_; }
    [[nodiscard]] uint64_t total_volume_matched() const noexcept { return total_volume_matched_; }

private:
    // Match incoming order against book. Returns remaining quantity.
    uint64_t match_order(Order* incoming, uint64_t timestamp_ns);

    // Execute a single trade between two orders
    void execute_trade(Order* aggressor, Order* resting, uint64_t qty, uint64_t timestamp_ns);

    // Notify callbacks
    void notify_trade(const Trade& trade);
    void notify_order_update(uint64_t order_id, OrderStatus status, uint64_t filled_qty);

    OrderBook book_;
    TradeCallback trade_callback_;
    OrderUpdateCallback order_update_callback_;

    // Order ID -> Order* mapping (simplified: in production use hash map)
    std::vector<Order*> order_map_;  // Indexed by order_id

    uint64_t next_order_id_;
    uint64_t next_trade_id_;
    std::vector<Trade> trades_;

    uint64_t total_orders_submitted_ = 0;
    uint64_t total_trades_executed_ = 0;
    uint64_t total_volume_matched_ = 0;
};

} // namespace quant_lob