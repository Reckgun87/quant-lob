# quant-lob — single-threaded limit order book (C++20)

A small, dependency-free price-time priority matching engine for one
instrument. Prices and quantities are unsigned integer ticks / share counts;
there is no floating point anywhere in the matching path.

This is a foundation component, not a full trading system: it matches orders
and maintains the book, and nothing else (no networking, persistence, risk
checks, or self-trade prevention).

## Files

```
include/quant_lob/
  order.hpp            # Order, Side, OrderType, OrderStatus
  memory_pool.hpp      # BlockPool (std::pmr::memory_resource), PoolAllocator
  price_level.hpp      # PriceLevel: intrusive FIFO list + aggregate volume
  order_book.hpp       # OrderBook: sparse price array + per-side bitmaps
  matching_engine.hpp  # MatchingEngine public API and callbacks
src/
  order_book.cpp
  matching_engine.cpp  # (+ order.cpp / memory_pool.cpp / price_level.cpp are empty TUs)
test/
  order_book_test.cpp
  matching_engine_test.cpp  # includes a randomized differential test vs a std::map model
bench/
  order_book_benchmark.cpp  # dependency-free, reports ns/op median and min
```

## Design

| Concern | Approach |
|---|---|
| Allocation | `BlockPool` (a `std::pmr::memory_resource`) hands out fixed-size blocks from one pre-allocated arena. Orders and `PriceLevel` objects come from pools; no `malloc`/`new` on the order hot path. |
| Price-level lookup | Sparse `std::vector<PriceLevel*>` indexed by price tick: O(1) direct access. |
| Best bid / ask | One bitmap bit per price tick per side. Updating a level is O(1); when the best level empties, the next occupied price is found with a word-at-a-time bit scan (`std::countl_zero` / `std::countr_zero`) instead of scanning every tick. |
| Time priority | Intrusive doubly-linked list per `PriceLevel`; push back, pop front, remove, and aggregate volume updates are O(1). |
| Cancel | `order_id` indexes a `std::vector<Order*>`; cancel unlinks and returns the order to the pool in O(1). |
| Threading | Single-threaded by design. The engine and book are not thread-safe; callbacks fire synchronously on the calling thread. |

Orders are never matched against themselves by accident of a global ID:
matching is strict price-time priority. **Self-trade prevention is not
implemented** — an order from the same client on the opposite side will trade
against its own resting order (covered by a test that documents this).

## API and behaviour

- `submit_limit_order(client_id, price, qty, side, timestamp_ns)` returns the
  order id, or `0` on invalid input (`price == 0`, `price > max_price()`,
  `qty == 0`) or pool exhaustion. A crossing order trades immediately against
  the opposite side at the resting price; any unfilled remainder rests in the
  book.
- `submit_market_order(client_id, qty, side, timestamp_ns)` is immediate-or-cancel.
  Returns the id if any quantity traded, `0` if there was no liquidity.
  Unfilled remainder is never rested.
- `cancel_order(order_id)` returns `true` if the order was still open.
- Callbacks:
  - Every accepted order emits `New` with filled quantity `0`.
  - Resting orders emit `PartiallyFilled` / `Filled` as they trade.
  - Fully filled incoming orders emit `Filled`; an incoming limit order with a
    resting remainder emits `PartiallyFilled` after `New`.
  - Cancels emit `Cancelled` with the quantity filled so far.
  - Market orders with no liquidity emit `Rejected` and return `0`.
  - Trades are delivered through the trade callback and (when
    `record_trades` is true) appended to `trades()`.

Input validation and pool exhaustion return `0` rather than throwing. The
allocator can throw `std::bad_alloc` only if the level pool is exhausted when
a new price is first touched; `submit_limit_order` catches that and rejects
the order.

## Building and testing

Requires CMake >= 3.20 and a C++20 compiler. No external libraries.

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/lob_order_book_tests
./build/lob_matching_engine_tests
./build/lob_benchmark
```

`-DQUANT_LOB_BUILD_BENCH=OFF` skips the benchmark. Tests use an always-on
`CHECK` macro rather than `assert`, so they still fail correctly under
`-DNDEBUG`. CI runs the tests directly, under ASan+UBSan, and runs the
benchmark, uploading its console output as an artifact.

`lob_matching_engine_tests` includes `test_randomized_against_reference`, which
drives 20,000 random limit/market/cancel operations through the engine and a
`std::map` + `std::deque` reference model and compares best bid/ask, spread,
top-5 depth (price, volume, order count), total orders, matched volume,
trade count and submitted count after every operation.

## Measured results

`./build/lob_benchmark` on WSL2 (Ubuntu 24.04, g++ 13.3, `-O3`), Intel CPU with
8 cores / 16 threads visible to the VM, threads not pinned, default frequency
scaling. Each sample builds a fresh engine and pool; the timed region includes
first-touch page faults on the pool arena for the short batches, and the mixed
workload amortises them over 200k operations. Run-to-run variance in this VM
was roughly ±20%, so treat these as order-of-magnitude figures only:

```
limit insert (resting)             median   213 ns/op   min   181 ns/op
cancel resting order               median   188 ns/op   min   169 ns/op
market order (1 resting fill)      median   220 ns/op   min   159 ns/op
depth query (top 10 both sides)    median   110 ns/op   min   109 ns/op
mixed (limit/market/cancel)        median    95 ns/op   min    76 ns/op
pool allocate+deallocate           median     1.0 ns/op  min     1.0 ns/op
```

These are simple, unoptimised data structures; earlier numbers in this repo's
history (8–15 ns/op) were not measured and have been removed.

## Limitations

- No self-trade prevention, IOC/FOK beyond the market-order IOC behaviour,
  stop orders, icebergs, or auction logic.
- One instrument per `OrderBook`; multi-instrument routing is up to the caller.
- No persistence / WAL, no Python bindings, no SIMD depth aggregation.
- `OrderBook` allocates `max_price() + 1` pointers (~8 MB at the default
  1,000,000 ticks) plus two bitmaps. Pass a smaller `max_price_ticks` for
  instruments whose tick range is small.
- `std::vector` allocations when `order_map_` grows and when `depth()` builds
  its result vector.

## License

MIT
