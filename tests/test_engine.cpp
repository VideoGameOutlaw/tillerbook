// Hand-worked matching scenarios. Each test states the expected reports exactly.
#include <cstdio>
#include <stdexcept>
#include <utility>
#include <vector>

#include "check.hpp"

using namespace th;
using tb::Ev;
using tb::Reason;
using tb::Side;

static void price_time_priority() {
    Engine e(instruments());
    run(e, limit(1, Side::Sell, 101, 10));
    run(e, limit(2, Side::Sell, 101, 10));
    run(e, limit(3, Side::Sell, 100, 10));
    auto f = fills(run(e, limit(4, Side::Buy, 101, 25)));
    // aggressor report then resting report for each match: 3 at 100, then 1 and 2 at 101
    CHECK_EQ(f.size(), 6u);
    CHECK_EQ(CHECK_AT(f, 1).id, 3u);
    CHECK_EQ(CHECK_AT(f, 1).price, 100);
    CHECK_EQ(CHECK_AT(f, 1).qty, 10);
    CHECK_EQ(CHECK_AT(f, 3).id, 1u);
    CHECK_EQ(CHECK_AT(f, 3).price, 101);
    CHECK_EQ(CHECK_AT(f, 5).id, 2u);
    CHECK_EQ(CHECK_AT(f, 5).qty, 5);
    CHECK_EQ(CHECK_AT(f, 5).leaves, 5);
    CHECK_EQ(CHECK_AT(f, 4).leaves, 0); // aggressor fully filled
    CHECK(e.check_invariants().empty());
}

static void replace_priority() {
    Engine e(instruments());
    run(e, limit(1, Side::Sell, 100, 10));
    run(e, limit(2, Side::Sell, 100, 10));
    run(e, replace(1, 100, 5)); // size decrease keeps the place in the queue
    auto f = fills(run(e, market(3, Side::Buy, 1)));
    CHECK_EQ(CHECK_AT(f, 1).id, 1u);
    run(e, replace(1, 100, 20)); // size increase goes to the back
    f = fills(run(e, market(4, Side::Buy, 1)));
    CHECK_EQ(CHECK_AT(f, 1).id, 2u);
    // a price change loses priority too, even back to the same level later
    run(e, replace(2, 101, 9));
    run(e, replace(2, 100, 9));
    f = fills(run(e, market(5, Side::Buy, 1)));
    CHECK_EQ(CHECK_AT(f, 1).id, 1u);
    CHECK(e.check_invariants().empty());
}

static void replace_that_crosses_trades() {
    Engine e(instruments());
    run(e, limit(1, Side::Sell, 102, 10));
    run(e, limit(2, Side::Buy, 100, 4));
    auto ev = run(e, replace(2, 102, 4));
    CHECK_EQ(CHECK_AT(ev, 0).kind, Ev::Replaced);
    CHECK_EQ(fills(ev).size(), 2u);
    CHECK(e.view(1).bids.empty());
    CHECK_EQ(CHECK_AT(e.view(1).asks, 0).leaves, 6);
}

static void iceberg_refresh_loses_priority() {
    Engine e(instruments());
    Msg ice = limit(1, Side::Sell, 100, 30);
    ice.display = 10;
    run(e, ice);
    run(e, limit(2, Side::Sell, 100, 10));
    CHECK_EQ(CHECK_AT(e.visible(1).asks, 0).qty, 10); // only the display size is published
    auto f = fills(run(e, limit(3, Side::Buy, 100, 15)));
    CHECK_EQ(f.size(), 4u);
    CHECK_EQ(CHECK_AT(f, 1).id, 1u);
    CHECK_EQ(CHECK_AT(f, 1).qty, 10);
    CHECK_EQ(CHECK_AT(f, 1).leaves, 20);
    CHECK_EQ(CHECK_AT(f, 3).id, 2u); // the refreshed iceberg went behind order 2
    CHECK_EQ(CHECK_AT(f, 3).qty, 5);
    auto v = e.view(1).asks;
    CHECK_EQ(CHECK_AT(v, 0).id, 2u);
    CHECK_EQ(CHECK_AT(v, 1).id, 1u);
    CHECK_EQ(CHECK_AT(v, 1).visible, 10);
    CHECK_EQ(CHECK_AT(v, 1).leaves, 20);
    CHECK(e.check_invariants().empty());
}

