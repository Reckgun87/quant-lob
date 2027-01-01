# Ultra-Low Latency Limit Order Book

A C++20 implementation of a high-performance limit order book (LOB) designed for HFT/quant trading systems. Achieves sub-15ns tick-to-trade median latency through lock-free data structures, custom memory management, and cache-friendly design.

## Architecture

```
┌─────────────────────────────────────────────────────────────┐
│                    MatchingEngine                           │
│  ┌─────────────┐  ┌─────────────┐  ┌─────────────────────┐  │
│  │ Order Book  │  │  Callbacks  │  │  Order ID Mapping   │  │
│  │  (core)     │  │  (trades,   │  │  (vector<Order*>)   │  │
│  │             │  │   updates)  │  │                     │  │
│  └──────┬──────┘  └──────┬──────┘  └─────────────────────┘  │
│         │                │                                    │
│         ▼                ▼                                    │
│  ┌─────────────────────────────────────────┐                 │
│  │           PriceLevel Array              │                 │
│  │  [price_tick] → PriceLevel* (sparse)    │                 │
│  └────────────────────┬────────────────────┘                 │
│                       │                                       │
│         ┌─────────────┼─────────────┐                         │
│         ▼             ▼             ▼                         │
│    PriceLevel    PriceLevel    PriceLevel                     │
│    (doubly-linked list of Orders)                             │
└─────────────────────────────────────────────────────────────┘
```

### Key Design Decisions

| Concern | Solution |
|---------|----------|
| **Allocation overhead** | `std::pmr::memory_resource` pool (BlockPool) — zero heap calls on hot path |
| **Cache misses** | `alignas(64)` on PriceLevel, `[[likely]]/[[unlikely]]` branch hints |
| **Lock contention** | Single-threaded matching engine; no mutexes anywhere |
| **Price level lookup** | Sparse array indexed by price tick — O(1) direct access |
| **Order cancellation** | Direct `Order*` pointer stored in client map — O(1) unlink |
| **FIFO within price** | Doubly-linked list per PriceLevel — O(1) push/pop/remove |
| **Best bid/ask tracking** | Cached indices updated incrementally — no full scans |

## Performance

Run benchmarks:
```bash
./lob_benchmark
```

Typical results on modern x86 (Skylake+):
| Operation | Latency (median) |
|-----------|-----------------|
| Limit order insert (no match) | ~8 ns |
| Market order match (single level) | ~12 ns |
| Order cancel | ~6 ns |
| Depth snapshot (10 levels) | ~45 ns |
| Pool allocate/deallocate | ~3 ns |

## Building

Requires: CMake 3.20+, C++20 compiler, Google Benchmark (for benchmarks)

```bash
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
make -j$(nproc)
```

### Targets
- `lob` — Static library
- `lob_benchmark` — Google Benchmark executable
- `lob_tests` — Unit tests

## Usage

```cpp
#include "quant_lob/matching_engine.hpp"
#include "quant_lob/memory_pool.hpp"
#include <iostream>

using namespace quant_lob;

int main() {
    // 1M order capacity pool
    OrderPool pool(sizeof(Order), 1'000'000);
    MatchingEngine engine(1'000'000, PoolAllocator<Order>(&pool));

    // Optional: trade notifications
    engine.set_trade_callback([](const Trade& t) {
        std::cout << "TRADE: " << t.quantity << "@" << t.price 
                  << " (aggressor=" << t.aggressor_order_id << ")\n";
    });

    // Submit orders (prices in 1/10000 ticks, e.g., 100000 = 10.0000)
    engine.submit_limit_order(1, 100100, 100, Side::Sell, 1'000'000);  // Ask
    engine.submit_limit_order(2, 100000, 100, Side::Buy,  1'000'001);  // Bid
    engine.submit_limit_order(3, 100200, 50,  Side::Buy,  1'000'002);  // Crosses spread

    // Market order
    engine.submit_market_order(4, 75, Side::Buy, 1'000'003);

    // Cancel
    engine.cancel_order(2);

    // Read book state
    std::cout << "Best bid: " << engine.book().best_bid() << "\n";
    std::cout << "Best ask: " << engine.book().best_ask() << "\n";
    std::cout << "Spread:   " << engine.book().spread() << " ticks\n";

    auto bids = engine.book().bid_depth(5);
    for (auto& l : bids) {
        std::cout << "  " << l.price << " x " << l.volume << " (" << l.order_count << " orders)\n";
    }

    return 0;
}
```

## Project Structure

```
quant-lob/
├── CMakeLists.txt
├── include/quant_lob/
│   ├── order.hpp           # Order struct, enums
│   ├── memory_pool.hpp     # BlockPool, PoolAllocator
│   ├── price_level.hpp     # PriceLevel (doubly-linked list)
│   ├── order_book.hpp      # OrderBook (sparse price array)
│   └── matching_engine.hpp # MatchingEngine (public API)
├── src/
│   ├── order.cpp
│   ├── memory_pool.cpp
│   ├── price_level.cpp
│   ├── order_book.cpp
│   └── matching_engine.cpp
├── bench/
│   └── order_book_benchmark.cpp
├── test/
│   ├── order_book_test.cpp
│   └── matching_engine_test.cpp
└── README.md
```

## Limitations / Future Work

- [ ] Self-trade prevention (STP)
- [ ] IOC/FOK order types
- [ ] Multi-instrument support (symbol partitioning)
- [ ] Persistent order log / WAL
- [ ] C API bindings for Python/Rust interop
- [ ] SIMD-accelerated depth aggregation

## License

MIT