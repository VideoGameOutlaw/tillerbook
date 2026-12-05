// Market data feed: the builder's own rules, and books rebuilt from engine output.
#include <cstdint>
#include <string>

#include "check.hpp"
#include "tillerbook/feed.hpp"

using namespace th;
using tb::BookBuilder;
using tb::FeedMsg;
using tb::FeedType;

static void builder_rules() {
    BookBuilder b;
    std::uint64_t seq = 0;
    auto msg = [&](FeedType t, Side side, tb::OrderId id, tb::Price px, tb::Qty q) {
        return FeedMsg{t, side, 1, id, px, q, ++seq};
    };
    CHECK(b.apply(msg(FeedType::Add, Side::Buy, 1, 100, 10)));
    CHECK(b.apply(msg(FeedType::Add, Side::Buy, 2, 100, 10)));
    CHECK(b.apply(msg(FeedType::Add, Side::Sell, 3, 105, 7)));
    CHECK(!b.apply(msg(FeedType::Add, Side::Buy, 1, 100, 10))); // duplicate id
    CHECK(b.apply(msg(FeedType::Replace, Side::Buy, 1, 100, 12))); // back of the queue
    auto vb = b.book(1);
    CHECK_EQ(CHECK_AT(vb.bids, 0).id, 2u);
    CHECK_EQ(CHECK_AT(vb.bids, 1).qty, 12);
    CHECK(b.apply(msg(FeedType::Execute, Side::Sell, 3, 105, 7))); // full execution removes
    CHECK(b.book(1).asks.empty());
    CHECK(!b.apply(msg(FeedType::Execute, Side::Buy, 2, 100, 11))); // more than shown
    CHECK(!b.apply(msg(FeedType::Execute, Side::Sell, 2, 100, 1))); // wrong side of the book
    CHECK(b.apply(msg(FeedType::Cancel, Side::Buy, 2, 100, 4)));
    CHECK_EQ(CHECK_AT(b.book(1).bids, 0).qty, 6);
    CHECK(b.apply(msg(FeedType::Delete, Side::Buy, 2, 0, 0)));
    CHECK(!b.apply(msg(FeedType::Delete, Side::Buy, 2, 0, 0)));
    CHECK_EQ(b.size(), 1u);
}

// Every message carries a sequence number; a consumer must notice a replayed, a skipped or a
// swapped message even when its content would still fit the book.
static void builder_sequence() {
    BookBuilder b;
    CHECK(b.apply(FeedMsg{FeedType::Add, Side::Buy, 1, 1, 100, 10, 1}));
    CHECK(b.apply(FeedMsg{FeedType::Execute, Side::Buy, 1, 1, 100, 3, 2}));
    CHECK(!b.apply(FeedMsg{FeedType::Execute, Side::Buy, 1, 1, 100, 3, 2})); // duplicate
    CHECK(b.error().find("duplicate") != std::string::npos);
    CHECK_EQ(CHECK_AT(b.book(1).bids, 0).qty, 7);
    BookBuilder g;
    CHECK(g.apply(FeedMsg{FeedType::Add, Side::Buy, 1, 1, 100, 10, 1}));
    CHECK(!g.apply(FeedMsg{FeedType::Add, Side::Buy, 1, 2, 100, 10, 3})); // message 2 lost
    CHECK(g.error().find("gap") != std::string::npos);
    BookBuilder o;
    CHECK(!o.apply(FeedMsg{FeedType::Add, Side::Buy, 1, 1, 100, 10, 2})); // arrives before 1
    // the engine numbers its feed 1, 2, 3, ... across messages and instruments
    Engine e(instruments());
    Output out;
    e.process(limit(1, Side::Buy, 100, 5), out);
    e.process(limit(2, Side::Sell, 200, 5, Tif::Day, 2), out);
    e.process(limit(3, Side::Sell, 100, 2), out);
    CHECK_EQ(out.feed.size(), 3u);
    for (std::size_t i = 0; i < out.feed.size(); ++i) CHECK_EQ(out.feed[i].seq, i + 1);
}

// A scripted session touching every feed path; the rebuilt book must match after each step.
static void engine_feed_matches_book() {
    Engine e(instruments());
    BookBuilder b;
    std::vector<Msg> script;
    Msg ice = limit(1, Side::Sell, 100, 25);
    ice.display = 4;
    script.push_back(ice);
    script.push_back(limit(2, Side::Sell, 100, 6));
    script.push_back(limit(3, Side::Sell, 102, 6));
    script.push_back(limit(4, Side::Buy, 100, 9));   // eats the iceberg slice, refresh
    script.push_back(replace(2, 100, 3));            // partial cancel keeps place
    script.push_back(replace(3, 101, 6));            // replace moves
    script.push_back(limit(5, Side::Buy, 98, 10));
    script.push_back(replace(5, 101, 20));           // replace that trades, then rests
    Msg stp = limit(6, Side::Sell, 98, 30);
    stp.owner = 9;
    script.push_back(stp);
    Msg dec = limit(7, Side::Buy, 98, 12);
    dec.owner = 9;
    dec.stp = Stp::Decrement;
    script.push_back(dec); // reduces order 6 in place
    script.push_back(limit(8, Side::Buy, 90, 5));
    script.push_back(cancel(8));
    script.push_back(phase(Phase::Auction));
    script.push_back(limit(9, Side::Buy, 110, 40));
    script.push_back(phase(Phase::Continuous));
    for (const Msg& m : script) {
        Output out;
        e.process(m, out);
        for (const auto& f : out.feed) CHECK(b.apply(f));
        CHECK(b.book(1) == e.visible(1));
        CHECK(e.check_invariants().empty());
    }
}

int main() {
    builder_rules();
    builder_sequence();
    engine_feed_matches_book();
    return finish("test_feed");
}
