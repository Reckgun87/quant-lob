#include "quant_lob/order_book.hpp"
#include "quant_lob/matching_engine.hpp"
#include "quant_lob/memory_pool.hpp"
#include <cassert>
#include <iostream>
#include <vector>

using namespace quant_lob;

void test_basic_limit_order() {
    std::cout << "test_basic_limit_order... ";
    OrderPool pool(sizeof(Order), 10000);
    MatchingEngine engine(1000000, PoolAllocator<Order>(&pool));

    uint64_t id = engine.submit_limit_order(1, 100000, 100, Side::Buy, 1000);
    assert(id != 0);
    assert(engine.book().best_bid() == 100000);
    assert(engine.book().best_ask() > engine.book().max_price());
    assert(engine.book().total_orders() == 1);
    std::cout << "PASS\n";
}

void test_limit_order_sell() {
    std::cout << "test_limit_order_sell... ";
    OrderPool pool(sizeof(Order), 10000);
    MatchingEngine engine(1000000, PoolAllocator<Order>(&pool));

    uint64_t id = engine.submit_limit_order(1, 100100, 100, Side::Sell, 1000);
    assert(id != 0);
    assert(engine.book().best_ask() == 100100);
    assert(engine.book().best_bid() == 0);
    assert(engine.book().total_orders() == 1);
    std::cout << "PASS\n";
}

void test_matching_buy_crosses_sell() {
    std::cout << "test_matching_buy_crosses_sell... ";
    OrderPool pool(sizeof(Order), 10000);
    MatchingEngine engine(1000000, PoolAllocator<Order>(&pool));

    // Add sell order at 100100
    uint64_t sell_id = engine.submit_limit_order(1, 100100, 100, Side::Sell, 1000);
    assert(sell_id != 0);

    // Add buy order at 100200 (crosses spread) - should match
    uint64_t buy_id = engine.submit_limit_order(2, 100200, 100, Side::Buy, 2000);
    assert(buy_id != 0);

    // Both orders should be filled
    const auto& trades = engine.trades();
    assert(trades.size() == 1);
    assert(trades[0].price == 100100); // Trade at resting price
    assert(trades[0].quantity == 100);
    assert(trades[0].aggressor_side == Side::Buy);

    // Book should be empty
    assert(engine.book().total_orders() == 0);
    assert(engine.book().best_bid() == 0);
    assert(engine.book().best_ask() > engine.book().max_price());
    std::cout << "PASS\n";
}

void test_partial_fill() {
    std::cout << "test_partial_fill... ";
    OrderPool pool(sizeof(Order), 10000);
    MatchingEngine engine(1000000, PoolAllocator<Order>(&pool));

    // Large sell order
    uint64_t sell_id = engine.submit_limit_order(1, 100100, 500, Side::Sell, 1000);
    assert(sell_id != 0);

    // Smaller buy order - partial fill
    uint64_t buy_id = engine.submit_limit_order(2, 100200, 100, Side::Buy, 2000);
    assert(buy_id != 0);

    const auto& trades = engine.trades();
    assert(trades.size() == 1);
    assert(trades[0].quantity == 100);

    // Sell order should remain with 400 qty
    assert(engine.book().total_orders() == 1);
    assert(engine.book().best_ask() == 100100);
    std::cout << "PASS\n";
}

void test_market_order() {
    std::cout << "test_market_order... ";
    OrderPool pool(sizeof(Order), 10000);
    MatchingEngine engine(1000000, PoolAllocator<Order>(&pool));

    // Add liquidity
    engine.submit_limit_order(1, 100100, 200, Side::Sell, 1000);
    engine.submit_limit_order(2, 100200, 200, Side::Sell, 1001);
    engine.submit_limit_order(3, 99900, 200, Side::Buy, 1002);
    engine.submit_limit_order(4, 99800, 200, Side::Buy, 1003);

    // Market buy - should take best ask
    uint64_t id = engine.submit_market_order(5, 150, Side::Buy, 2000);
    assert(id != 0);

    const auto& trades = engine.trades();
    assert(trades.size() == 1);
    assert(trades[0].price == 100100); // Best ask
    assert(trades[0].quantity == 150);
    assert(trades[0].aggressor_side == Side::Buy);

    // Remaining ask should be 50 at 100100
    assert(engine.book().ask_volume() == 50);
    std::cout << "PASS\n";
}