static void fill_or_kill() {
    Engine e(instruments());
    run(e, limit(1, Side::Sell, 100, 10));
    auto ev = run(e, limit(2, Side::Buy, 100, 15, Tif::FOK));
    CHECK_EQ(ev.size(), 2u);
    CHECK_EQ(CHECK_AT(ev, 1).kind, Ev::Cancelled);
    CHECK_EQ(CHECK_AT(ev, 1).reason, Reason::FokUnfilled);
    CHECK_EQ(CHECK_AT(e.view(1).asks, 0).leaves, 10);
    // hidden iceberg quantity counts toward a fill-or-kill
    Msg ice = limit(3, Side::Sell, 101, 20);
    ice.display = 2;
    run(e, ice);
    ev = run(e, limit(4, Side::Buy, 101, 30, Tif::FOK));
    Qty filled = 0;
    for (const auto& x : fills(ev))
        if (x.id == 4) filled += x.qty;
    CHECK_EQ(filled, 30);
    CHECK(e.view(1).asks.empty());
}

static void post_only() {
    Engine e(instruments());
    run(e, limit(1, Side::Sell, 100, 10));
    Msg p = limit(2, Side::Buy, 100, 5);
    p.flags = kPostOnly;
    auto ev = run(e, p);
    CHECK_EQ(ev.size(), 1u);
    CHECK_EQ(CHECK_AT(ev, 0).kind, Ev::Rejected);
    CHECK_EQ(CHECK_AT(ev, 0).reason, Reason::WouldCross);
    p.price = 99;
    ev = run(e, p);
    CHECK_EQ(CHECK_AT(ev, 0).kind, Ev::Accepted);
    CHECK_EQ(e.view(1).bids.size(), 1u);
    CHECK_EQ(CHECK_AT(e.view(1).asks, 0).leaves, 10);
}

static void self_trade_prevention() {
    {   // decrement: both sides shrink, a side that reaches zero is cancelled and removed
        Engine e(instruments());
        Msg s = limit(1, Side::Sell, 100, 10);
        s.owner = 7;
        run(e, s);
        Msg b = limit(2, Side::Buy, 100, 4);
        b.owner = 7;
        b.stp = Stp::Decrement;
        auto ev = run(e, b);
        CHECK_EQ(CHECK_AT(ev, 1).kind, Ev::Reduced);
        CHECK_EQ(CHECK_AT(ev, 1).id, 1u);
        CHECK_EQ(CHECK_AT(ev, 1).leaves, 6);
        CHECK_EQ(CHECK_AT(ev, 2).kind, Ev::Cancelled);
        CHECK_EQ(CHECK_AT(ev, 2).id, 2u);
        b.id = 3;
        b.qty = 6;
        ev = run(e, b);
        CHECK_EQ(CHECK_AT(ev, 1).kind, Ev::Cancelled);
        CHECK_EQ(CHECK_AT(ev, 1).id, 1u);
        CHECK(e.view(1).asks.empty());
        CHECK_EQ(e.live_orders(), 0u);
        CHECK(e.check_invariants().empty());
    }
    for (Stp mode : {Stp::CancelNewest, Stp::CancelOldest, Stp::CancelBoth}) {
        Engine e(instruments());
        Msg s = limit(1, Side::Sell, 100, 10);
        s.owner = 3;
        run(e, s);
        run(e, limit(2, Side::Sell, 100, 10)); // another owner, behind
        Msg b = limit(3, Side::Buy, 100, 5);
        b.owner = 3;
        b.stp = mode;
        auto ev = run(e, b);
        auto f = fills(ev);
        if (mode == Stp::CancelNewest) {
            CHECK(f.empty());
            CHECK_EQ(e.view(1).asks.size(), 2u);
        } else if (mode == Stp::CancelOldest) {
            CHECK_EQ(f.size(), 2u);
            CHECK_EQ(CHECK_AT(f, 1).id, 2u);
            CHECK_EQ(e.view(1).asks.size(), 1u);
        } else {
            CHECK(f.empty());
            CHECK_EQ(e.view(1).asks.size(), 1u);
            CHECK_EQ(CHECK_AT(e.view(1).asks, 0).id, 2u);
        }
        CHECK(e.view(1).bids.empty() || mode == Stp::CancelOldest);
    }
}

