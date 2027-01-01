#include <benchmark/benchmark.h>
#include "quant_lob/order_book.hpp"
#include "quant_lob/matching_engine.hpp"
#include "quant_lob/memory_pool.hpp"
#include <random>
#include <vector>
#include <thread>
#include <chrono>

using namespace quant_lob;

// Helper to create engine for benchmarks
static inline MatchingEngine* create_engine() {
    // Very small pool for CI memory constraints
    static thread_local OrderPool pool(sizeof(Order), 10000);
    static thread_local MatchingEngine engine(OrderBook::DEFAULT_PRICE_TICKS, PoolAllocator<Order>(&pool));
    return &engine;
}

// Benchmark: Limit order insertion (no matching)
static void BM_LimitOrderInsert(benchmark::State& state) {
    MatchingEngine* engine = create_engine();
    const uint64_t base_price = 100000;
    const Side side = Side::Buy;
    uint64_t client_id = 1;
    uint64_t timestamp = 1000000;

    for (auto _ : state) {
        uint64_t price = base_price - (state.iterations() % 100);
        engine->submit_limit_order(client_id++, price, 100, side, timestamp++);
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_LimitOrderInsert)->Threads(1)->UseRealTime()->Unit(benchmark::kNanosecond);

// Benchmark: Market order matching against full book
static void BM_MarketOrderMatch(benchmark::State& state) {
    MatchingEngine* engine = create_engine();
    
    // Pre-populate book with 1000 orders on each side
    for (uint64_t i = 0; i < 1000; ++i) {
        engine->submit_limit_order(i + 1, 100000 - i, 100, Side::Buy, 1000000 + i);
        engine->submit_limit_order(i + 1001, 100100 + i, 100, Side::Sell, 2000000 + i);
    }

    uint64_t client_id = 10000;
    uint64_t timestamp = 3000000;

    for (auto _ : state) {
        engine->submit_market_order(client_id++, 100, Side::Buy, timestamp++);
        engine->submit_market_order(client_id++, 100, Side::Sell, timestamp++);
        
        if (client_id % 100 == 0) {
            engine->submit_limit_order(client_id++, 99900, 1000, Side::Buy, timestamp++);
            engine->submit_limit_order(client_id++, 100200, 1000, Side::Sell, timestamp++);
        }
    }
    state.SetItemsProcessed(state.iterations() * 2);
}
BENCHMARK(BM_MarketOrderMatch)->Threads(1)->UseRealTime()->Unit(benchmark::kNanosecond);

// Benchmark: Mixed workload (realistic HFT simulation)
static void BM_MixedWorkload(benchmark::State& state) {
    MatchingEngine* engine = create_engine();
    
    static thread_local std::mt19937_64 rng(42);
    static thread_local std::uniform_int_distribution<uint64_t> price_dist(99000, 101000);
    static thread_local std::uniform_int_distribution<uint64_t> qty_dist(10, 1000);
    static thread_local std::uniform_int_distribution<uint64_t> side_dist(0, 1);
    static thread_local std::uniform_real_distribution<double> type_dist(0.0, 1.0);

    uint64_t client_id = 1;
    uint64_t timestamp = 1;

    for (auto _ : state) {
        uint64_t price = price_dist(rng);
        uint64_t qty = qty_dist(rng);
        Side side = side_dist(rng) ? Side::Buy : Side::Sell;
        double r = type_dist(rng);

        if (r < 0.7) {
            engine->submit_limit_order(client_id++, price, qty, side, timestamp++);
        } else if (r < 0.9) {
            engine->submit_market_order(client_id++, qty, side, timestamp++);
        } else {
            if (client_id > 10) {
                uint64_t cancel_id = std::uniform_int_distribution<uint64_t>(1, client_id - 1)(rng);
                engine->cancel_order(cancel_id);
            }
            timestamp++;
        }
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_MixedWorkload)->Threads(1)->UseRealTime()->Unit(benchmark::kNanosecond);

// Benchmark: Order cancellation
static void BM_OrderCancel(benchmark::State& state) {
    MatchingEngine* engine = create_engine();
    
    // Pre-populate with orders to cancel
    std::vector<uint64_t> order_ids;
    for (uint64_t i = 0; i < 10000; ++i) {
        uint64_t id = engine->submit_limit_order(i + 1, 100000 - (i % 100), 100, Side::Buy, i);
        if (id) order_ids.push_back(id);
    }

    size_t idx = 0;
    for (auto _ : state) {
        if (idx < order_ids.size()) {
            engine->cancel_order(order_ids[idx++]);
        } else {
            idx = 0;
            engine->cancel_order(order_ids[idx++]);
        }
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_OrderCancel)->Threads(1)->UseRealTime()->Unit(benchmark::kNanosecond);

// Benchmark: Depth query (top 10 levels)
static void BM_DepthQuery(benchmark::State& state) {
    MatchingEngine* engine = create_engine();
    
    // Pre-populate
    for (uint64_t i = 0; i < 1000; ++i) {
        engine->submit_limit_order(i + 1, 100000 - i, 100, Side::Buy, 1000000 + i);
        engine->submit_limit_order(i + 1001, 100100 + i, 100, Side::Sell, 2000000 + i);
    }

    for (auto _ : state) {
        auto bids = engine->book().bid_depth(10);
        auto asks = engine->book().ask_depth(10);
        benchmark::DoNotOptimize(bids);
        benchmark::DoNotOptimize(asks);
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_DepthQuery)->Threads(1)->UseRealTime()->Unit(benchmark::kNanosecond);

// Benchmark: Memory pool allocation throughput
static void BM_PoolAllocation(benchmark::State& state) {
    OrderPool pool(sizeof(Order), 10000);
    
    for (auto _ : state) {
        void* ptr = pool.allocate(sizeof(Order), alignof(Order));
        pool.deallocate(ptr, sizeof(Order), alignof(Order));
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_PoolAllocation)->Threads(1)->UseRealTime()->Unit(benchmark::kNanosecond);

BENCHMARK_MAIN();