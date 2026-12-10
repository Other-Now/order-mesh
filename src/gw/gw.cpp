// gw: order-entry gateway (adapted from trading-microservices' gw-svc).
//
// Clients send NewOrders over raw TCP. The gateway stamps a routing id into cl_ord_id, sends the
// order to a live risk replica (round-robin; the risk links are tcp or grpc), and when the ack
// comes back restores the client's id. ord_key is never touched: the matcher dedups on it.
//
// Failover: each risk link has an in-flight map. If the link drops (replica killed), its in-flight
// orders are replayed in original order to the surviving replicas. An ack is forwarded only if its
// order is still in the map, so the client sees exactly one ack per order. With no live replica the
// order is rejected (fail closed, never passed unchecked). --replay 0 is the naive control.
#include <algorithm>
#include <csignal>
#include <cstdlib>
#include <unordered_map>

#include "../common/link.hpp"

using namespace om;

namespace {

struct Pending {
    uint32_t client;
    uint64_t client_id;
    Msg m;
};

struct RiskLink {
    std::string addr;
    LinkPtr l;   // null while down
    std::unordered_map<uint64_t, Pending> inflight;
    uint64_t sent = 0;
};

}  // namespace

int main(int argc, char** argv) {
    Args a(argc, argv);
    const uint16_t port = a.num("port", 7101);
    const std::string transport = a.str("transport", "tcp");
    const bool batch = a.num("batch", 1);
    const bool replay = a.num("replay", 1);
    const auto addrs = split_csv(a.str("risk", "127.0.0.1:7201"));
    log("gw", "port=%u risk=%s transport=%s replay=%d", port, a.str("risk", "127.0.0.1:7201").c_str(),
        transport.c_str(), replay);

    asio::io_context io;
    IoStats st;
    std::vector<RiskLink> links;
    for (auto& s : addrs) links.push_back({s, nullptr, {}, 0});
    std::unordered_map<uint32_t, std::shared_ptr<RecConn<Msg>>> clients;
    uint32_t next_client = 0;
    uint64_t next_id = 0, orders_in = 0, replayed = 0, dropped = 0, no_risk = 0, stray = 0;
    size_t rr = 0;

    auto deliver = [&](uint32_t client, Msg& m) {
        auto it = clients.find(client);
        if (it == clients.end()) return;
        m.t[T_GW_OUT_RESP] = now_ns();
        it->second->send(m);
    };

    auto route = [&](Pending p) {
        RiskLink* L = nullptr;
        for (size_t k = 0; k < links.size() && !L; ++k) {
            RiskLink& c = links[rr++ % links.size()];
            if (c.l) L = &c;
        }
        if (!L) {
            ++no_risk;
            Msg r = p.m;
            r.type = kAck;
            r.verdict = kReject;
            r.reason = kNoRisk;
            r.cl_ord_id = p.client_id;
            deliver(p.client, r);
            return;
        }
        const uint64_t id = ++next_id;
        p.m.cl_ord_id = id;
        p.m.t[T_GW_OUT] = now_ns();
        L->l->send(p.m);
        L->inflight.emplace(id, p);
        ++L->sent;
    };

    std::function<void(size_t)> connect_risk = [&](size_t i) {
        connect_link(io, links[i].addr, transport, batch, &st, [&, i](LinkPtr l) {
            links[i].l = l;
            log("gw", "risk %s up", links[i].addr.c_str());
            l->start(
                [&, i](Link&, Msg& m) {
                    if (m.type != kAck) return;
                    auto& inf = links[i].inflight;
                    auto it = inf.find(m.cl_ord_id);
                    if (it == inf.end()) {
                        ++stray;
                        return;
                    }
                    const Pending p = it->second;
                    inf.erase(it);
                    m.t[T_GW_IN_RESP] = now_ns();
                    m.cl_ord_id = p.client_id;
                    deliver(p.client, m);
                },
                [&, i](Link&) {
                    RiskLink& L = links[i];
                    L.l.reset();
                    std::vector<std::pair<uint64_t, Pending>> lost(L.inflight.begin(), L.inflight.end());
                    L.inflight.clear();
                    std::sort(lost.begin(), lost.end(), [](auto& x, auto& y) { return x.first < y.first; });
                    log("gw", "risk %s DOWN with %zu in flight -> %s", L.addr.c_str(), lost.size(),
                        replay ? "replaying" : "dropping");
                    for (auto& [id, p] : lost) {
                        if (replay) {
                            ++replayed;
                            route(p);
                        } else {
                            ++dropped;
                        }
                    }
                    connect_risk(i);
                });
        });
    };
    for (size_t i = 0; i < links.size(); ++i) connect_risk(i);

    auto acc = listen_on(io, port);
    accept_loop(*acc, [&](tcp::socket s) {
        auto c = std::make_shared<RecConn<Msg>>(std::move(s), batch, &st);
        c->id = ++next_client;
        clients[c->id] = c;
        c->start(
            [&](RecConn<Msg>& conn, Msg& m) {
                if (m.type != kNewOrder) return;
                m.t[T_GW_IN] = now_ns();
                ++orders_in;
                route(Pending{conn.id, m.cl_ord_id, m});
            },
            [&](RecConn<Msg>& conn) { clients.erase(conn.id); });
    });

    Metrics metrics(io, "gw", a.num("metrics", 0));
    metrics.add("orders_in_total", [&] { return double(orders_in); });
    metrics.add("replayed_total", [&] { return double(replayed); });
    metrics.add("no_risk_total", [&] { return double(no_risk); });
    metrics.add("risk_links_up", [&] {
        double n = 0;
        for (auto& L : links) n += L.l != nullptr;
        return n;
    });
    metrics.add("inflight", [&] {
        double n = 0;
        for (auto& L : links) n += double(L.inflight.size());
        return n;
    });

    asio::signal_set sig(io, SIGINT, SIGTERM);
    sig.async_wait([&](error_code, int) { io.stop(); });
    io.run();
    std::fprintf(stderr,
                 "{\"svc\":\"gw\",\"orders_in\":%llu,\"replayed\":%llu,\"dropped\":%llu,\"no_risk\":%llu,\"stray\":%llu,"
                 "\"msgs_in\":%llu,\"reads\":%llu,\"msgs_out\":%llu,\"writes\":%llu,\"per_risk\":[",
                 (unsigned long long)orders_in, (unsigned long long)replayed, (unsigned long long)dropped,
                 (unsigned long long)no_risk, (unsigned long long)stray, (unsigned long long)st.msgs_in,
                 (unsigned long long)st.reads, (unsigned long long)st.msgs_out, (unsigned long long)st.writes);
    for (size_t i = 0; i < links.size(); ++i) std::fprintf(stderr, "%s%llu", i ? "," : "", (unsigned long long)links[i].sent);
    std::fprintf(stderr, "]}\n");
    std::_Exit(0);
}
