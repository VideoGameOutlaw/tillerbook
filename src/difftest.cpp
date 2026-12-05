// Runs the same random messages through Engine and Reference and checks, after every message:
// identical execution reports, identical books (prices, quantities, priority stamps), the
// engine's structural invariants, quantity conservation, and that the book rebuilt from the
// market data feed equals the engine's visible book.
#include "tillerbook/difftest.hpp"

#include <string>
#include <unordered_map>
#include <vector>

#include "tillerbook/engine.hpp"
#include "tillerbook/feed.hpp"
#include "tillerbook/reference.hpp"

namespace tb {

namespace {

std::string dump(const std::vector<Event>& v) {
    std::string s;
    for (const auto& e : v) s += "    " + describe(e) + "\n";
    return s;
}

std::string first_difference(const BookView& a, const BookView& b) {
    if (a.phase != b.phase) return "phase differs";
    if (a.last != b.last) return "last trade price " + std::to_string(a.last) + " vs " + std::to_string(b.last);
    auto cmp = [](const std::vector<OrderView>& x, const std::vector<OrderView>& y, const char* name) -> std::string {
        if (x.size() != y.size())
            return std::string(name) + " count " + std::to_string(x.size()) + " vs " + std::to_string(y.size());
        for (std::size_t i = 0; i < x.size(); ++i)
            if (!(x[i] == y[i]))
                return std::string(name) + "[" + std::to_string(i) + "] id " + std::to_string(x[i].id) + " leaves " +
                       std::to_string(x[i].leaves) + " vis " + std::to_string(x[i].visible) + " stamp " +
                       std::to_string(x[i].stamp) + " vs id " + std::to_string(y[i].id) + " leaves " +
                       std::to_string(y[i].leaves) + " vis " + std::to_string(y[i].visible) + " stamp " +
                       std::to_string(y[i].stamp);
        return {};
    };
    std::string d = cmp(a.bids, b.bids, "bids");
    if (d.empty()) d = cmp(a.asks, b.asks, "asks");
    if (d.empty()) d = cmp(a.stops, b.stops, "stops");
    return d;
}

} // namespace

DiffStats run_differential(const DiffOptions& opt) {
    DiffStats st;
    FlowConfig fc = opt.flow;
    if (fc.instruments.empty()) fc.instruments = fuzz_instruments();
    Engine eng(fc.instruments, 1u << 16);
    Reference ref(fc.instruments);
    BookBuilder builder;
    Flow flow(fc, opt.seed);
    Output out;
    out.events.reserve(1024);
    out.feed.reserve(1024);
    std::vector<Event> refOut;
    std::unordered_map<OrderId, Qty> open; // quantity each live order should still have

    auto fail = [&](const Msg& m, const std::string& what) {
        st.ok = false;
        st.error = "seed " + std::to_string(opt.seed) + " message " + std::to_string(st.messages) + ": " + describe(m) +
                   "\n  " + what + "\n  engine:\n" + dump(out.events) + "  reference:\n" + dump(refOut);
    };

    for (std::uint64_t i = 0; i < opt.count; ++i) {
        const Msg m = flow.next();
        out.clear();
        refOut.clear();
        eng.process(m, out);
        ref.process(m, refOut);
        ++st.messages;
        st.events += out.events.size();
        if (out.events != refOut) {
            fail(m, "execution reports differ");
            return st;
        }
        // quantity conservation, tracked purely from the reports
        for (const Event& e : out.events) {
            switch (e.kind) {
            case Ev::Accepted: open[e.id] = e.qty; break;
            case Ev::Replaced: open[e.id] = e.qty; break;
            case Ev::Fill:
            case Ev::Reduced:
            case Ev::Cancelled: {
                auto it = open.find(e.id);
                if (it == open.end() || it->second < e.qty || it->second - e.qty != e.leaves) {
                    fail(m, "quantity not conserved for order " + std::to_string(e.id));
                    return st;
                }
                it->second -= e.qty;
                if (e.kind == Ev::Cancelled && it->second != 0) {
                    fail(m, "cancel left quantity behind");
                    return st;
                }
                if (it->second == 0) open.erase(it);
                if (e.kind == Ev::Fill) ++st.fills;
                if (e.reason == Reason::SelfTrade) ++st.selfTrades;
                break;
            }
            case Ev::Uncross: ++st.uncrosses; break;
            case Ev::Triggered: ++st.triggers; break;
            case Ev::Rejected:
            case Ev::CancelRejected:
            case Ev::ReplaceRejected: ++st.rejects; break;
            default: break;
            }
        }
        if (open.size() != eng.live_orders()) {
            fail(m, "reports say " + std::to_string(open.size()) + " live orders, engine holds " +
                        std::to_string(eng.live_orders()));
            return st;
        }
        for (const FeedMsg& f : out.feed) {
            if (!builder.apply(f)) {
                fail(m, "feed rejected: " + builder.error());
                return st;
            }
        }
        flow.observe(out.events);
        const std::string inv = eng.check_invariants();
        if (!inv.empty()) {
            fail(m, "invariant broken: " + inv);
            return st;
        }
        if (opt.compareBooksEveryMessage || i + 1 == opt.count) {
            for (const auto& c : fc.instruments) {
                if (opt.compareBooksEveryMessage && c.id != m.instr && i + 1 != opt.count) continue;
                const BookView ev = eng.view(c.id);
                const std::string d = first_difference(ev, ref.view(c.id));
                if (!d.empty()) {
                    fail(m, "books differ: " + d);
                    return st;
                }
                for (const auto* list : {&ev.bids, &ev.asks, &ev.stops})
                    for (const auto& o : *list) {
                        auto it = open.find(o.id);
                        if (it == open.end() || it->second != o.leaves) {
                            fail(m, "book leaves disagree with reports for order " + std::to_string(o.id));
                            return st;
                        }
                    }
                if (!(builder.book(c.id) == eng.visible(c.id))) {
                    fail(m, "feed-built book differs from the engine's visible book");
                    return st;
                }
                const AuctionResult a = eng.indicative(c.id), b = ref.equilibrium(c.id);
                if (a.price != b.price || a.volume != b.volume || a.imbalance != b.imbalance) {
                    fail(m, "indicative auction price differs");
                    return st;
                }
            }
        }
    }
    return st;
}

} // namespace tb
