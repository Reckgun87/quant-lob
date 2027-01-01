#include "quant_lob/matching_engine.hpp"
#include "quant_lob/memory_pool.hpp"
#include <cassert>
#include <iostream>
#include <thread>
#include <vector>
#include <atomic>

using namespace quant_lob;

void test_callbacks() {
    std::cout << "test_callbacks... ";
    OrderPool pool(sizeof(Order), 10000);
    MatchingEngine engine(1000000, PoolAllocator<Order>(&pool));

    std::vector<Trade> received_trades;
    std::vector<std::tuple<uint64_t, OrderStatus, uint64_t>> received_updates;

    engine.set_trade_callback([&](const Trade& t) {
        received_trades.push_back(t);
    });

    engine.set_order_update_callback([&](uint64_t oid, OrderStatus status, uint64_t filled) {
        received_updates.emplace_back(oid, status, filled);
    });

    // Add sell, then crossing buy
    engine.submit_limit_order(1, 100100, 100, Side::Sell, 1000);
    engine.submit_limit_order(2, 100200, 100, Side::Buy, 2000);

    assert(received_trades.size() == 1);
    assert(received_trades[0].quantity == 100);

    // Check order updates: sell new->filled, buy new->filled
    assert(received_updates.size() == 4);
    std::cout << "PASS\n";
}

