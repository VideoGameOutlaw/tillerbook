// Call auction examples worked out by hand, checked against both the engine and the reference.
#include "check.hpp"
#include "tillerbook/reference.hpp"

using namespace th;
using tb::Ev;
using tb::Side;

namespace {

struct Pair {
    Engine e;
    Reference r;
    explicit Pair(std::vector<InstrumentConfig> c) : e(c), r(c) {}
    std::vector<Event> step(const Msg& m) {
        auto a = run(e, m);
        std::vector<Event> b;
        r.process(m, b);
        CHECK(a == b);
        return a;
    }
};

std::vector<InstrumentConfig> with_ref(Price ref) {
    return {InstrumentConfig{1, "SIM.ALDER", 1, 1000, ref}};
}

} // namespace

// Bids 30@103, 20@102, 50@100. Asks 40@99, 20@101, 30@102.
//   price  demand  supply  volume  imbalance
//    99     100      40      40      +60
//   100     100      40      40      +60
//   101      50      60      50      -10   <- most volume, smallest imbalance
//   102      50      90      50      -40
//   103      30      90      30      -60
// The reference price 103 is nearer to 102, so this also shows imbalance ranks first.
static void max_volume_then_min_imbalance() {
    Pair p(with_ref(103));
    p.step(phase(Phase::Auction));
    p.step(limit(1, Side::Buy, 103, 30));
    p.step(limit(2, Side::Buy, 102, 20));
    p.step(limit(3, Side::Buy, 100, 50));
    p.step(limit(4, Side::Sell, 99, 40));
    p.step(limit(5, Side::Sell, 101, 20));
    p.step(limit(6, Side::Sell, 102, 30));
    const AuctionResult a = p.e.indicative(1);
    CHECK_EQ(a.price, 101);
    CHECK_EQ(a.volume, 50);
    CHECK_EQ(a.imbalance, -10);
    auto ev = p.step(phase(Phase::Continuous));
    CHECK_EQ(CHECK_AT(ev, 0).kind, Ev::Uncross);
    CHECK_EQ(CHECK_AT(ev, 0).price, 101);
    CHECK_EQ(CHECK_AT(ev, 0).qty, 50);
    // matches: 1 vs 4 for 30, 2 vs 4 for 10, 2 vs 5 for 10, all at 101
    auto f = fills(ev);
    CHECK_EQ(f.size(), 6u);
    CHECK_EQ(CHECK_AT(f, 0).id, 1u);
    CHECK_EQ(CHECK_AT(f, 1).id, 4u);
    CHECK_EQ(CHECK_AT(f, 0).qty, 30);
    CHECK_EQ(CHECK_AT(f, 2).qty, 10);
    CHECK_EQ(CHECK_AT(f, 5).id, 5u);
    CHECK_EQ(CHECK_AT(f, 5).leaves, 10);
    for (const auto& x : f) CHECK_EQ(x.price, 101);
    const BookView v = p.e.view(1);
    CHECK_EQ(v.bids.size(), 1u);
    CHECK_EQ(CHECK_AT(v.bids, 0).id, 3u);
    CHECK_EQ(v.asks.size(), 2u);
    CHECK_EQ(v.last, 101);
    CHECK(p.e.check_invariants().empty());
}

// Bid 10@105, ask 10@101: every price 101..105 executes 10 with no imbalance, so the price
// nearest the reference wins, clamped into the range.
static void reference_price_breaks_ties() {
    const Price refs[] = {103, 110, 90};
    const Price want[] = {103, 105, 101};
    for (int i = 0; i < 3; ++i) {
        Pair p(with_ref(refs[i]));
        p.step(phase(Phase::Auction));
        p.step(limit(1, Side::Buy, 105, 10));
        p.step(limit(2, Side::Sell, 101, 10));
        CHECK_EQ(p.e.indicative(1).price, want[i]);
        CHECK_EQ(p.r.equilibrium(1).price, want[i]);
        auto ev = p.step(phase(Phase::Closed));
        CHECK_EQ(CHECK_AT(ev, 0).price, want[i]);
    }
}

// After a trade the last price replaces the configured reference.
static void last_trade_is_the_reference() {
    Pair p(with_ref(500));
    p.step(limit(1, Side::Sell, 102, 1));
    p.step(limit(2, Side::Buy, 102, 1)); // last = 102
    p.step(phase(Phase::Auction));
    p.step(limit(3, Side::Buy, 110, 10));
    p.step(limit(4, Side::Sell, 100, 10));
    CHECK_EQ(p.e.indicative(1).price, 102);
}

// Iceberg hidden quantity takes part in the auction volume.
// Bid iceberg 40 (display 5) @101, ask 25@100 and 25@101.
//   100: demand 40, supply 25 -> 25 (imbalance +15)
//   101: demand 40, supply 50 -> 40 (imbalance -10)
static void hidden_quantity_counts() {
    Pair p(with_ref(100));
    p.step(phase(Phase::Auction));
    Msg ice = limit(1, Side::Buy, 101, 40);
    ice.display = 5;
    p.step(ice);
    p.step(limit(2, Side::Sell, 100, 25));
    p.step(limit(3, Side::Sell, 101, 25));
    CHECK_EQ(CHECK_AT(p.e.visible(1).bids, 0).qty, 5);
    const AuctionResult a = p.e.indicative(1);
    CHECK_EQ(a.price, 101);
    CHECK_EQ(a.volume, 40);
    auto ev = p.step(phase(Phase::Continuous));
    Qty traded = 0;
    for (const auto& f : fills(ev))
        if (f.side == Side::Buy) traded += f.qty;
    CHECK_EQ(traded, 40);
    CHECK(p.e.view(1).bids.empty());
    CHECK_EQ(CHECK_AT(p.e.view(1).asks, 0).leaves, 10);
}

static void no_cross_no_uncross() {
    Pair p(with_ref(100));
    p.step(phase(Phase::Auction));
    p.step(limit(1, Side::Buy, 99, 10));
    p.step(limit(2, Side::Sell, 101, 10));
    CHECK_EQ(p.e.indicative(1).volume, 0);
    auto ev = p.step(phase(Phase::Continuous));
    CHECK_EQ(ev.size(), 1u);
    CHECK_EQ(CHECK_AT(ev, 0).kind, Ev::PhaseChanged);
}

// Auction phase rules: markets, IOC and FOK are refused; crossing limit orders rest.
static void collection_phase_rules() {
    Pair p(with_ref(100));
    p.step(phase(Phase::Auction));
    CHECK_EQ(CHECK_AT(p.step(market(1, Side::Buy, 5)), 0).reason, Reason::AuctionPhase);
    CHECK_EQ(CHECK_AT(p.step(limit(2, Side::Buy, 100, 5, Tif::IOC)), 0).reason, Reason::AuctionPhase);
    p.step(limit(3, Side::Buy, 105, 5));
    p.step(limit(4, Side::Sell, 95, 5));
    CHECK_EQ(p.e.view(1).bids.size(), 1u); // crossed but resting
    CHECK(p.e.check_invariants().empty());
}

int main() {
    max_volume_then_min_imbalance();
    reference_price_breaks_ties();
    last_trade_is_the_reference();
    hidden_quantity_counts();
    no_cross_no_uncross();
    collection_phase_rules();
    return finish("test_auction");
}
