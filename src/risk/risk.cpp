// risk: stateless pre-trade checks between the gateway and the matcher.
//
// Rejects are answered straight back to the gateway. Accepted orders go to the matcher; each one
// stays in an in-flight map (keyed by a risk-local routing id) until the matcher acks it. If the
// matcher link drops, new orders queue, and when it comes back every in-flight order is re-sent in
// original order. Some of those were already journaled by the matcher before it died: the matcher
// answers them from its dedup map instead of executing them again.
//
// Statelessness is what makes killing risk cheap: the gateway replays a dead risk replica's
// in-flight orders to another replica, and the matcher dedups any that had already reached it.
#include <algorithm>
#include <csignal>
#include <cstdlib>
#include <map>

#include "../common/link.hpp"

using namespace om;

namespace {

struct Limits {
    uint32_t max_qty = 1000;
    int64_t max_notional = 1'000'000'000;   // ticks
    uint32_t band_bps = 500;                // +/- 5% of the reference price
};

Reason check(const Msg& o, const Limits& L, uint32_t nsym) {
    if (o.qty == 0 || o.qty > L.max_qty || o.symbol >= nsym) return kBadQty;
    const int64_t ref = base_price(o.symbol);
    if (std::llabs(o.price - ref) * 10000 > ref * int64_t(L.band_bps)) return kPriceBand;
    if (static_cast<__int128>(o.price) * o.qty > L.max_notional) return kNotional;
    return kOk;
}

struct InFlight {
    std::weak_ptr<Link> gw;
    uint64_t gw_id;   // the gateway's routing id, restored on the ack
    Msg m;
};

}  // namespace

int main(int argc, char** argv) {
    Args a(argc, argv);
    const uint16_t port = a.num("port", 7201);
    const uint32_t id = a.num("id", 1);
    const std::string transport = a.str("transport", "tcp");             // gw -> risk links
    const std::string mtransport = a.str("matcher-transport", transport);  // risk -> matcher link
    const std::string matcher = a.str("matcher", "127.0.0.1:7301");
    const bool batch = a.num("batch", 1);
    const bool replay = a.num("replay", 1);
    const uint32_t nsym = a.num("symbols", 100);
    log("risk", "id=%u port=%u transport=%s matcher=%s(%s) replay=%d", id, port, transport.c_str(), matcher.c_str(),
        mtransport.c_str(), replay);

    asio::io_context io;
    IoStats st;
    Limits L;
    LinkPtr up;                             // matcher link, null while down
    std::map<uint64_t, InFlight> inflight;  // ordered by id = send order, for replay
    uint64_t next_id = 0;
    uint64_t checked = 0, rejected = 0, replayed = 0, dropped = 0, stray = 0, matcher_ups = 0;

    auto to_matcher = [&](uint64_t rid, Msg m) {
        m.cl_ord_id = rid;
        m.t[T_RISK_OUT] = now_ns();
        up->send(m);
    };

    std::function<void()> connect_matcher = [&] {
        connect_link(io, matcher, mtransport, batch, &st, [&](LinkPtr l) {
            up = l;
            ++matcher_ups;
            log("risk", "matcher up (%zu in flight to %s)", inflight.size(), replay ? "re-send" : "drop");
            l->start(
                [&](Link&, Msg& m) {
                    if (m.type != kAck) return;
                    auto it = inflight.find(m.cl_ord_id);
                    if (it == inflight.end()) {
                        ++stray;
                        return;
                    }
                    InFlight f = std::move(it->second);
                    inflight.erase(it);
                    auto gw = f.gw.lock();
                    if (!gw) return;   // gateway link died; the gateway replays the order elsewhere
                    m.t[T_RISK_IN_RESP] = now_ns();
                    m.cl_ord_id = f.gw_id;
                    m.t[T_RISK_OUT_RESP] = now_ns();
                    gw->send(m);
                },
                [&](Link&) {
                    up.reset();
                    log("risk", "matcher DOWN, %zu in flight", inflight.size());
                    if (!replay) {
                        dropped += inflight.size();
                        inflight.clear();
                    }
                    connect_matcher();
                });
            for (auto& [rid, f] : inflight) {   // in send order
                ++replayed;
                to_matcher(rid, f.m);
            }
        });
    };
    connect_matcher();

    auto on_order = [&](Link& gw, Msg& m) {
        if (m.type != kNewOrder) return;
        m.t[T_RISK_IN] = now_ns();
        m.risk_id = id;
        ++checked;
        const Reason r = check(m, L, nsym);
        if (r != kOk) {
            ++rejected;
            Msg ack = m;
            ack.type = kAck;
            ack.verdict = kReject;
            ack.reason = r;
            ack.t[T_RISK_OUT_RESP] = now_ns();
            gw.send(ack);
            return;
        }
        const uint64_t rid = ++next_id;
        inflight.emplace(rid, InFlight{gw.self, m.cl_ord_id, m});
        if (up) to_matcher(rid, m);   // else: queued in inflight, sent when the matcher is back
    };

    std::unique_ptr<tcp::acceptor> keep;
    serve_links(io, port, transport, batch, &st, [&](LinkPtr l) {
        log("risk", "gateway connected (%s)", transport.c_str());
        l->start(on_order, [](Link&) {});
    }, keep);

    Metrics metrics(io, "risk-" + std::to_string(id), a.num("metrics", 0));
    metrics.add("orders_checked_total", [&] { return double(checked); });
    metrics.add("orders_rejected_total", [&] { return double(rejected); });
    metrics.add("inflight", [&] { return double(inflight.size()); });
    metrics.add("replayed_total", [&] { return double(replayed); });
    metrics.add("matcher_up", [&] { return up ? 1.0 : 0.0; });

    asio::signal_set sig(io, SIGINT, SIGTERM);
    sig.async_wait([&](error_code, int) { io.stop(); });
    io.run();
    std::fprintf(stderr,
                 "{\"svc\":\"risk\",\"id\":%u,\"checked\":%llu,\"rejected\":%llu,\"replayed\":%llu,\"dropped\":%llu,"
                 "\"stray\":%llu,\"matcher_ups\":%llu,\"msgs_in\":%llu,\"reads\":%llu,\"msgs_out\":%llu,\"writes\":%llu}\n",
                 id, (unsigned long long)checked, (unsigned long long)rejected, (unsigned long long)replayed,
                 (unsigned long long)dropped, (unsigned long long)stray, (unsigned long long)matcher_ups,
                 (unsigned long long)st.msgs_in, (unsigned long long)st.reads, (unsigned long long)st.msgs_out,
                 (unsigned long long)st.writes);
    std::_Exit(0);   // detached gRPC threads may still be blocked in Read()
}