static void market_and_ioc() {
    Engine e(instruments());
    run(e, limit(1, Side::Sell, 100, 3));
    run(e, limit(2, Side::Sell, 105, 3));
    auto ev = run(e, market(3, Side::Buy, 10));
    CHECK_EQ(fills(ev).size(), 4u);
    CHECK_EQ(ev.back().kind, Ev::Cancelled);
    CHECK_EQ(ev.back().reason, Reason::IocRemainder);
    CHECK_EQ(ev.back().qty, 4);
    run(e, limit(4, Side::Sell, 100, 3));
    ev = run(e, limit(5, Side::Buy, 99, 3, Tif::IOC));
    CHECK_EQ(ev.back().reason, Reason::IocRemainder);
    CHECK(e.view(1).bids.empty());
}

static void stop_orders() {
    Engine e(instruments());
    run(e, limit(1, Side::Sell, 100, 5));
    run(e, limit(2, Side::Sell, 102, 5));
    Msg st = market(3, Side::Buy, 5);
    st.ord = OrdType::Stop;
    st.stop = 101;
    run(e, st);
    run(e, market(4, Side::Buy, 5)); // trades at 100: below the trigger
    CHECK_EQ(e.view(1).stops.size(), 1u);
    auto ev = run(e, limit(5, Side::Buy, 102, 1)); // trades at 102: triggers the stop
    std::size_t trig = 0;
    while (trig < ev.size() && CHECK_AT(ev, trig).kind != Ev::Triggered) ++trig;
    CHECK(trig < ev.size());
    CHECK_EQ(CHECK_AT(ev, trig).id, 3u);
    CHECK_EQ(CHECK_AT(ev, trig + 1).kind, Ev::Fill);
    CHECK_EQ(CHECK_AT(ev, trig + 1).qty, 4);
    CHECK_EQ(ev.back().reason, Reason::IocRemainder);
    CHECK_EQ(ev.back().qty, 1);
    CHECK(e.view(1).stops.empty());
    // a cancelled stop never fires
    Msg st2 = limit(6, Side::Sell, 90, 2);
    st2.ord = OrdType::StopLimit;
    st2.stop = 95;
    run(e, st2);
    CHECK_EQ(CHECK_AT(run(e, cancel(6)), 0).kind, Ev::Cancelled);
    CHECK(e.check_invariants().empty());
}

// A stop is elected by any trade at or through its trigger, not only by the last price after
// the message: here a buy sweeps 100 then 102, and the sell stop at 100 must fire although
// the final price (102) is above it. Mirror case for a buy stop and a sell sweep.
static void stop_elected_inside_a_sweep() {
    {
        Engine e(instruments());
        run(e, limit(1, Side::Sell, 103, 1));
        run(e, limit(2, Side::Buy, 103, 1)); // last = 103
        Msg st = market(3, Side::Sell, 5);
        st.ord = OrdType::Stop;
        st.stop = 100;
        run(e, st);
        run(e, limit(4, Side::Sell, 100, 1));
        run(e, limit(5, Side::Sell, 102, 1));
        run(e, limit(6, Side::Buy, 50, 10));
        auto ev = run(e, limit(7, Side::Buy, 102, 2)); // prints 100, then 102
        CHECK(e.view(1).stops.empty());
        std::size_t trig = 0;
        while (trig < ev.size() && CHECK_AT(ev, trig).kind != Ev::Triggered) ++trig;
        CHECK_EQ(CHECK_AT(ev, trig).id, 3u);
        CHECK_EQ(CHECK_AT(ev, trig + 1).kind, Ev::Fill);
        CHECK_EQ(CHECK_AT(ev, trig + 1).price, 50);
        CHECK_EQ(CHECK_AT(ev, trig + 1).qty, 5);
    }
    {
        Engine e(instruments());
        run(e, limit(1, Side::Sell, 103, 1));
        run(e, limit(2, Side::Buy, 103, 1)); // last = 103
        Msg st = market(3, Side::Buy, 4);
        st.ord = OrdType::Stop;
        st.stop = 106;
        run(e, st);
        run(e, limit(4, Side::Buy, 106, 1));
        run(e, limit(5, Side::Buy, 101, 1));
        run(e, limit(6, Side::Sell, 200, 10));
        run(e, limit(7, Side::Sell, 101, 2)); // prints 106, then 101
        CHECK_EQ(e.view(1).last, 200);       // the stop fired and bought at 200
        CHECK(e.view(1).stops.empty());
        CHECK_EQ(CHECK_AT(e.view(1).asks, 0).leaves, 6);
    }
    // a stop entered after the sweep only sees the last price
    Engine e(instruments());
    run(e, limit(1, Side::Sell, 100, 1));
    run(e, limit(2, Side::Sell, 102, 1));
    run(e, limit(3, Side::Buy, 102, 2)); // prints 100, 102
    Msg st = market(4, Side::Sell, 1);
    st.ord = OrdType::Stop;
    st.stop = 100;
    run(e, st);
    CHECK_EQ(e.view(1).stops.size(), 1u);
}

