#pragma once

#include <cstdint>

namespace quant_lob {

enum class Side : std::uint8_t { Buy = 0, Sell = 1 };

enum class OrderType : std::uint8_t { Limit = 0, Market = 1 };

enum class OrderStatus : std::uint8_t {
    New = 0,
    PartiallyFilled = 1,
    Filled = 2,
    Cancelled = 3,
    Rejected = 4
};

// A single order in the book. Prices and quantities are integer ticks/shares;
// no floating point is involved anywhere in the matching path.
//
// Orders are allocated from a pre-sized pool owned by the MatchingEngine and
// linked into their price level's intrusive FIFO list via prev/next.
struct Order {
    std::uint64_t order_id = 0;
    std::uint64_t client_id = 0;
    std::uint64_t price = 0;          // limit price in ticks (0 for market orders)
    std::uint64_t quantity = 0;       // original quantity
    std::uint64_t remaining_qty = 0;  // unfilled quantity
    std::uint64_t timestamp_ns = 0;
    Side side = Side::Buy;
    OrderType type = OrderType::Limit;
    OrderStatus status = OrderStatus::New;

    // Intrusive doubly-linked list pointers (owned by the PriceLevel).
    Order* prev = nullptr;
    Order* next = nullptr;

    Order() noexcept = default;

    Order(std::uint64_t id, std::uint64_t client, std::uint64_t px, std::uint64_t qty,
          Side s, OrderType t, std::uint64_t ts_ns) noexcept
        : order_id(id),
          client_id(client),
          price(px),
          quantity(qty),
          remaining_qty(qty),
          timestamp_ns(ts_ns),
          side(s),
          type(t),
          status(OrderStatus::New) {}

    Order(const Order&) = delete;
    Order& operator=(const Order&) = delete;
};

inline constexpr Side opposite(Side s) noexcept {
    return s == Side::Buy ? Side::Sell : Side::Buy;
}

inline constexpr const char* side_to_str(Side s) noexcept {
    return s == Side::Buy ? "BUY" : "SELL";
}

}  // namespace quant_lob
