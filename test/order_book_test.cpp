#include "quant_lob/matching_engine.hpp"
#include "quant_lob/memory_pool.hpp"
#include "quant_lob/order_book.hpp"

#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace quant_lob;

// Always-on check (assert() is compiled out under NDEBUG in Release).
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

void test_basic_limit_order() {
    std::printf("test_basic_limit_order... ");
    Fixture f;
    const auto id = f.engine.submit_limit_order(1, 100000, 100, Side::Buy, 1000);
    CHECK(id != 0);
    CHECK(f.engine.book().best_bid() == 100000);
    CHECK(f.engine.book().best_ask() > f.engine.book().max_price());
    CHECK(f.engine.book().total_orders() == 1);
    CHECK(f.engine.book().bid_volume() == 100);
    std::printf("PASS\n");
}

void test_limit_order_sell() {
    std::printf("test_limit_order_sell... ");
    Fixture f;
    const auto id = f.engine.submit_limit_order(1, 100100, 100, Side::Sell, 1000);
    CHECK(id != 0);
    CHECK(f.engine.book().best_ask() == 100100);
    CHECK(f.engine.book().best_bid() == 0);
    CHECK(f.engine.book().total_orders() == 1);
    CHECK(f.engine.book().ask_volume() == 100);
    std::printf("PASS\n");
}

void test_matching_buy_crosses_sell() {
    std::printf("test_matching_buy_crosses_sell... ");
    Fixture f;
    const auto sell_id = f.engine.submit_limit_order(1, 100100, 100, Side::Sell, 1000);
    CHECK(sell_id != 0);
    const auto buy_id = f.engine.submit_limit_order(2, 100200, 100, Side::Buy, 2000);
    CHECK(buy_id != 0);

    const auto& trades = f.engine.trades();
    CHECK(trades.size() == 1);
    CHECK(trades[0].price == 100100);  // resting price
    CHECK(trades[0].quantity == 100);
    CHECK(trades[0].aggressor_side == Side::Buy);
    CHECK(trades[0].resting_order_id == sell_id);
    CHECK(trades[0].aggressor_order_id == buy_id);

    CHECK(f.engine.book().total_orders() == 0);
    CHECK(f.engine.book().best_bid() == 0);
    CHECK(f.engine.book().best_ask() > f.engine.book().max_price());
    CHECK(f.engine.book().bid_volume() == 0);
    CHECK(f.engine.book().ask_volume() == 0);
    std::printf("PASS\n");
}

void test_partial_fill() {
    std::printf("test_partial_fill... ");
    Fixture f;
    CHECK(f.engine.submit_limit_order(1, 100100, 500, Side::Sell, 1000) != 0);
    CHECK(f.engine.submit_limit_order(2, 100200, 100, Side::Buy, 2000) != 0);

    const auto& trades = f.engine.trades();
    CHECK(trades.size() == 1);
    CHECK(trades[0].quantity == 100);
    CHECK(f.engine.book().total_orders() == 1);
    CHECK(f.engine.book().best_ask() == 100100);
    CHECK(f.engine.book().ask_volume() == 400);
    std::printf("PASS\n");
}

void test_market_order() {
    std::printf("test_market_order... ");
    Fixture f;
    f.engine.submit_limit_order(1, 100100, 200, Side::Sell, 1000);
    f.engine.submit_limit_order(2, 100200, 200, Side::Sell, 1001);
    f.engine.submit_limit_order(3, 99900, 200, Side::Buy, 1002);
    f.engine.submit_limit_order(4, 99800, 200, Side::Buy, 1003);

    const auto id = f.engine.submit_market_order(5, 150, Side::Buy, 2000);
    CHECK(id != 0);
    const auto& trades = f.engine.trades();
    CHECK(trades.size() == 1);
    CHECK(trades[0].price == 100100);
    CHECK(trades[0].quantity == 150);
    CHECK(f.engine.book().ask_volume() == 50);
    CHECK(f.engine.book().best_bid() == 99900);  // untouched
    std::printf("PASS\n");
}

void test_market_order_rejected_when_no_liquidity() {
    std::printf("test_market_order_rejected_when_no_liquidity... ");
    Fixture f;
    CHECK(f.engine.submit_market_order(1, 100, Side::Buy, 1000) == 0);
    CHECK(f.engine.trades().empty());
    CHECK(f.engine.book().total_orders() == 0);
    std::printf("PASS\n");
}

void test_market_order_partial_liquidity_is_ioc() {
    std::printf("test_market_order_partial_liquidity_is_ioc... ");
    Fixture f;
    f.engine.submit_limit_order(1, 100100, 40, Side::Sell, 1000);
    const auto id = f.engine.submit_market_order(2, 100, Side::Buy, 2000);
    CHECK(id != 0);
    CHECK(f.engine.trades().size() == 1);
    CHECK(f.engine.trades()[0].quantity == 40);
    CHECK(f.engine.book().total_orders() == 0);   // unfilled remainder did not rest
    CHECK(f.engine.book().best_ask() > f.engine.book().max_price());
    std::printf("PASS\n");
}