// Cascades: stops fire one at a time in entry order among those elected, and a stop's own
// trades can elect the next one. A stop-limit that is marketable when it fires trades and
// rests its remainder with a fresh time priority.
static void stop_cascade_order() {
    Engine e(instruments());
    run(e, limit(1, Side::Sell, 100, 1));
    run(e, limit(2, Side::Sell, 101, 1));
    run(e, limit(3, Side::Sell, 103, 3));
    Msg a = market(10, Side::Buy, 1); // entered first, trigger 101: elected only by stop 11's trade
    a.ord = OrdType::Stop;
    a.stop = 101;
    run(e, a);
    Msg b = limit(11, Side::Buy, 102, 3); // stop-limit, trigger 100
    b.ord = OrdType::StopLimit;
    b.stop = 100;
    run(e, b);
    Msg c = market(12, Side::Buy, 1); // trigger 100 too, entered after 11
    c.ord = OrdType::Stop;
    c.stop = 100;
    run(e, c);
    auto ev = run(e, market(20, Side::Buy, 1)); // prints 100: elects 11 and 12
    std::vector<OrderId> order;
    for (const auto& x : ev)
        if (x.kind == Ev::Triggered) order.push_back(x.id);
    CHECK_EQ(order.size(), 3u);
    CHECK_EQ(CHECK_AT(order, 0), 11u); // earliest elected; it buys 101 and rests 2 at 102
    CHECK_EQ(CHECK_AT(order, 1), 10u); // elected by 11's print at 101, entered before 12
    CHECK_EQ(CHECK_AT(order, 2), 12u);
    auto v = e.view(1);
    CHECK_EQ(CHECK_AT(v.bids, 0).id, 11u);
    CHECK_EQ(CHECK_AT(v.bids, 0).leaves, 2);
    CHECK_EQ(CHECK_AT(v.asks, 0).leaves, 1); // 10 and 12 bought 1 each at 103
    CHECK(e.check_invariants().empty());
}

static void instrument_table_validation() {
    auto throws = [](std::vector<InstrumentConfig> c) {
        try {
            Engine e(std::move(c));
        } catch (const std::invalid_argument&) {
            return true;
        }
        return false;
    };
    // 0 is the "no trade yet" marker, so a book that can trade at 0 would lose its last price
    CHECK(throws({InstrumentConfig{1, "SIM.LOW", 0, 100, 50}}));
    CHECK(throws({InstrumentConfig{1, "SIM.NEG", -5, 5, 0}}));
    CHECK(throws({InstrumentConfig{1, "SIM.WIDE", 1, 0x80000000LL, 5}})); // does not fit the 32-bit node price
    CHECK(throws({InstrumentConfig{1, "SIM.A", 1, 100, 50}, InstrumentConfig{1, "SIM.B", 1, 100, 50}}));
    CHECK(!throws(instruments()));
}

