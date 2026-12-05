// Determinism: journal round trip, byte-identical replays, snapshot + replay recovery.
#include <cstdint>

#include "check.hpp"
#include "tillerbook/proto.hpp"
#include "tillerbook/sim.hpp"
#include "tillerbook/engine.hpp"

using namespace th;

namespace {

Journal make_journal(std::uint64_t seed, std::size_t n) {
    FlowConfig fc;
    fc.instruments = default_instruments();
    fc.phasePermille = 8;
    Flow flow(fc, seed);
    Engine eng(fc.instruments);
    Journal j;
    j.instruments = fc.instruments;
    Output out;
    for (std::size_t i = 0; i < n; ++i) {
        Msg m = flow.next();
        out.clear();
        eng.process(m, out);
        flow.observe(out.events);
        j.messages.push_back(m);
    }
    return j;
}

std::vector<std::uint8_t> run_all(Engine& e, const std::vector<Msg>& msgs, std::size_t from, std::size_t to) {
    std::vector<std::uint8_t> bytes;
    Output out;
    for (std::size_t i = from; i < to; ++i) {
        out.clear();
        e.process(msgs[i], out);
        for (const auto& ev : out.events) encode_event(ev, bytes);
        for (const auto& f : out.feed) encode_feed(f, bytes);
    }
    return bytes;
}

} // namespace

int main() {
    const Journal j = make_journal(42, 60000);
    const auto raw = write_journal(j);
    Journal back;
    std::string err;
    CHECK(read_journal(raw, back, err));
    CHECK(back.messages == j.messages);
    CHECK_EQ(back.instruments.size(), 2u);
    CHECK(back.instruments[1].symbol == "SIM.BIRCH");

    Engine a(j.instruments), b(j.instruments);
    const auto outA = run_all(a, j.messages, 0, j.messages.size());
    const auto outB = run_all(b, j.messages, 0, j.messages.size());
    CHECK(outA == outB);
    CHECK(outA.size() > 1000000);
    CHECK(a.snapshot() == b.snapshot());

    for (std::size_t cut : {std::size_t{0}, std::size_t{1}, std::size_t{12345}, std::size_t{40000}, j.messages.size()}) {
        Engine first(j.instruments);
        auto bytes = run_all(first, j.messages, 0, cut);
        const auto snap = first.snapshot();
        Engine second(j.instruments);
        CHECK(second.restore(snap));
        CHECK(second.snapshot() == snap);
        CHECK(second.check_invariants().empty());
        const auto rest = run_all(second, j.messages, cut, j.messages.size());
        bytes.insert(bytes.end(), rest.begin(), rest.end());
        CHECK(bytes == outA);
    }

    // corrupt inputs are refused
    Engine c(j.instruments);
    auto snap = a.snapshot();
    snap.pop_back();
    CHECK(!c.restore(snap));
    // a damaged field is refused instead of being masked into range, and the engine is left
    // empty and consistent rather than half restored
    {
        Engine src(instruments());
        Output o;
        src.process(limit(1, Side::Sell, 100, 10), o);
        src.process(limit(2, Side::Buy, 90, 10), o);
        const auto good = src.snapshot();
        // layout: magic 4, stamp 8, feed seq 8, book count 4, then id 2, phase 1, last 8, dirty 1,
        // bid count 4, first bid: id 8, stamp 8, leaves 4, visible 4, display 4, owner 4, price 4,
        // stop 4, side 1, ord 1, tif 1, stp 1, flags 1
        const std::size_t bid0 = 4 + 8 + 8 + 4 + 2 + 1 + 8 + 1 + 4;
        auto damaged = [&](std::size_t off, std::uint8_t v) {
            auto b = good;
            b[off] = v;
            Engine dst(instruments());
            Output o2;
            dst.process(limit(77, Side::Buy, 50, 1), o2);
            const bool restored = dst.restore(b);
            CHECK(dst.check_invariants().empty());
            if (!restored) CHECK_EQ(dst.live_orders(), 0u);
            return restored;
        };
        CHECK(damaged(bid0 + 8 + 8 + 12 + 4, 99)); // another in-range price: still a legal book
        CHECK(!damaged(bid0 + 8 + 8 + 4, 3));          // visible 3 of 10 on a plain order
        CHECK(!damaged(bid0 + 8 + 8, 0));               // leaves 0
        CHECK(!damaged(bid0 + 8 + 8 + 4, 11));          // visible above leaves
        CHECK(!damaged(bid0 + 8 + 8 + 12 + 4 + 4 + 4, 1)); // a bid marked as a sell
        CHECK(!damaged(bid0 + 8 + 8 + 12 + 4 + 4 + 4 + 2, 7)); // time in force out of range
        CHECK(!damaged(bid0 + 8 + 8 + 12 + 4, 0xE8));        // price far outside the book
        CHECK(!damaged(4 + 8 + 8 + 4 + 2, 9));               // phase out of range
        Engine dst(instruments());
        CHECK(dst.restore(good));
        Output o3;
        dst.process(limit(3, Side::Sell, 95, 1), o3);
        CHECK_EQ(CHECK_AT(o3.feed, 0).seq, 3u); // the feed numbering continues across a restore
    }
    std::vector<std::uint8_t> bad(raw.begin(), raw.begin() + 100);
    bad.push_back(1);
    bad.push_back(99); // wrong length for a New message
    CHECK(!read_journal(bad, back, err));
    std::vector<std::uint8_t> one;
    Msg m = limit(5, Side::Buy, 10, 1);
    encode_msg(m, one);
    CHECK_EQ(one.size(), static_cast<std::size_t>(kLenNew));
    one[4] = 7; // side byte out of range
    ByteReader r{one};
    Msg out;
    CHECK(!decode_msg(r, out));
    return finish("test_replay");
}
