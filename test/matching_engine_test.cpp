#include "quant_lob/matching_engine.hpp"
#include "quant_lob/memory_pool.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <map>
#include <random>
#include <unordered_map>
#include <vector>

using namespace quant_lob;

#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "CHECK FAILED %s:%d: %s\n", __FILE__, __LINE__, \
                         #cond);                                                 \
            std::abort();                                                        \
        }                                                                        \
    } while (0)

namespace {

struct Fixture {
    OrderPool pool{sizeof(Order), 10000};
    MatchingEngine engine{1000000, PoolAllocator<Order>(&pool)};
};

void test_callbacks() {
    std::printf("test_callbacks... ");
    Fixture f;
    std::vector<Trade> trades;
    std::vector<std::tuple<std::uint64_t, OrderStatus, std::uint64_t>> updates;
    f.engine.set_trade_callback([&](const Trade& t) { trades.push_back(t); });
    f.engine.set_order_update_callback(
        [&](std::uint64_t oid, OrderStatus st, std::uint64_t filled) {
            updates.emplace_back(oid, st, filled);
        });

    f.engine.submit_limit_order(1, 100100, 100, Side::Sell, 1000);
    f.engine.submit_limit_order(2, 100200, 100, Side::Buy, 2000);

    CHECK(trades.size() == 1);
    CHECK(trades[0].quantity == 100);
    // sell: New, Filled | buy: New, Filled
    CHECK(updates.size() == 4);
    std::printf("PASS\n");
}

void test_order_status_transitions() {
    std::printf("test_order_status_transitions... ");
    Fixture f;
    std::vector<OrderStatus> sell_statuses;
    std::vector<OrderStatus> buy_statuses;
    std::vector<std::uint64_t> buy_filled;

    f.engine.set_order_update_callback(
        [&](std::uint64_t oid, OrderStatus st, std::uint64_t filled) {
            if (oid == 1) sell_statuses.push_back(st);
            if (oid == 2) {
                buy_statuses.push_back(st);
                buy_filled.push_back(filled);
            }
        });

    CHECK(f.engine.submit_limit_order(1, 100100, 100, Side::Sell, 1000) == 1);
    CHECK(f.engine.submit_limit_order(2, 100200, 100, Side::Buy, 2000) == 2);

    CHECK(sell_statuses.size() == 2);
    CHECK(sell_statuses[0] == OrderStatus::New);
    CHECK(sell_statuses[1] == OrderStatus::Filled);

    CHECK(buy_statuses.size() == 2);
    CHECK(buy_statuses[0] == OrderStatus::New);
    CHECK(buy_statuses[1] == OrderStatus::Filled);
    CHECK(buy_filled[0] == 0);
    CHECK(buy_filled[1] == 100);
    std::printf("PASS\n");
}

void test_partial_then_filled_resting() {
    std::printf("test_partial_then_filled_resting... ");
    Fixture f;
    std::vector<std::tuple<OrderStatus, std::uint64_t>> rest_updates;
    f.engine.set_order_update_callback(
        [&](std::uint64_t oid, OrderStatus st, std::uint64_t filled) {
            if (oid == 1) rest_updates.emplace_back(st, filled);
        });

    f.engine.submit_limit_order(1, 100100, 100, Side::Sell, 1000);
    f.engine.submit_limit_order(2, 100100, 40, Side::Buy, 1001);
    f.engine.submit_limit_order(3, 100100, 60, Side::Buy, 1002);

    CHECK(rest_updates.size() == 3);
    CHECK(std::get<0>(rest_updates[0]) == OrderStatus::New);
    CHECK(std::get<0>(rest_updates[1]) == OrderStatus::PartiallyFilled);
    CHECK(std::get<1>(rest_updates[1]) == 40);
    CHECK(std::get<0>(rest_updates[2]) == OrderStatus::Filled);
    CHECK(std::get<1>(rest_updates[2]) == 100);
    std::printf("PASS\n");
}

void test_large_order_matching() {
    std::printf("test_large_order_matching... ");
    Fixture f;
    for (std::uint64_t p = 100100; p <= 101000; p += 100) {
        f.engine.submit_limit_order(p, p, 1000, Side::Sell, p);
    }
    CHECK(f.engine.submit_market_order(99999, 5000, Side::Buy, 99999) != 0);

    const auto& trades = f.engine.trades();
    CHECK(trades.size() == 5);
    std::uint64_t total = 0;
    for (const auto& t : trades) total += t.quantity;
    CHECK(total == 5000);
    // 5 of the 10 levels are swept; 100600 becomes best ask with its full size.
    CHECK(f.engine.book().best_ask() == 100600);
    CHECK(f.engine.book().ask_volume() == 1000);
    std::printf("PASS\n");
}

void test_cancel_after_full_fill_fails() {
    std::printf("test_cancel_after_full_fill_fails... ");
    Fixture f;
    const auto sell = f.engine.submit_limit_order(1, 100100, 100, Side::Sell, 1000);
    const auto buy = f.engine.submit_limit_order(2, 100100, 100, Side::Buy, 1001);
    CHECK(!f.engine.cancel_order(sell));
    CHECK(!f.engine.cancel_order(buy));
    CHECK(!f.engine.cancel_order(0));
    CHECK(!f.engine.cancel_order(123456));
    std::printf("PASS\n");
}

void test_price_improvement() {
    std::printf("test_price_improvement... ");
    Fixture f;
    f.engine.submit_limit_order(1, 100100, 100, Side::Sell, 1000);
    f.engine.submit_limit_order(2, 100200, 100, Side::Buy, 2000);
    const auto& trades = f.engine.trades();
    CHECK(trades.size() == 1);
    CHECK(trades[0].price == 100100);
    std::printf("PASS\n");
}

void test_resting_remainder_has_price_priority() {
    std::printf("test_resting_remainder_has_price_priority... ");
    Fixture f;
    f.engine.submit_limit_order(1, 100100, 100, Side::Sell, 1000);
    f.engine.submit_limit_order(2, 100000, 100, Side::Buy, 1001);  // rests at 100000
    // Buy 150 at 100200: takes 100 @100100, remainder 50 rests at 100200 as best bid.
    f.engine.submit_limit_order(3, 100200, 150, Side::Buy, 1002);
    CHECK(f.engine.trades().size() == 1);
    CHECK(f.engine.book().best_bid() == 100200);
    CHECK(f.engine.book().bid_volume() == 50);
    CHECK(f.engine.book().best_ask() > f.engine.book().max_price());
    std::printf("PASS\n");
}

// Differential test: random order flow against a simple reference model
// (std::map + std::deque price-time book). Verifies best quotes, volumes,
// depth, order counts, total matched volume and trade count after every op.
void test_randomized_against_reference() {
    std::printf("test_randomized_against_reference... ");

    constexpr std::uint64_t kMaxPrice = 200000;
    constexpr std::uint64_t kBase = 100000;
    constexpr std::uint64_t kSpan = 20;
    constexpr int kOps = 20000;

    OrderPool pool(sizeof(Order), 50000);
    MatchingEngine engine(kMaxPrice, PoolAllocator<Order>(&pool));
    engine.set_order_update_callback(nullptr);

    struct RefOrder {
        std::uint64_t price;
        std::uint64_t remaining;
        Side side;
        bool active;
    };
    std::map<std::uint64_t, std::deque<std::uint64_t>, std::greater<>> bids;
    std::map<std::uint64_t, std::deque<std::uint64_t>, std::less<>> asks;
    std::unordered_map<std::uint64_t, RefOrder> orders;
    std::vector<std::uint64_t> active_ids;
    std::uint64_t ref_volume = 0;
    std::uint64_t ref_trades = 0;
    std::uint64_t ref_submitted = 0;

    auto ref_best_bid = [&]() -> std::uint64_t { return bids.empty() ? 0 : bids.begin()->first; };
    auto ref_best_ask = [&]() -> std::uint64_t {
        return asks.empty() ? kMaxPrice + 1 : asks.begin()->first;
    };
    auto ref_volume_at = [&](auto& book, std::uint64_t px) -> std::uint64_t {
        auto it = book.find(px);
        if (it == book.end()) return 0;
        std::uint64_t v = 0;
        for (std::uint64_t id : it->second) v += orders[id].remaining;
        return v;
    };
    auto ref_erase_from = [&](auto& book, std::uint64_t px, std::uint64_t id) {
        auto it = book.find(px);
        CHECK(it != book.end());
        auto& dq = it->second;
        for (auto dit = dq.begin(); dit != dq.end(); ++dit) {
            if (*dit == id) {
                dq.erase(dit);
                break;
            }
        }
        if (dq.empty()) book.erase(it);
    };
    auto ref_match = [&](Side side, std::uint64_t limit_price, bool is_market,
                         std::uint64_t qty) -> std::uint64_t {
        std::uint64_t remaining = qty;
        auto take_from = [&](auto& opp) {
            while (remaining > 0) {
                if (opp.empty()) break;
                const std::uint64_t best = opp.begin()->first;
                const bool crosses = is_market ||
                                     (side == Side::Buy ? limit_price >= best : limit_price <= best);
                if (!crosses) break;
                const std::uint64_t resting_id = opp.begin()->second.front();
                auto& ro = orders[resting_id];
                const std::uint64_t fill = std::min(remaining, ro.remaining);
                remaining -= fill;
                ro.remaining -= fill;
                ref_volume += fill;
                ++ref_trades;
                if (ro.remaining == 0) {
                    ro.active = false;
                    opp.begin()->second.pop_front();
                    if (opp.begin()->second.empty()) opp.erase(best);
                }
            }
        };
        if (side == Side::Buy) {
            take_from(asks);
        } else {
            take_from(bids);
        }
        return qty - remaining;
    };
    auto compare = [&]() {
        CHECK(engine.book().best_bid() == ref_best_bid());
        CHECK(engine.book().best_ask() == ref_best_ask());
        CHECK(engine.book().spread() ==
              (ref_best_bid() == 0 || ref_best_ask() > kMaxPrice
                   ? kMaxPrice
                   : ref_best_ask() - ref_best_bid()));
        CHECK(engine.book().bid_volume() == ref_volume_at(bids, ref_best_bid()));
        CHECK(engine.book().ask_volume() == ref_volume_at(asks, ref_best_ask()));
        CHECK(engine.book().total_orders() ==
              static_cast<std::uint64_t>(std::count_if(
                  orders.begin(), orders.end(),
                  [](const auto& kv) { return kv.second.active; })));

        // Depth: top 5 levels each side.
        auto eng_bids = engine.book().bid_depth(5);
        auto eng_asks = engine.book().ask_depth(5);
        std::size_t idx = 0;
        for (const auto& [px, dq] : bids) {
            if (idx >= 5) break;
            CHECK(idx < eng_bids.size());
            CHECK(eng_bids[idx].price == px);
            CHECK(eng_bids[idx].volume == ref_volume_at(bids, px));
            CHECK(eng_bids[idx].order_count == dq.size());
            ++idx;
        }
        CHECK(idx == eng_bids.size());
        idx = 0;
        for (const auto& [px, dq] : asks) {
            if (idx >= 5) break;
            CHECK(idx < eng_asks.size());
            CHECK(eng_asks[idx].price == px);
            CHECK(eng_asks[idx].volume == ref_volume_at(asks, px));
            CHECK(eng_asks[idx].order_count == dq.size());
            ++idx;
        }
        CHECK(idx == eng_asks.size());

        CHECK(engine.total_volume_matched() == ref_volume);
        CHECK(engine.total_trades_executed() == ref_trades);
        CHECK(engine.trades().size() == ref_trades);
        CHECK(engine.total_orders_submitted() == ref_submitted);
    };

    std::mt19937_64 rng(12345);
    std::uniform_int_distribution<int> op_dist(0, 99);
    std::uniform_int_distribution<std::uint64_t> price_dist(kBase - kSpan, kBase + kSpan);
    std::uniform_int_distribution<std::uint64_t> qty_dist(1, 20);
    std::uniform_int_distribution<int> side_dist(0, 1);

    for (int op = 0; op < kOps; ++op) {
        const int kind = op_dist(rng);
        const Side side = side_dist(rng) ? Side::Buy : Side::Sell;

        if (kind < 65) {
            const std::uint64_t price = price_dist(rng);
            const std::uint64_t qty = qty_dist(rng);
            const std::uint64_t id =
                engine.submit_limit_order(op + 1, price, qty, side, op + 1);
            CHECK(id != 0);
            ++ref_submitted;
            const std::uint64_t filled = ref_match(side, price, false, qty);
            if (filled < qty) {
                orders[id] = RefOrder{price, qty - filled, side, true};
                auto& book = (side == Side::Buy) ? bids[price] : asks[price];
                book.push_back(id);
                active_ids.push_back(id);
            }
        } else if (kind < 85) {
            const std::uint64_t qty = qty_dist(rng);
            const std::uint64_t id = engine.submit_market_order(op + 1, qty, side, op + 1);
            ++ref_submitted;
            const std::uint64_t filled = ref_match(side, 0, true, qty);
            CHECK((id != 0) == (filled > 0));
        } else if (kind < 97 && !active_ids.empty()) {
            std::uniform_int_distribution<std::size_t> pick(0, active_ids.size() - 1);
            const std::uint64_t id = active_ids[pick(rng)];
            auto it = orders.find(id);
            if (it != orders.end() && it->second.active) {
                auto& ro = it->second;
                CHECK(engine.cancel_order(id));
                if (ro.side == Side::Buy) {
                    ref_erase_from(bids, ro.price, id);
                } else {
                    ref_erase_from(asks, ro.price, id);
                }
                ro.active = false;
            }
        } else {
            // Cancel a random id that is probably inactive.
            const std::uint64_t id =
                1 + (rng() % static_cast<std::uint64_t>(op + 1));
            auto it = orders.find(id);
            const bool active = it != orders.end() && it->second.active;
            CHECK(engine.cancel_order(id) == active);
            if (active) {
                auto& ro = it->second;
                if (ro.side == Side::Buy) {
                    ref_erase_from(bids, ro.price, id);
                } else {
                    ref_erase_from(asks, ro.price, id);
                }
                ro.active = false;
            }
        }
        compare();
    }

    std::printf("PASS (%d ops, %llu trades, %llu volume)\n", kOps,
                static_cast<unsigned long long>(ref_trades),
                static_cast<unsigned long long>(ref_volume));
}

}  // namespace

int main() {
    std::printf("Running matching engine tests\n");
    std::printf("=============================\n");

    test_callbacks();
    test_order_status_transitions();
    test_partial_then_filled_resting();
    test_large_order_matching();
    test_cancel_after_full_fill_fails();
    test_price_improvement();
    test_resting_remainder_has_price_priority();
    test_randomized_against_reference();

    std::printf("\nAll tests passed!\n");
    return 0;
}
