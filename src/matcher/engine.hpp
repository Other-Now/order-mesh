// Price-time priority limit order book per symbol, as a pure class (no I/O) so it can be unit-tested
// and replayed deterministically: the same sequence of execute() calls always produces the same
// fills with the same sequence numbers. That is what lets the matcher rebuild its exact state from
// the journal after a crash, and lets subscribers resume the fill feed from a sequence number.
#pragma once
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <vector>

#include "../common/msg.hpp"

namespace om {

struct Resting {
    uint64_t ord_key;
    uint32_t account;
    uint32_t qty;
};

struct Book {
    std::map<int64_t, std::deque<Resting>, std::greater<int64_t>> bids;   // best = highest
    std::map<int64_t, std::deque<Resting>> asks;                          // best = lowest
    size_t resting = 0;
};

struct ExecResult {
    uint32_t filled = 0;
    int64_t last_px = 0;
    bool rested = false;
};

class Engine {
public:
    explicit Engine(uint32_t nsym, size_t max_resting_per_symbol = 20000) : books_(nsym), cap_(max_resting_per_symbol) {}

    // Matches an order against the opposite side; a DAY order's remainder rests (unless the symbol's
    // book is at its cap, which bounds memory under synthetic load), an IOC remainder is cancelled.
    // Every trade appends two Fills (aggressor first) to `out`.
    ExecResult execute(const Msg& o, uint64_t now, std::vector<Fill>& out) {
        ExecResult r;
        Book& b = books_.at(o.symbol);
        uint32_t left = o.qty;
        auto cross = [&](auto& opp, auto better_or_equal) {
            while (left && !opp.empty()) {
                auto it = opp.begin();
                if (!better_or_equal(it->first)) break;
                auto& q = it->second;
                while (left && !q.empty()) {
                    Resting& rest = q.front();
                    const uint32_t x = std::min(left, rest.qty);
                    ++trade_id_;
                    out.push_back(fill(o.ord_key, o.symbol, o.account, o.side, it->first, x, true, now));
                    out.push_back(fill(rest.ord_key, o.symbol, rest.account, o.side == kBuy ? kSell : kBuy, it->first, x, false, now));
                    left -= x;
                    rest.qty -= x;
                    r.filled += x;
                    r.last_px = it->first;
                    if (rest.qty == 0) {
                        q.pop_front();
                        --b.resting;
                    }
                }
                if (q.empty()) opp.erase(it);
            }
        };
        if (o.side == kBuy) cross(b.asks, [&](int64_t px) { return px <= o.price; });
        else cross(b.bids, [&](int64_t px) { return px >= o.price; });
        if (left && o.tif == kDay && b.resting < cap_) {
            Resting rest{o.ord_key, o.account, left};
            if (o.side == kBuy) b.bids[o.price].push_back(rest);
            else b.asks[o.price].push_back(rest);
            ++b.resting;
            r.rested = true;
        }
        ++orders_;
        return r;
    }

    uint64_t fills() const { return seq_; }
    uint64_t trades() const { return trade_id_; }
    uint64_t orders() const { return orders_; }
    size_t resting() const {
        size_t n = 0;
        for (auto& b : books_) n += b.resting;
        return n;
    }
    const Book& book(uint32_t s) const { return books_.at(s); }

private:
    Fill fill(uint64_t key, uint32_t sym, uint32_t acct, uint8_t side, int64_t px, uint32_t qty, bool aggr, uint64_t now) {
        Fill f;
        f.seq = ++seq_;
        f.trade_id = trade_id_;
        f.ord_key = key;
        f.symbol = sym;
        f.account = acct;
        f.price = px;
        f.qty = qty;
        f.side = side;
        f.aggressor = aggr;
        f.t_match = now;
        return f;
    }

    std::vector<Book> books_;
    size_t cap_;
    uint64_t seq_ = 0, trade_id_ = 0, orders_ = 0;
};

// Order-independent digest of a set of fills: equal digests (and counts) on both ends mean the
// positions service applied exactly the matcher's fills, each once. Shared with the Go service.
inline uint64_t fill_digest_term(const Fill& f) {
    auto mix = [](uint64_t x) {
        x += 0x9E3779B97F4A7C15ull;
        x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
        x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
        return x ^ (x >> 31);
    };
    return mix(f.seq ^ mix(f.account ^ (uint64_t(f.symbol) << 32)) ^ mix(uint64_t(f.price) ^ (uint64_t(f.qty) << 40) ^ f.side));
}

}  // namespace om