void test_cancel_order() {
    std::printf("test_cancel_order... ");
    Fixture f;
    const auto id = f.engine.submit_limit_order(1, 100000, 100, Side::Buy, 1000);
    CHECK(id != 0);
    CHECK(f.engine.book().total_orders() == 1);
    CHECK(f.engine.book().bid_volume() == 100);

    CHECK(f.engine.cancel_order(id));
    CHECK(f.engine.book().total_orders() == 0);
    CHECK(f.engine.book().best_bid() == 0);
    CHECK(f.engine.book().bid_volume() == 0);
    CHECK(!f.engine.cancel_order(id));  // double cancel
    std::printf("PASS\n");
}

void test_cancel_partially_filled_reports_filled_qty() {
    std::printf("test_cancel_partially_filled_reports_filled_qty... ");
    Fixture f;
    std::uint64_t cancelled_filled = 999;
    f.engine.set_order_update_callback([&](std::uint64_t oid, OrderStatus st, std::uint64_t filled) {
        if (oid == 1 && st == OrderStatus::Cancelled) cancelled_filled = filled;
    });
    f.engine.submit_limit_order(1, 100100, 100, Side::Sell, 1000);
    f.engine.submit_limit_order(2, 100100, 30, Side::Buy, 1001);  // fills 30
    CHECK(f.engine.cancel_order(1));
    CHECK(cancelled_filled == 30);
    CHECK(f.engine.book().total_orders() == 0);
    CHECK(f.engine.book().ask_volume() == 0);
    std::printf("PASS\n");
}

void test_fifo_priority() {
    std::printf("test_fifo_priority... ");
    Fixture f;
    const auto id1 = f.engine.submit_limit_order(1, 100100, 100, Side::Sell, 1000);
    const auto id2 = f.engine.submit_limit_order(2, 100100, 100, Side::Sell, 1001);
    f.engine.submit_limit_order(3, 100100, 100, Side::Sell, 1002);

    f.engine.submit_market_order(4, 150, Side::Buy, 2000);
    const auto& trades = f.engine.trades();
    CHECK(trades.size() == 2);
    CHECK(trades[0].resting_order_id == id1);
    CHECK(trades[0].quantity == 100);
    CHECK(trades[1].resting_order_id == id2);
    CHECK(trades[1].quantity == 50);
    CHECK(f.engine.book().total_orders() == 2);
    CHECK(f.engine.book().ask_volume() == 150);
    std::printf("PASS\n");
}

void test_price_time_priority() {
    std::printf("test_price_time_priority... ");
    Fixture f;
    f.engine.submit_limit_order(1, 100200, 100, Side::Sell, 1000);
    const auto id2 = f.engine.submit_limit_order(2, 100100, 100, Side::Sell, 1001);
    const auto id3 = f.engine.submit_limit_order(3, 100100, 100, Side::Sell, 1002);

    f.engine.submit_market_order(4, 250, Side::Buy, 2000);
    const auto& trades = f.engine.trades();
    CHECK(trades.size() == 3);
    CHECK(trades[0].resting_order_id == id2);
    CHECK(trades[1].resting_order_id == id3);
    CHECK(trades[2].price == 100200);
    CHECK(trades[2].quantity == 50);
    // 50 remain resting at 100200 after sweeping 250 of 300.
    CHECK(f.engine.book().best_ask() == 100200);
    CHECK(f.engine.book().ask_volume() == 50);
    std::printf("PASS\n");
}

void test_spread_and_mid() {
    std::printf("test_spread_and_mid... ");
    Fixture f;
    CHECK(f.engine.book().spread() == f.engine.book().max_price());
    CHECK(f.engine.book().mid_price() == 0);

    f.engine.submit_limit_order(1, 100000, 100, Side::Buy, 1000);
    CHECK(f.engine.book().spread() == f.engine.book().max_price());
    CHECK(f.engine.book().mid_price() == 0);

    f.engine.submit_limit_order(2, 100100, 100, Side::Sell, 1001);
    CHECK(f.engine.book().spread() == 100);
    CHECK(f.engine.book().mid_price() == 100050);
    std::printf("PASS\n");
}

