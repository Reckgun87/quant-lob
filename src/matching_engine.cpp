#include "quant_lob/matching_engine.hpp"
#include "quant_lob/order_book.hpp"
#include <algorithm>

namespace quant_lob {

uint64_t MatchingEngine::submit_limit_order(uint64_t client_id, uint64_t price,
                                            uint64_t qty, Side side,
                                            uint64_t timestamp_ns) {
    if (price == 0 || qty == 0) return 0;

    uint64_t order_id = next_order_id_++;
    if (order_id >= order_map_.size()) {
        order_map_.resize(order_id + 1, nullptr);
    }

    // Create order directly in the book's allocator
    PriceLevel* level = book_.get_or_create_level(price);
    if (!level) return 0;

    Order* order = level->emplace(order_id, client_id, price, qty, side, OrderType::Limit, timestamp_ns);
    if (!order) return 0;

    order_map_[order_id] = order;
    ++total_orders_submitted_;
    book_.sequence_++;

    // Update best bid/ask
    if (side == Side::Buy) {
        book_.update_best_bid(price);
    } else {
        book_.update_best_ask(price);
    }

    // Try to match immediately if crossing the spread
    uint64_t remaining = match_order(order, timestamp_ns);

    if (remaining == 0) {
        // Fully filled
        order->status = OrderStatus::Filled;
        order_map_[order_id] = nullptr; // Remove from map
        level->remove(order);
        level->destroy(order);
        book_.total_orders_--;
        notify_order_update(order_id, OrderStatus::Filled, qty);
    } else if (remaining < qty) {
        // Partially filled
        order->status = OrderStatus::PartiallyFilled;
        notify_order_update(order_id, OrderStatus::PartiallyFilled, qty - remaining);
    } else {
        // Not filled at all, stays in book
        notify_order_update(order_id, OrderStatus::New, 0);
    }

    return order_id;
}

uint64_t MatchingEngine::submit_market_order(uint64_t client_id, uint64_t qty,
                                             Side side, uint64_t timestamp_ns) {
    if (qty == 0) return 0;

    uint64_t order_id = next_order_id_++;
    if (order_id >= order_map_.size()) {
        order_map_.resize(order_id + 1, nullptr);
    }

    // Market orders use price 0 and are never added to book
    Order* order = nullptr;
    // Allocate a temporary order for matching
    PriceLevel* dummy_level = book_.get_or_create_level(1); // Use price 1 as dummy
    if (dummy_level) {
        order = dummy_level->emplace(order_id, client_id, 0, qty, side, OrderType::Market, timestamp_ns);
    }
    if (!order) return 0;

    order_map_[order_id] = order;
    ++total_orders_submitted_;

    // Match against opposite side
    uint64_t remaining = match_order(order, timestamp_ns);

    // Market order always fully consumes or fails
    if (remaining == qty) {
        // No match possible
        order->status = OrderStatus::Rejected;
        notify_order_update(order_id, OrderStatus::Rejected, 0);
        if (dummy_level) {
            dummy_level->remove(order);
            dummy_level->destroy(order);
        }
        order_map_[order_id] = nullptr;
        return 0; // Rejected
    } else if (remaining > 0) {
        // Partially filled (rare for market orders but possible)
        order->status = OrderStatus::PartiallyFilled;
        notify_order_update(order_id, OrderStatus::PartiallyFilled, qty - remaining);
    } else {
        // Fully filled
        order->status = OrderStatus::Filled;
        notify_order_update(order_id, OrderStatus::Filled, qty);
    }

    if (dummy_level) {
        dummy_level->remove(order);
        dummy_level->destroy(order);
    }
    order_map_[order_id] = nullptr;

    return order_id;
}

bool MatchingEngine::cancel_order(uint64_t order_id) noexcept {
    if (order_id >= order_map_.size()) return false;
    Order* order = order_map_[order_id];
    if (!order) return false;

    bool cancelled = book_.cancel_order(order);
    if (cancelled) {
        order->status = OrderStatus::Cancelled;
        order_map_[order_id] = nullptr;
        notify_order_update(order_id, OrderStatus::Cancelled, order->quantity - order->remaining_qty);
    }
    return cancelled;
}

uint64_t MatchingEngine::match_order(Order* incoming, uint64_t timestamp_ns) {
    Side incoming_side = incoming->side;
    Side resting_side = opposite(incoming_side);

    // For market orders, price is 0, so we match against best opposite price
    uint64_t incoming_price = incoming->price;

    while (incoming->remaining_qty > 0) {
        uint64_t best_price = (resting_side == Side::Buy) ? book_.best_bid() : book_.best_ask();
        
        // Check if there's a valid price level to match against
        if (resting_side == Side::Buy) {
            if (best_price == 0) break; // No bids
            if (incoming_price != 0 && incoming_price > best_price) break; // Limit price not met
        } else {
            if (best_price > book_.max_price_) break; // No asks
            if (incoming_price != 0 && incoming_price < best_price) break; // Limit price not met
        }

        PriceLevel* level = book_.levels_[best_price];
        if (!level || level->empty()) {
            // Level emptied, update best and continue
            if (resting_side == Side::Buy) {
                book_.update_best_bid(best_price);
            } else {
                book_.update_best_ask(best_price);
            }
            continue;
        }

        Order* resting = level->front();
        if (!resting) break;

        // Determine trade quantity
        uint64_t trade_qty = std::min(incoming->remaining_qty, resting->remaining_qty);
        execute_trade(incoming, resting, trade_qty, timestamp_ns);

        // Update remaining quantities
        incoming->remaining_qty -= trade_qty;
        resting->remaining_qty -= trade_qty;

        if (resting->remaining_qty == 0) {
            // Resting order fully filled
            resting->status = OrderStatus::Filled;
            order_map_[resting->order_id] = nullptr;
            level->pop_front();
            level->destroy(resting);
            book_.total_orders_--;
        } else {
            // Resting order partially filled
            resting->status = OrderStatus::PartiallyFilled;
        }

        // Check if resting level is now empty
        if (level->empty()) {
            if (resting_side == Side::Buy) {
                book_.update_best_bid(best_price);
            } else {
                book_.update_best_ask(best_price);
            }
        }
    }

    return incoming->remaining_qty;
}

void MatchingEngine::execute_trade(Order* aggressor, Order* resting, uint64_t qty, uint64_t timestamp_ns) {
    Trade trade;
    trade.trade_id = next_trade_id_++;
    trade.timestamp_ns = timestamp_ns;
    trade.price = resting->price; // Trade at resting order's price
    trade.quantity = qty;
    trade.aggressor_order_id = aggressor->order_id;
    trade.resting_order_id = resting->order_id;
    trade.aggressor_side = aggressor->side;

    trades_.push_back(trade);
    ++total_trades_executed_;
    total_volume_matched_ += qty;

    notify_trade(trade);
}

void MatchingEngine::notify_trade(const Trade& trade) {
    if (trade_callback_) {
        trade_callback_(trade);
    }
}

void MatchingEngine::notify_order_update(uint64_t order_id, OrderStatus status, uint64_t filled_qty) {
    if (order_update_callback_) {
        order_update_callback_(order_id, status, filled_qty);
    }
}

} // namespace quant_lob