static void halts_and_instruments() {
    Engine e(instruments());
    run(e, limit(1, Side::Sell, 100, 5));
    run(e, limit(2, Side::Sell, 100, 5, Tif::Day, 2));
    run(e, phase(Phase::Halted));
    CHECK_EQ(CHECK_AT(run(e, limit(3, Side::Buy, 100, 5)), 0).reason, Reason::MarketClosed);
    CHECK_EQ(CHECK_AT(run(e, replace(1, 100, 4)), 0).reason, Reason::MarketClosed);
    CHECK_EQ(fills(run(e, limit(4, Side::Buy, 100, 5, Tif::Day, 2))).size(), 2u); // instrument 2 still trades
    CHECK_EQ(CHECK_AT(run(e, cancel(1)), 0).kind, Ev::Cancelled);                          // cancels work while halted
    CHECK_EQ(CHECK_AT(run(e, cancel(1)), 0).kind, Ev::CancelRejected);
    CHECK_EQ(CHECK_AT(run(e, phase(Phase::Halted)), 0).reason, Reason::BadPhase);
    run(e, limit(5, Side::Sell, 100, 5, Tif::Day, 2));
    CHECK_EQ(CHECK_AT(run(e, cancel(5, 1)), 0).kind, Ev::CancelRejected); // wrong instrument for that id
    CHECK_EQ(CHECK_AT(run(e, cancel(5, 2)), 0).kind, Ev::Cancelled);
}

static void validation() {
    Engine e(instruments(), 2);
    CHECK_EQ(CHECK_AT(run(e, limit(1, Side::Buy, 0, 5)), 0).reason, Reason::BadPrice);
    CHECK_EQ(CHECK_AT(run(e, limit(1, Side::Buy, 1001, 5)), 0).reason, Reason::BadPrice);
    CHECK_EQ(CHECK_AT(run(e, limit(1, Side::Buy, 10, 0)), 0).reason, Reason::BadQty);
    CHECK_EQ(CHECK_AT(run(e, limit(0, Side::Buy, 10, 1)), 0).reason, Reason::DuplicateId);
    Msg ice = limit(1, Side::Buy, 10, 5);
    ice.display = 5;
    CHECK_EQ(CHECK_AT(run(e, ice), 0).reason, Reason::BadFlags);
    CHECK_EQ(CHECK_AT(run(e, limit(1, Side::Buy, 10, 5, Tif::Day, 9)), 0).reason, Reason::UnknownInstrument);
    run(e, limit(1, Side::Buy, 10, 5));
    CHECK_EQ(CHECK_AT(run(e, limit(1, Side::Buy, 10, 5)), 0).reason, Reason::DuplicateId);
    run(e, limit(2, Side::Buy, 10, 5));
    CHECK_EQ(CHECK_AT(run(e, limit(3, Side::Buy, 10, 5)), 0).reason, Reason::Capacity); // pool of two orders
    run(e, cancel(1));
    CHECK_EQ(CHECK_AT(run(e, limit(3, Side::Buy, 10, 5)), 0).kind, Ev::Accepted);
    CHECK(e.check_invariants().empty());
}

static void many_cancels_keep_index_consistent() {
    Engine e(instruments(), 4096);
    for (OrderId id = 1; id <= 3000; ++id) run(e, limit(id * 7919, Side::Buy, 1 + static_cast<Price>(id % 500), 1));
    for (OrderId id = 1; id <= 3000; id += 2) CHECK_EQ(CHECK_AT(run(e, cancel(id * 7919)), 0).kind, Ev::Cancelled);
    for (OrderId id = 2; id <= 3000; id += 2) CHECK_EQ(CHECK_AT(run(e, cancel(id * 7919)), 0).kind, Ev::Cancelled);
    CHECK_EQ(e.live_orders(), 0u);
    CHECK(e.check_invariants().empty());
}

int main() {
    price_time_priority();
    replace_priority();
    replace_that_crosses_trades();
    iceberg_refresh_loses_priority();
    fill_or_kill();
    post_only();
    self_trade_prevention();
    market_and_ioc();
    stop_orders();
    stop_elected_inside_a_sweep();
    stop_cascade_order();
    halts_and_instruments();
    instrument_table_validation();
    validation();
    many_cancels_keep_index_consistent();
    return finish("test_engine");
}
