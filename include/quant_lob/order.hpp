#pragma once

#include <cstdint>
#include <atomic>

namespace quant_lob {

enum class Side : uint8_t {
    Buy = 0,
    Sell = 1
};

enum class OrderType : uint8_t {
    Limit = 0,
    Market = 1
};

enum class OrderStatus : uint8_t {
    New = 0,
    PartiallyFilled = 1,
    Filled = 2,
    Cancelled = 3,
    Rejected = 4
};

// Order represents a single limit/market order in the book.
// Uses 64-bit integers for price/qty to avoid floating-point non-determinism.
// All monetary values are in fixed-point (e.g., price in 1/10000 ticks).
struct Order {
    uint64_t order_id;        // Unique identifier (monotonic counter)
    uint64_t client_id;       // Client/account identifier
    uint64_t price;           // Limit price in ticks (0 for market orders)
    uint64_t quantity;        // Total order quantity
    uint64_t remaining_qty;   // Unfilled quantity
    Side side;                // Buy or Sell
    OrderType type;           // Limit or Market
    OrderStatus status;       // Current execution state
    uint64_t timestamp_ns;    // Submission timestamp (nanoseconds since epoch)

    // For doubly-linked list in price level
    Order* prev = nullptr;
    Order* next = nullptr;

    // For lock-free order lookup (optional optimization)
    std::atomic<Order*> hash_next{nullptr};

    constexpr Order() noexcept = default;

    constexpr Order(uint64_t id, uint64_t client, uint64_t px, uint64_t qty,
                    Side s, OrderType t, uint64_t ts_ns) noexcept
        : order_id(id), client_id(client), price(px), quantity(qty),
          remaining_qty(qty), side(s), type(t), status(OrderStatus::New),
          timestamp_ns(ts_ns) {}

    // Non-copyable, movable only
    Order(const Order&) = delete;
    Order& operator=(const Order&) = delete;
    Order(Order&&) noexcept = default;
    Order& operator=(Order&&) noexcept = default;
};

inline constexpr Side opposite(Side s) noexcept {
    return s == Side::Buy ? Side::Sell : Side::Buy;
}

inline constexpr const char* side_to_str(Side s) noexcept {
    return s == Side::Buy ? "BUY" : "SELL";
}

} // namespace quant_lob