void test_concurrent_read_only() {
    std::cout << "test_concurrent_read_only... ";
    OrderPool pool(sizeof(Order), 10000);
    MatchingEngine engine(1000000, PoolAllocator<Order>(&pool));

    // Pre-populate
    for (uint64_t i = 0; i < 1000; ++i) {
        engine.submit_limit_order(i + 1, 100000 - (i % 100), 100, Side::Buy, i);
        engine.submit_limit_order(i + 1001, 100100 + (i % 100), 100, Side::Sell, i);
    }

    std::atomic<bool> stop{false};
    std::atomic<int> read_errors{0};

    // Writer thread
    std::thread writer([&]() {
        uint64_t id = 2000;
        uint64_t ts = 10000;
        while (!stop.load()) {
            engine.submit_limit_order(id++, 100000 - (id % 100), 100, Side::Buy, ts++);
            engine.submit_limit_order(id++, 100100 + (id % 100), 100, Side::Sell, ts++);
            std::this_thread::sleep_for(std::chrono::microseconds(100));
        }
    });

    // Reader threads
    std::vector<std::thread> readers;
    for (int r = 0; r < 4; ++r) {
        readers.emplace_back([&]() {
            while (!stop.load()) {
                auto bids = engine.book().bid_depth(10);
                auto asks = engine.book().ask_depth(10);
                uint64_t bb = engine.book().best_bid();
                uint64_t ba = engine.book().best_ask();
                uint64_t spread = engine.book().spread();
                uint64_t mid = engine.book().mid_price();
                uint64_t seq = engine.book().sequence();
                (void)bids; (void)asks; (void)bb; (void)ba; (void)spread; (void)mid; (void)seq;
                std::this_thread::sleep_for(std::chrono::microseconds(50));
            }
        });
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    stop.store(true);

    writer.join();
    for (auto& t : readers) t.join();

    // If we got here without crashes, test passes
    std::cout << "PASS\n";
}

void test_high_throughput_simulation() {
    std::cout << "test_high_throughput_simulation... ";
    OrderPool pool(sizeof(Order), 100000);
    MatchingEngine engine(1000000, PoolAllocator<Order>(&pool));

    const int NUM_ORDERS = 50000;
    uint64_t timestamp = 1;

    // Submit many orders rapidly
    for (int i = 0; i < NUM_ORDERS; ++i) {
        uint64_t price = 100000 + (i % 200) - 100;
        uint64_t qty = 10 + (i % 100);
        Side side = (i % 2 == 0) ? Side::Buy : Side::Sell;
        
        engine.submit_limit_order(i + 1, price, qty, side, timestamp++);
    }

    // Verify book state
    assert(engine.book().total_orders() <= NUM_ORDERS);
    assert(engine.total_orders_submitted() == NUM_ORDERS);

    // Submit matching orders
    int trades_before = engine.total_trades_executed();
    for (int i = 0; i < 1000; ++i) {
        engine.submit_market_order(NUM_ORDERS + i + 1, 50, Side::Buy, timestamp++);
        engine.submit_market_order(NUM_ORDERS + i + 1001, 50, Side::Sell, timestamp++);
    }

    assert(engine.total_trades_executed() > trades_before);
    std::cout << "PASS\n";
}

void test_large_order_matching() {
    std::cout << "test_large_order_matching... ";
    OrderPool pool(sizeof(Order), 10000);
    MatchingEngine engine(1000000, PoolAllocator<Order>(&pool));

    // Build deep book
    for (uint64_t p = 100100; p <= 101000; p += 100) {
        engine.submit_limit_order(p, p, 1000, Side::Sell, p);
    }

    // Large market buy sweeps multiple levels
    engine.submit_market_order(99999, 5000, Side::Buy, 99999);

    // Should have traded across multiple price levels
    const auto& trades = engine.trades();
    assert(trades.size() > 1);
    
    uint64_t total_qty = 0;
    for (const auto& t : trades) {
        total_qty += t.quantity;
    }
    assert(total_qty == 5000);
    std::cout << "PASS\n";
}

void test_order_status_transitions() {
    std::cout << "test_order_status_transitions... ";
    OrderPool pool(sizeof(Order), 10000);
    MatchingEngine engine(1000000, PoolAllocator<Order>(&pool));

    std::vector<OrderStatus> sell_statuses;
    std::vector<OrderStatus> buy_statuses;

    engine.set_order_update_callback([&](uint64_t oid, OrderStatus status, uint64_t) {
        if (oid == 1) sell_statuses.push_back(status);
        if (oid == 2) buy_statuses.push_back(status);
    });

    // Submit sell
    engine.submit_limit_order(1, 100100, 100, Side::Sell, 1000);
    // Submit crossing buy
    engine.submit_limit_order(2, 100200, 100, Side::Buy, 2000);

    // Sell: New -> Filled
    assert(sell_statuses.size() == 2);
    assert(sell_statuses[0] == OrderStatus::New);
    assert(sell_statuses[1] == OrderStatus::Filled);

    // Buy: New -> Filled
    assert(buy_statuses.size() == 2);
    assert(buy_statuses[0] == OrderStatus::New);
    assert(buy_statuses[1] == OrderStatus::Filled);
    std::cout << "PASS\n";
}

void test_cancel_during_match() {
    std::cout << "test_cancel_during_match... ";
    OrderPool pool(sizeof(Order), 10000);
    MatchingEngine engine(1000000, PoolAllocator<Order>(&pool));

    // Add resting order
    uint64_t sell_id = engine.submit_limit_order(1, 100100, 100, Side::Sell, 1000);
    
    // Cancel it
    bool cancelled = engine.cancel_order(sell_id);
    assert(cancelled);
    assert(engine.book().total_orders() == 0);

    // Try to match against cancelled order - should not match
    engine.submit_market_order(2, 100, Side::Buy, 2000);
    
    const auto& trades = engine.trades();
    assert(trades.empty()); // No liquidity
    std::cout << "PASS\n";
}

void test_price_improvement() {
    std::cout << "test_price_improvement... ";
    OrderPool pool(sizeof(Order), 10000);
    MatchingEngine engine(1000000, PoolAllocator<Order>(&pool));

    // Sell at 100100
    engine.submit_limit_order(1, 100100, 100, Side::Sell, 1000);
    
    // Buy at 100200 (better than ask) - should trade at 100100 (resting price)
    engine.submit_limit_order(2, 100200, 100, Side::Buy, 2000);

    const auto& trades = engine.trades();
    assert(trades.size() == 1);
    assert(trades[0].price == 100100); // Price improvement: trade at resting price
    std::cout << "PASS\n";
}

void test_multiple_aggressors_same_price() {
    std::cout << "test_multiple_aggressors_same_price... ";
    OrderPool pool(sizeof(Order), 10000);
    MatchingEngine engine(1000000, PoolAllocator<Order>(&pool));

    // Large sell order
    engine.submit_limit_order(1, 100100, 1000, Side::Sell, 1000);

    // Multiple buyers at same price - FIFO
    engine.submit_limit_order(2, 100100, 300, Side::Buy, 2000);
    engine.submit_limit_order(3, 100100, 300, Side::Buy, 2001);
    engine.submit_limit_order(4, 100100, 300, Side::Buy, 2002);

    const auto& trades = engine.trades();
    assert(trades.size() == 3);
    assert(trades[0].quantity == 300);
    assert(trades[1].quantity == 300);
    assert(trades[2].quantity == 300);
    assert(trades[0].resting_order_id == 1);
    assert(trades[1].resting_order_id == 1);
    assert(trades[2].resting_order_id == 1);
    std::cout << "PASS\n";
}

int main() {
    std::cout << "Running Matching Engine Tests\n";
    std::cout << "=============================\n";

    test_callbacks();
    test_concurrent_read_only();
    test_high_throughput_simulation();
    test_large_order_matching();
    test_order_status_transitions();
    test_cancel_during_match();
    test_price_improvement();
    test_multiple_aggressors_same_price();

    std::cout << "\nAll tests passed!\n";
    return 0;
}