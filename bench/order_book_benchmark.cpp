#include <benchmark/benchmark.h>
#include "quant_lob/order_book.hpp"
#include "quant_lob/matching_engine.hpp"
#include "quant_lob/memory_pool.hpp"
#include <random>
#include <vector>
#include <thread>
#include <chrono>

using namespace quant_lob;

// Global pool for benchmarks
static OrderPool* g_order_pool = nullptr;
static MatchingEngine* g_engine = nullptr;

// Benchmark: Limit order insertion (no matching)
static void BM_LimitOrderInsert(benchmark::State& state) {
    const uint64_t base_price = 100000; // 100.0000 in ticks
    const Side side = Side::Buy;
    uint64_t client_id = 1;
    uint64_t timestamp = 1000000;

    for (auto _ : state) {
        // Alternate prices to fill different levels
        uint64_t price = base_price - (state.iterations() % 100);
        g_engine->submit_limit_order(client_id++, price, 100, side, timestamp++);
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_LimitOrderInsert)->Threads(1)->UseRealTime()->Unit(benchmark::kNanosecond);

// Benchmark: Market order matching against full book
static void BM_MarketOrderMatch(benchmark::State& state) {
    // Pre-populate book with 1000 orders on each side
    static bool initialized = false;
    if (!initialized) {
        for (uint64_t i = 0; i < 1000; ++i) {
            g_engine->submit_limit_order(i + 1, 100000 - i, 100, Side::Buy, 1000000 + i);
            g_engine->submit_limit_order(i + 1001, 100100 + i, 100, Side::Sell, 2000000 + i);
        }
        initialized = true;
    }

    uint64_t client_id = 10000;
    uint64_t timestamp = 3000000;

    for (auto _ : state) {
        g_engine->submit_market_order(client_id++, 100, Side::Buy, timestamp++);
        g_engine->submit_market_order(client_id++, 100, Side::Sell, timestamp++);
        
        // Repopulate occasionally
        if (client_id % 100 == 0) {
            g_engine->submit_limit_order(client_id++, 99900, 1000, Side::Buy, timestamp++);
            g_engine->submit_limit_order(client_id++, 100200, 1000, Side::Sell, timestamp++);
        }
    }
    state.SetItemsProcessed(state.iterations() * 2);
}
BENCHMARK(BM_MarketOrderMatch)->Threads(1)->UseRealTime()->Unit(benchmark::kNanosecond);

// Benchmark: Mixed workload (realistic HFT simulation)
static void BM_MixedWorkload(benchmark::State& state) {
    static std::mt19937_64 rng(42);
    static std::uniform_int_distribution<uint64_t> price_dist(99000, 101000);
    static std::uniform_int_distribution<uint64_t> qty_dist(10, 1000);
    static std::uniform_int_distribution<uint64_t> side_dist(0, 1);
    static std::uniform_real_distribution<double> type_dist(0.0, 1.0);

    uint64_t client_id = 1;
    uint64_t timestamp = 1;

    for (auto _ : state) {
        uint64_t price = price_dist(rng);
        uint64_t qty = qty_dist(rng);
        Side side = side_dist(rng) ? Side::Buy : Side::Sell;
        double r = type_dist(rng);

        if (r < 0.7) {
            // 70% limit orders
            g_engine->submit_limit_order(client_id++, price, qty, side, timestamp++);
        } else if (r < 0.9) {
            // 20% market orders
            g_engine->submit_market_order(client_id++, qty, side, timestamp++);
        } else {
            // 10% cancels (simplified - cancel random recent order)
            if (client_id > 10) {
                uint64_t cancel_id = std::uniform_int_distribution<uint64_t>(1, client_id - 1)(rng);
                g_engine->cancel_order(cancel_id);
            }
            timestamp++;
        }
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_MixedWorkload)->Threads(1)->UseRealTime()->Unit(benchmark::kNanosecond);

// Benchmark: Order cancellation
static void BM_OrderCancel(benchmark::State& state) {
    // Pre-populate with orders to cancel
    static bool initialized = false;
    static std::vector<uint64_t> order_ids;
    if (!initialized) {
        for (uint64_t i = 0; i < 10000; ++i) {
            uint64_t id = g_engine->submit_limit_order(i + 1, 100000 - (i % 100), 100, Side::Buy, i);
            if (id) order_ids.push_back(id);
        }
        initialized = true;
    }

    size_t idx = 0;
    for (auto _ : state) {
        if (idx < order_ids.size()) {
            g_engine->cancel_order(order_ids[idx++]);
        } else {
            idx = 0; // Wrap around
            g_engine->cancel_order(order_ids[idx++]);
        }
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_OrderCancel)->Threads(1)->UseRealTime()->Unit(benchmark::kNanosecond);

// Benchmark: Depth query (top 10 levels)
static void BM_DepthQuery(benchmark::State& state) {
    // Pre-populate
    static bool initialized = false;
    if (!initialized) {
        for (uint64_t i = 0; i < 1000; ++i) {
            g_engine->submit_limit_order(i + 1, 100000 - i, 100, Side::Buy, 1000000 + i);
            g_engine->submit_limit_order(i + 1001, 100100 + i, 100, Side::Sell, 2000000 + i);
        }
        initialized = true;
    }

    for (auto _ : state) {
        auto bids = g_engine->book().bid_depth(10);
        auto asks = g_engine->book().ask_depth(10);
        benchmark::DoNotOptimize(bids);
        benchmark::DoNotOptimize(asks);
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_DepthQuery)->Threads(1)->UseRealTime()->Unit(benchmark::kNanosecond);

// Benchmark: Memory pool allocation throughput
static void BM_PoolAllocation(benchmark::State& state) {
    for (auto _ : state) {
        void* ptr = g_order_pool->allocate(sizeof(Order), alignof(Order));
        g_order_pool->deallocate(ptr, sizeof(Order), alignof(Order));
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_PoolAllocation)->Threads(1)->UseRealTime()->Unit(benchmark::kNanosecond);

// Setup/teardown
static void Setup(const benchmark::State& state) {
    if (state.thread_index() == 0) {
        g_order_pool = new OrderPool(sizeof(Order), 1000000);
        g_engine = new MatchingEngine(OrderBook::DEFAULT_PRICE_TICKS, PoolAllocator<Order>(g_order_pool));
    }
    // Wait for initialization
    while (!g_order_pool || !g_engine) {
        std::this_thread::yield();
    }
}

static void Teardown(const benchmark::State& state) {
    if (state.thread_index() == 0) {
        delete g_engine;
        delete g_order_pool;
        g_engine = nullptr;
        g_order_pool = nullptr;
    }
}

BENCHMARK(BM_LimitOrderInsert)->Setup(Setup)->Teardown(Teardown);
BENCHMARK(BM_MarketOrderMatch)->Setup(Setup)->Teardown(Teardown);
BENCHMARK(BM_MixedWorkload)->Setup(Setup)->Teardown(Teardown);
BENCHMARK(BM_OrderCancel)->Setup(Setup)->Teardown(Teardown);
BENCHMARK(BM_DepthQuery)->Setup(Setup)->Teardown(Teardown);
BENCHMARK(BM_PoolAllocation)->Setup(Setup)->Teardown(Teardown);

BENCHMARK_MAIN();