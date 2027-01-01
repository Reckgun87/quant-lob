#include "quant_lob/matching_engine.hpp"

#include <algorithm>
#include <memory>
#include <new>

namespace quant_lob {

MatchingEngine::MatchingEngine(std::uint64_t max_price_ticks, PoolAllocator<Order> alloc,
                               std::uint64_t max_levels, bool record_trades)
    : book_(max_price_ticks, alloc, max_levels),
      alloc_(alloc),
      record_trades_(record_trades) {}

std::uint64_t MatchingEngine::submit_limit_order(std::uint64_t client_id, std::uint64_t price,
                                                 std::uint64_t qty, Side side,
                                                 std::uint64_t timestamp_ns) {
    if (price == 0 || price > book_.max_price() || qty == 0) return 0;

    const std::uint64_t order_id = next_order_id_;

    Order* order = nullptr;
    try {
        order = alloc_.allocate(1);
        std::construct_at(order, order_id, client_id, price, qty, side, OrderType::Limit,
                          timestamp_ns);
    } catch (...) {
        if (order) alloc_.deallocate(order, 1);
        return 0;  // order pool exhausted
    }

    // Grow the id -> Order* table if needed (amortised, not on every order).
    try {
        if (order_id >= order_map_.size()) {
            order_map_.resize(static_cast<std::size_t>(order_id) + 1, nullptr);
        }
    } catch (...) {
        std::destroy_at(order);
        alloc_.deallocate(order, 1);
        return 0;
    }
    order_map_[order_id] = nullptr;
    next_order_id_ = order_id + 1;
    ++total_orders_submitted_;

    // An accepted order is always announced before any fills.
    notify_order_update(order_id, OrderStatus::New, 0);

    const std::uint64_t remaining = match_order(order, timestamp_ns);

    if (remaining == 0) {
        // Fully filled by matching; never rested.
        order->status = OrderStatus::Filled;
        notify_order_update(order_id, OrderStatus::Filled, qty);
        std::destroy_at(order);
        alloc_.deallocate(order, 1);
        return order_id;
    }

    order->remaining_qty = remaining;

    // Rest any unfilled quantity. The level was created/checked during matching
    // only if opposing liquidity existed; create it now if necessary.
    PriceLevel* level = book_.get_or_create_level(price);
    if (!level) {
        // Could not rest (level pool exhausted): treat the order as cancelled.
        const std::uint64_t filled = qty - remaining;
        order->status = OrderStatus::Cancelled;
        if (filled > 0) notify_order_update(order_id, OrderStatus::PartiallyFilled, filled);
        notify_order_update(order_id, OrderStatus::Cancelled, filled);
        std::destroy_at(order);
        alloc_.deallocate(order, 1);
        return order_id;
    }

    order->status = (remaining == qty) ? OrderStatus::New : OrderStatus::PartiallyFilled;
    book_.link_order(order);
    order_map_[order_id] = order;

    if (remaining < qty) {
        notify_order_update(order_id, OrderStatus::PartiallyFilled, qty - remaining);
    }
    return order_id;
}

std::uint64_t MatchingEngine::submit_market_order(std::uint64_t client_id, std::uint64_t qty,
                                                  Side side, std::uint64_t timestamp_ns) {
    if (qty == 0) return 0;

    const std::uint64_t order_id = next_order_id_;
    Order incoming(order_id, client_id, 0, qty, side, OrderType::Market, timestamp_ns);

    // Market orders are never registered in order_map_: they cannot rest.
    next_order_id_ = order_id + 1;
    ++total_orders_submitted_;

    notify_order_update(order_id, OrderStatus::New, 0);
    const std::uint64_t remaining = match_order(&incoming, timestamp_ns);
    const std::uint64_t filled = qty - remaining;

    if (filled == 0) {
        incoming.status = OrderStatus::Rejected;
        notify_order_update(order_id, OrderStatus::Rejected, 0);
        return 0;
    }
    if (remaining > 0) {
        // IOC: unfilled remainder is cancelled.
        incoming.status = OrderStatus::PartiallyFilled;
        notify_order_update(order_id, OrderStatus::PartiallyFilled, filled);
    } else {
        incoming.status = OrderStatus::Filled;
        notify_order_update(order_id, OrderStatus::Filled, filled);
    }
    return order_id;
}

bool MatchingEngine::cancel_order(std::uint64_t order_id) noexcept {
    if (order_id == 0 || order_id >= order_map_.size()) return false;
    Order* order = order_map_[order_id];
    if (!order) return false;

    // Capture everything needed for the callback before destroying the order.
    const std::uint64_t filled = order->quantity - order->remaining_qty;

    book_.unlink_order(order);
    order_map_[order_id] = nullptr;
    std::destroy_at(order);
    alloc_.deallocate(order, 1);

    notify_order_update(order_id, OrderStatus::Cancelled, filled);
    return true;
}

std::uint64_t MatchingEngine::match_order(Order* incoming, std::uint64_t timestamp_ns) {
    const Side resting_side = opposite(incoming->side);
    const bool incoming_is_limit = incoming->type == OrderType::Limit;

    while (incoming->remaining_qty > 0) {
        std::uint64_t best_price = 0;
        const bool has_liquidity = [&]() -> bool {
            if (resting_side == Side::Buy) {
                best_price = book_.best_bid();
                if (best_price == 0) return false;
                // A sell limit only crosses bids at or above its limit price.
                return !incoming_is_limit || incoming->price <= best_price;
            }
            best_price = book_.best_ask();
            if (best_price > book_.max_price()) return false;
            // A buy limit only crosses asks at or below its limit price.
            return !incoming_is_limit || incoming->price >= best_price;
        }();
        if (!has_liquidity) break;

        PriceLevel* level = book_.levels_[static_cast<std::size_t>(best_price)];
        if (!level || level->empty()) {
            // Defensive: should not happen if bitsets are consistent.
            if (resting_side == Side::Buy) {
                book_.clear_bid_bit(best_price);
                book_.refresh_best_bid(best_price);
            } else {
                book_.clear_ask_bit(best_price);
                book_.refresh_best_ask(best_price);
            }
            continue;
        }

        Order* resting = level->front();
        const std::uint64_t trade_qty =
            std::min(incoming->remaining_qty, resting->remaining_qty);

        resting->remaining_qty -= trade_qty;
        incoming->remaining_qty -= trade_qty;
        level->reduce_volume(trade_qty);
        execute_trade(incoming, resting, trade_qty, timestamp_ns);

        if (resting->remaining_qty == 0) {
            const std::uint64_t resting_id = resting->order_id;
            const std::uint64_t resting_qty = resting->quantity;
            resting->status = OrderStatus::Filled;
            order_map_[resting_id] = nullptr;
            level->pop_front();
            std::destroy_at(resting);
            alloc_.deallocate(resting, 1);
            --book_.total_orders_;
            ++book_.sequence_;

            if (level->empty()) {
                if (resting_side == Side::Buy) {
                    book_.clear_bid_bit(best_price);
                    book_.refresh_best_bid(best_price);
                } else {
                    book_.clear_ask_bit(best_price);
                    book_.refresh_best_ask(best_price);
                }
            }
            notify_order_update(resting_id, OrderStatus::Filled, resting_qty);
        } else {
            resting->status = OrderStatus::PartiallyFilled;
            notify_order_update(resting->order_id, OrderStatus::PartiallyFilled,
                                resting->quantity - resting->remaining_qty);
        }
    }

    return incoming->remaining_qty;
}

void MatchingEngine::execute_trade(Order* aggressor, Order* resting, std::uint64_t qty,
                                   std::uint64_t timestamp_ns) {
    Trade trade{};
    trade.trade_id = next_trade_id_++;
    trade.timestamp_ns = timestamp_ns;
    trade.price = resting->price;  // executions occur at the resting price
    trade.quantity = qty;
    trade.aggressor_order_id = aggressor->order_id;
    trade.resting_order_id = resting->order_id;
    trade.aggressor_side = aggressor->side;

    ++total_trades_executed_;
    total_volume_matched_ += qty;
    if (record_trades_) trades_.push_back(trade);
    notify_trade(trade);
}

void MatchingEngine::notify_trade(const Trade& trade) {
    if (trade_callback_) trade_callback_(trade);
}

void MatchingEngine::notify_order_update(std::uint64_t order_id, OrderStatus status,
                                         std::uint64_t filled) {
    if (order_update_callback_) order_update_callback_(order_id, status, filled);
}

}  // namespace quant_lob