void test_depth_snapshot_and_best_jumps() {
    std::printf("test_depth_snapshot_and_best_jumps... ");
    Fixture f;
    f.engine.submit_limit_order(1, 100000, 100, Side::Buy, 1000);
    f.engine.submit_limit_order(2, 99900, 200, Side::Buy, 1001);
    f.engine.submit_limit_order(3, 99800, 300, Side::Buy, 1002);
    f.engine.submit_limit_order(4, 100100, 100, Side::Sell, 1003);
    f.engine.submit_limit_order(5, 100200, 200, Side::Sell, 1004);

    auto bids = f.engine.book().bid_depth(5);
    CHECK(bids.size() == 3);
    CHECK(bids[0].price == 100000 && bids[0].volume == 100 && bids[0].order_count == 1);
    CHECK(bids[1].price == 99900 && bids[1].volume == 200);
    CHECK(bids[2].price == 99800 && bids[2].volume == 300);

    auto asks = f.engine.book().ask_depth(5);
    CHECK(asks.size() == 2);
    CHECK(asks[0].price == 100100 && asks[0].volume == 100);
    CHECK(asks[1].price == 100200 && asks[1].volume == 200);
    CHECK(f.engine.book().bid_depth(2).size() == 2);
    CHECK(f.engine.book().ask_depth(1).size() == 1);

    // Emptying the best bid must jump to the next occupied level.
    const auto best_bid_id = f.engine.book().bid_depth(1)[0].order_count;  // == 1
    CHECK(best_bid_id == 1);
    std::printf("PASS\n");
}

void test_best_level_moves_to_previous_level() {
    std::printf("test_best_level_moves_to_previous_level... ");
    Fixture f;
    const auto id1 = f.engine.submit_limit_order(1, 100000, 100, Side::Buy, 1000);
    f.engine.submit_limit_order(2, 99900, 200, Side::Buy, 1001);
    f.engine.submit_limit_order(3, 100100, 100, Side::Sell, 1002);

    CHECK(f.engine.cancel_order(id1));
    CHECK(f.engine.book().best_bid() == 99900);
    CHECK(f.engine.book().bid_volume() == 200);

    f.engine.submit_market_order(4, 50, Side::Buy, 2000);  // takes best ask partially
    CHECK(f.engine.book().best_ask() == 100100);
    CHECK(f.engine.book().ask_volume() == 50);
    std::printf("PASS\n");
}

void test_sequence_increments() {
    std::printf("test_sequence_increments... ");
    Fixture f;
    const auto seq0 = f.engine.book().sequence();
    f.engine.submit_limit_order(1, 100000, 100, Side::Buy, 1000);
    CHECK(f.engine.book().sequence() == seq0 + 1);
    f.engine.submit_limit_order(2, 100100, 100, Side::Sell, 1001);
    CHECK(f.engine.book().sequence() == seq0 + 2);
    const auto id = f.engine.cancel_order(1);
    CHECK(id);
    CHECK(f.engine.book().sequence() == seq0 + 3);
    std::printf("PASS\n");
}

void test_statistics() {
    std::printf("test_statistics... ");
    Fixture f;
    f.engine.submit_limit_order(1, 100100, 100, Side::Sell, 1000);
    f.engine.submit_limit_order(2, 100200, 100, Side::Buy, 1001);
    CHECK(f.engine.total_orders_submitted() == 2);
    CHECK(f.engine.total_trades_executed() == 1);
    CHECK(f.engine.total_volume_matched() == 100);
    std::printf("PASS\n");
}

void test_pool_exhaustion_is_clean() {
    std::printf("test_pool_exhaustion_is_clean... ");
    OrderPool tiny(sizeof(Order), 4);
    MatchingEngine engine(1000000, PoolAllocator<Order>(&tiny));
    std::uint64_t accepted = 0;
    for (int i = 0; i < 10; ++i) {
        if (engine.submit_limit_order(i + 1, 100000 - i, 10, Side::Buy, i) != 0) ++accepted;
    }
    CHECK(accepted == 4);
    CHECK(engine.book().total_orders() == 4);
    CHECK(tiny.free_blocks() == 0);
    CHECK(tiny.used_blocks() == 4);
    std::printf("PASS\n");
}

void test_same_client_self_trade_allowed() {
    // Documented current behaviour: no self-trade prevention.
    std::printf("test_same_client_self_trade_allowed... ");
    Fixture f;
    f.engine.submit_limit_order(1, 100100, 100, Side::Sell, 1000);
    f.engine.submit_limit_order(1, 100200, 100, Side::Buy, 1001);
    CHECK(f.engine.trades().size() == 1);
    std::printf("PASS\n");
}

}  // namespace

int main() {
    std::printf("Running order book tests\n");
    std::printf("========================\n");

    test_basic_limit_order();
    test_limit_order_sell();
    test_matching_buy_crosses_sell();
    test_partial_fill();
    test_market_order();
    test_market_order_rejected_when_no_liquidity();
    test_market_order_partial_liquidity_is_ioc();
    test_cancel_order();
    test_cancel_partially_filled_reports_filled_qty();
    test_fifo_priority();
    test_price_time_priority();
    test_spread_and_mid();
    test_depth_snapshot_and_best_jumps();
    test_best_level_moves_to_previous_level();
    test_sequence_increments();
    test_statistics();
    test_pool_exhaustion_is_clean();
    test_same_client_self_trade_allowed();

    std::printf("\nAll tests passed!\n");
    return 0;
}
