#include "tillerbook/feed.hpp"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace tb {

bool BookBuilder::apply(const FeedMsg& f) {
    auto fail = [&](const char* what) {
        error_ = std::string(what) + " for order " + std::to_string(f.id);
        return false;
    };
    if (f.seq != seq_ + 1) {
        error_ = (f.seq <= seq_ ? "duplicate or out-of-order message " : "gap before message ") + std::to_string(f.seq) +
                 " (expected " + std::to_string(seq_ + 1) + ")";
        return false;
    }
    ++seq_;
    switch (f.type) {
    case FeedType::Add:
        if (orders_.count(f.id)) return fail("add of a known order");
        if (f.qty <= 0) return fail("add with no quantity");
        orders_[f.id] = Entry{f.instr, f.side, f.price, f.qty, seq_};
        return true;
    case FeedType::Execute:
    case FeedType::Cancel: {
        auto it = orders_.find(f.id);
        if (it == orders_.end()) return fail("execute/cancel of an unknown order");
        if (it->second.instr != f.instr || it->second.side != f.side) return fail("execute/cancel on the wrong book");
        if (f.qty <= 0 || f.qty > it->second.qty) return fail("execute/cancel larger than the order");
        if (f.type == FeedType::Cancel && f.qty == it->second.qty) return fail("partial cancel of the whole order");
        it->second.qty -= f.qty;
        if (it->second.qty == 0) orders_.erase(it);
        return true;
    }
    case FeedType::Delete:
        if (!orders_.erase(f.id)) return fail("delete of an unknown order");
        return true;
    case FeedType::Replace: {
        auto it = orders_.find(f.id);
        if (it == orders_.end()) return fail("replace of an unknown order");
        if (it->second.instr != f.instr || it->second.side != f.side) return fail("replace changes instrument or side");
        if (f.qty <= 0) return fail("replace with no quantity");
        it->second.price = f.price;
        it->second.qty = f.qty;
        it->second.seq = seq_; // a replace goes to the back of the queue
        return true;
    }
    case FeedType::Cross:
    case FeedType::Phase: return true;
    }
    return fail("unknown message type");
}

VisBook BookBuilder::book(std::uint16_t instr) const {
    std::vector<std::pair<std::uint64_t, VisOrder>> bids, asks;
    for (const auto& [id, e] : orders_) {
        if (e.instr != instr) continue;
        (e.side == Side::Buy ? bids : asks).push_back({e.seq, VisOrder{id, e.price, e.qty}});
    }
    std::sort(bids.begin(), bids.end(), [](const auto& a, const auto& b) {
        return a.second.price != b.second.price ? a.second.price > b.second.price : a.first < b.first;
    });
    std::sort(asks.begin(), asks.end(), [](const auto& a, const auto& b) {
        return a.second.price != b.second.price ? a.second.price < b.second.price : a.first < b.first;
    });
    VisBook vb;
    for (auto& p : bids) vb.bids.push_back(p.second);
    for (auto& p : asks) vb.asks.push_back(p.second);
    return vb;
}

} // namespace tb
