// Unit tests for the matching engine (no sockets). Plain asserts, no framework.
#include <cstdio>
#include <cstdlib>
#include <random>

#include "../src/matcher/engine.hpp"

using namespace om;

static int failures = 0;
#define CHECK(c)                                                              \
    do {                                                                      \
        if (!(c)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            ++failures;                                                       \
        }                                                                     \
    } while (0)

static Msg order(uint64_t key, uint8_t side, int64_t px, uint32_t qty, uint8_t tif = kDay, uint32_t acct = 1) {
    Msg m;
    m.type = kNewOrder;
    m.ord_key = key;
    m.symbol = 0;
    m.account = acct;
    m.side = side;
    m.price = px;
    m.qty = qty;
    m.tif = tif;
    return m;
}

static void price_time_priority() {
    Engine e(1);
    std::vector<Fill> f;
    e.execute(order(1, kSell, 101, 10), 0, f);
    e.execute(order(2, kSell, 100, 10), 0, f);   // better price, later
    e.execute(order(3, kSell, 100, 10), 0, f);   // same price, later still
    CHECK(f.empty());
    CHECK(e.resting() == 3);
    auto r = e.execute(order(4, kBuy, 101, 25, kIoc), 0, f);
    CHECK(r.filled == 25);
    CHECK(f.size() == 6);   // 3 trades x 2 sides
    CHECK(f[1].ord_key == 2 && f[1].qty == 10 && f[1].price == 100);
    CHECK(f[3].ord_key == 3 && f[3].qty == 10 && f[3].price == 100);
    CHECK(f[5].ord_key == 1 && f[5].qty == 5 && f[5].price == 101);
    CHECK(f[0].aggressor && !f[1].aggressor);
    CHECK(f[0].side == kBuy && f[1].side == kSell);
    for (size_t i = 0; i < f.size(); ++i) CHECK(f[i].seq == i + 1);
    CHECK(e.resting() == 1);   // 5 left of order 1
}

static void ioc_does_not_rest_and_limit_respected() {
    Engine e(1);
    std::vector<Fill> f;
    e.execute(order(1, kBuy, 99, 10), 0, f);
    auto r = e.execute(order(2, kSell, 100, 10, kIoc), 0, f);   // does not cross 99
    CHECK(r.filled == 0 && !r.rested);
    CHECK(f.empty());
    r = e.execute(order(3, kSell, 98, 4, kIoc), 0, f);   // crosses at the resting price
    CHECK(r.filled == 4 && r.last_px == 99);
    CHECK(e.resting() == 1);
}

static void cap_bounds_resting() {
    Engine e(1, 5);
    std::vector<Fill> f;
    for (int i = 0; i < 10; ++i) e.execute(order(i + 1, kBuy, 90 + i % 3, 1), 0, f);
    CHECK(e.resting() == 5);
}

// The property recovery depends on: re-executing the same orders gives identical fills.
static void replay_is_deterministic() {
    std::mt19937_64 rng(7);
    std::vector<Msg> orders;
    for (uint64_t k = 1; k <= 20000; ++k) {
        const uint8_t side = rng() & 1;
        const uint8_t tif = rng() % 10 < 3 ? kDay : kIoc;
        const int64_t px = 1000 + int64_t(rng() % 21) - 10;
        Msg m = order(k, side, px, 1 + rng() % 50, tif, rng() % 8);
        m.symbol = rng() % 4;
        orders.push_back(m);
    }
    auto run = [&](size_t n, uint64_t now) {
        Engine e(4);
        std::vector<Fill> f;
        for (size_t i = 0; i < n; ++i) e.execute(orders[i], now, f);
        return std::make_pair(f, e.resting());
    };
    auto [a, ra] = run(orders.size(), 1);
    auto [b, rb] = run(orders.size(), 2);   // a different clock must not matter
    CHECK(a.size() == b.size() && ra == rb);
    uint64_t da = 0, db = 0;
    bool same = a.size() == b.size();
    for (size_t i = 0; same && i < a.size(); ++i) {
        same = a[i].seq == b[i].seq && a[i].ord_key == b[i].ord_key && a[i].qty == b[i].qty && a[i].price == b[i].price;
        da += fill_digest_term(a[i]);
        db += fill_digest_term(b[i]);
    }
    CHECK(same && da == db);
    CHECK(a.size() > 1000);
    // the digest catches an order executed twice (the --dedup 0 failure mode): re-execute the first
    // order from #1000 on whose second execution does something (trades or rests)
    Engine e(4);
    std::vector<Fill> f;
    size_t i = 0;
    for (; i < 1000; ++i) e.execute(orders[i], 0, f);
    for (bool doubled = false; i < orders.size(); ++i) {
        e.execute(orders[i], 0, f);
        if (!doubled) {
            const size_t before = f.size(), rest = e.resting();
            e.execute(orders[i], 0, f);
            doubled = f.size() != before || e.resting() != rest;
        }
    }
    uint64_t dc = 0;
    for (auto& x : f) dc += fill_digest_term(x);
    CHECK(dc != da);
    std::printf("replay: %zu fills, %zu resting, digest %016llx\n", a.size(), ra, (unsigned long long)da);
}

int main() {
    price_time_priority();
    ioc_does_not_rest_and_limit_respected();
    cap_bounds_resting();
    replay_is_deterministic();
    if (failures) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("unit_tests: all passed\n");
}