void test_market_order_rejected_when_no_liquidity() {
    std::cout << "test_market_order_rejected_when_no_liquidity... ";
    OrderPool pool(sizeof(Order), 10000);
    MatchingEngine engine(1000000, PoolAllocator<Order>(&pool));

    // No orders in book
    uint64_t id = engine.submit_market_order(1, 100, Side::Buy, 1000);
    assert(id == 0); // Rejected
    std::cout << "PASS\n";
}

void test_cancel_order() {
    std::cout << "test_cancel_order... ";
    OrderPool pool(sizeof(Order), 10000);
    MatchingEngine engine(1000000, PoolAllocator<Order>(&pool));

    uint64_t id = engine.submit_limit_order(1, 100000, 100, Side::Buy, 1000);
    assert(id != 0);
    assert(engine.book().total_orders() == 1);

    bool cancelled = engine.cancel_order(id);
    assert(cancelled);
    assert(engine.book().total_orders() == 0);
    assert(engine.book().best_bid() == 0);

    // Cancel again should fail
    cancelled = engine.cancel_order(id);
    assert(!cancelled);
    std::cout << "PASS\n";
}

void test_fifo_priority() {
    std::cout << "test_fifo_priority... ";
    OrderPool pool(sizeof(Order), 10000);
    MatchingEngine engine(1000000, PoolAllocator<Order>(&pool));

    // Add multiple orders at same price
    uint64_t id1 = engine.submit_limit_order(1, 100100, 100, Side::Sell, 1000);
    uint64_t id2 = engine.submit_limit_order(2, 100100, 100, Side::Sell, 1001);
    uint64_t id3 = engine.submit_limit_order(3, 100100, 100, Side::Sell, 1002);

    // Market buy for 150 - should fill id1 completely, id2 partially
    engine.submit_market_order(4, 150, Side::Buy, 2000);

    const auto& trades = engine.trades();
    assert(trades.size() == 2);
    assert(trades[0].resting_order_id == id1);
    assert(trades[0].quantity == 100);
    assert(trades[1].resting_order_id == id2);
    assert(trades[1].quantity == 50);

    // id3 should remain untouched
    assert(engine.book().total_orders() == 2); // id2 (50 left) + id3 (100)
    std::cout << "PASS\n";
}

void test_price_time_priority() {
    std::cout << "test_price_time_priority... ";
    OrderPool pool(sizeof(Order), 10000);
    MatchingEngine engine(1000000, PoolAllocator<Order>(&pool));

    // Add sells at different prices
    uint64_t id1 = engine.submit_limit_order(1, 100200, 100, Side::Sell, 1000); // Worse price
    uint64_t id2 = engine.submit_limit_order(2, 100100, 100, Side::Sell, 1001); // Better price
    uint64_t id3 = engine.submit_limit_order(3, 100100, 100, Side::Sell, 1002); // Same price, later

    // Market buy for 250 - should fill id2, id3, then id1
    engine.submit_market_order(4, 250, Side::Buy, 2000);

    const auto& trades = engine.trades();
    assert(trades.size() == 3);
    assert(trades[0].resting_order_id == id2); // Best price first
    assert(trades[1].resting_order_id == id3); // Then FIFO at same price
    assert(trades[2].resting_order_id == id1); // Then worse price
    std::cout << "PASS\n";
}

void test_spread_calculation() {
    std::cout << "test_spread_calculation... ";
    OrderPool pool(sizeof(Order), 10000);
    MatchingEngine engine(1000000, PoolAllocator<Order>(&pool));

    // Empty book
    assert(engine.book().spread() == engine.book().max_price());

    // One side only
    engine.submit_limit_order(1, 100000, 100, Side::Buy, 1000);
    assert(engine.book().spread() == engine.book().max_price());

    engine.submit_limit_order(2, 100100, 100, Side::Sell, 1001);
    assert(engine.book().spread() == 100); // 100100 - 100000

    std::cout << "PASS\n";
}

