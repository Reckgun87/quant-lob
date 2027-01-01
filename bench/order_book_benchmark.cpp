// Dependency-free microbenchmark for the limit order book.
//
// Each benchmark runs several independent samples on a freshly constructed
// engine (construction and pre-population are outside the timed region) and
// reports the median and minimum ns/op across samples. Build with -O3 / Release
// and run on an otherwise idle machine; results depend on the CPU model,
// frequency scaling and whether the process is pinned.

#include "quant_lob/matching_engine.hpp"
#include "quant_lob/memory_pool.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <random>
#include <vector>

using namespace quant_lob;
using Clock = std::chrono::steady_clock;

namespace {

constexpr int kSamples = 7;

struct Stats {
    double median_ns;
    double min_ns;
};

Stats summarize(std::vector<double> samples) {
    std::sort(samples.begin(), samples.end());
    return {samples[samples.size() / 2], samples.front()};
}

// Runs `sample_fn` kSamples times; each call returns elapsed nanoseconds and
// the number of operations performed (both in one struct via lambda out-params).
template <typename Fn>
void run_benchmark(const char* name, std::uint64_t ops_per_sample, Fn&& sample_fn) {
    std::vector<double> ns_per_op;
    ns_per_op.reserve(kSamples);
    for (int s = 0; s < kSamples; ++s) {
        const auto t0 = Clock::now();
        sample_fn();
        const auto t1 = Clock::now();
        const double ns = static_cast<double>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
        ns_per_op.push_back(ns / static_cast<double>(ops_per_sample));
    }
    const Stats st = summarize(std::move(ns_per_op));
    std::printf("%-34s median %8.2f ns/op   min %8.2f ns/op\n", name, st.median_ns,
                st.min_ns);
}

void bench_limit_insert() {
    constexpr std::uint64_t kOps = 50'000;
    run_benchmark("limit insert (resting)", kOps, [] {
        OrderPool pool(sizeof(Order), 65536);
        MatchingEngine engine(1'000'000, PoolAllocator<Order>(&pool));
        for (std::uint64_t i = 0; i < kOps; ++i) {
            const std::uint64_t price = 500'000 - (i % 1000);
            (void)engine.submit_limit_order(i + 1, price, 100, Side::Buy, i);
        }
    });
}

void bench_order_cancel() {
    constexpr std::uint64_t kOps = 50'000;
    run_benchmark("cancel resting order", kOps, [] {
        OrderPool pool(sizeof(Order), 65536);
        MatchingEngine engine(1'000'000, PoolAllocator<Order>(&pool));
        std::vector<std::uint64_t> ids;
        ids.reserve(kOps);
        for (std::uint64_t i = 0; i < kOps; ++i) {
            ids.push_back(engine.submit_limit_order(i + 1, 500'000 - (i % 1000), 100,
                                                    Side::Buy, i));
        }
        for (std::uint64_t id : ids) {
            (void)engine.cancel_order(id);
        }
    });
}

void bench_market_match() {
    constexpr std::uint64_t kOps = 50'000;
    run_benchmark("market order (1 resting fill)", kOps, [] {
        OrderPool pool(sizeof(Order), 131072);
        MatchingEngine engine(1'000'000, PoolAllocator<Order>(&pool), 1u << 16, false);
        for (std::uint64_t i = 0; i < kOps; ++i) {
            const std::uint64_t price = 500'000 + (i / 100);
            (void)engine.submit_limit_order(i + 1, price, 100, Side::Sell, i);
        }
        for (std::uint64_t i = 0; i < kOps; ++i) {
            (void)engine.submit_market_order(kOps + i + 1, 100, Side::Buy, kOps + i);
        }
    });
}

void bench_depth_query() {
    constexpr std::uint64_t kOps = 200'000;
    run_benchmark("depth query (top 10 both sides)", kOps, [] {
        OrderPool pool(sizeof(Order), 8192);
        MatchingEngine engine(1'000'000, PoolAllocator<Order>(&pool));
        for (std::uint64_t i = 0; i < 1000; ++i) {
            (void)engine.submit_limit_order(i + 1, 500'000 - i, 100, Side::Buy, i);
            (void)engine.submit_limit_order(i + 1001, 500'001 + i, 100, Side::Sell, i);
        }
        for (std::uint64_t i = 0; i < kOps; ++i) {
            auto bids = engine.book().bid_depth(10);
            auto asks = engine.book().ask_depth(10);
            if (bids.empty() || asks.empty()) std::abort();
        }
    });
}

void bench_mixed_workload() {
    constexpr std::uint64_t kOps = 200'000;
    run_benchmark("mixed (limit/market/cancel)", kOps, [] {
        OrderPool pool(sizeof(Order), 262144);
        MatchingEngine engine(1'000'000, PoolAllocator<Order>(&pool), 1u << 16, false);
        std::mt19937_64 rng(42);
        std::uniform_int_distribution<std::uint64_t> price_dist(499'000, 501'000);
        std::uniform_int_distribution<std::uint64_t> qty_dist(1, 1000);
        std::uniform_int_distribution<int> side_dist(0, 1);
        std::uniform_int_distribution<int> kind_dist(0, 99);
        std::uniform_int_distribution<std::uint64_t> cancel_dist(1, kOps * 4);

        std::uint64_t next_id = 1;
        for (std::uint64_t i = 0; i < kOps; ++i) {
            const int kind = kind_dist(rng);
            const Side side = side_dist(rng) ? Side::Buy : Side::Sell;
            if (kind < 65) {
                (void)engine.submit_limit_order(next_id, price_dist(rng), qty_dist(rng), side,
                                                i);
                ++next_id;
            } else if (kind < 85) {
                (void)engine.submit_market_order(next_id, qty_dist(rng), side, i);
                ++next_id;
            } else {
                (void)engine.cancel_order(cancel_dist(rng));
            }
        }
    });
}

void bench_pool_alloc() {
    constexpr std::uint64_t kOps = 10'000'000;
    run_benchmark("pool allocate+deallocate", kOps, [] {
        OrderPool pool(sizeof(Order), 1024);
        for (std::uint64_t i = 0; i < kOps; ++i) {
            void* p = pool.allocate(sizeof(Order), alignof(Order));
            // Keep the allocate/deallocate pair observable so the optimiser
            // cannot collapse the loop.
#if defined(__GNUC__) || defined(__clang__)
            asm volatile("" : : "r"(p) : "memory");
#else
            volatile void* sink = p;
            (void)sink;
#endif
            pool.deallocate(p, sizeof(Order), alignof(Order));
        }
    });
}

}  // namespace

int main() {
    std::printf("quant-lob microbenchmark (hardware_concurrency=%u, %d samples each)\n\n",
                std::thread::hardware_concurrency(), kSamples);

    bench_limit_insert();
    bench_order_cancel();
    bench_market_match();
    bench_depth_query();
    bench_mixed_workload();
    bench_pool_alloc();
    return 0;
}