void test_mid_price() {
    std::cout << "test_mid_price... ";
    OrderPool pool(sizeof(Order), 10000);
    MatchingEngine engine(1000000, PoolAllocator<Order>(&pool));

    assert(engine.book().mid_price() == 0);

    engine.submit_limit_order(1, 100000, 100, Side::Buy, 1000);
    assert(engine.book().mid_price() == 0);

    engine.submit_limit_order(2, 100100, 100, Side::Sell, 1001);
    assert(engine.book().mid_price() == 100050); // (100000 + 100100) / 2

    std::cout << "PASS\n";
}

void test_depth_snapshot() {
    std::cout << "test_depth_snapshot... ";
    OrderPool pool(sizeof(Order), 10000);
    MatchingEngine engine(1000000, PoolAllocator<Order>(&pool));

    // Build depth
    engine.submit_limit_order(1, 100000, 100, Side::Buy, 1000);
    engine.submit_limit_order(2, 99900, 200, Side::Buy, 1001);
    engine.submit_limit_order(3, 99800, 300, Side::Buy, 1002);
    engine.submit_limit_order(4, 100100, 100, Side::Sell, 1003);
    engine.submit_limit_order(5, 100200, 200, Side::Sell, 1004);

    auto bids = engine.book().bid_depth(5);
    assert(bids.size() == 3);
    assert(bids[0].price == 100000);
    assert(bids[0].volume == 100);
    assert(bids[1].price == 99900);
    assert(bids[2].price == 99800);

    auto asks = engine.book().ask_depth(5);
    assert(asks.size() == 2);
    assert(asks[0].price == 100100);
    assert(asks[0].volume == 100);
    assert(asks[1].price == 100200);

    std::cout << "PASS\n";
}

void test_sequence_increments() {
    std::cout << "test_sequence_increments... ";
    OrderPool pool(sizeof(Order), 10000);
    MatchingEngine engine(1000000, PoolAllocator<Order>(&pool));

    uint64_t seq0 = engine.book().sequence();
    engine.submit_limit_order(1, 100000, 100, Side::Buy, 1000);
    assert(engine.book().sequence() == seq0 + 1);

    engine.submit_limit_order(2, 100100, 100, Side::Sell, 1001);
    assert(engine.book().sequence() == seq0 + 2);

    engine.cancel_order(1);
    assert(engine.book().sequence() == seq0 + 3);

    std::cout << "PASS\n";
}

void test_statistics() {
    std::cout << "test_statistics... ";
    OrderPool pool(sizeof(Order), 10000);
    MatchingEngine engine(1000000, PoolAllocator<Order>(&pool));

    engine.submit_limit_order(1, 100100, 100, Side::Sell, 1000);
    engine.submit_limit_order(2, 100200, 100, Side::Buy, 1001); // Crosses

    assert(engine.total_orders_submitted() == 2);
    assert(engine.total_trades_executed() == 1);
    assert(engine.total_volume_matched() == 100);

    std::cout << "PASS\n";
}

void test_self_trade_prevention_not_implemented() {
    // Note: Self-trade prevention is not implemented in this version
    // This test documents current behavior
    std::cout << "test_same_client_orders... ";
    OrderPool pool(sizeof(Order), 10000);
    MatchingEngine engine(1000000, PoolAllocator<Order>(&pool));

    // Same client on both sides - currently allowed (no STP)
    engine.submit_limit_order(1, 100100, 100, Side::Sell, 1000);
    engine.submit_limit_order(1, 100200, 100, Side::Buy, 1001);

    const auto& trades = engine.trades();
    assert(trades.size() == 1);
    assert(trades[0].aggressor_order_id != trades[0].resting_order_id);
    std::cout << "PASS (no STP implemented)\n";
}

int main() {
    std::cout << "Running Order Book Tests\n";
    std::cout << "========================\n";

    test_basic_limit_order();
    test_limit_order_sell();
    test_matching_buy_crosses_sell();
    test_partial_fill();
    test_market_order();
    test_market_order_rejected_when_no_liquidity();
    test_cancel_order();
    test_fifo_priority();
    test_price_time_priority();
    test_spread_calculation();
    test_mid_price();
    test_depth_snapshot();
    test_sequence_increments();
    test_statistics();
    test_self_trade_prevention_not_implemented();

    std::cout << "\nAll tests passed!\n";
    return 0;
}