// md-pub: market-data publisher. Subscribes to the matcher's fill feed and fans trade prints out
// to any number of TCP subscribers (one 64-byte Fill record per print, the aggressor side).
//
// --conflate-us 0   forward every print as it arrives
// --conflate-us N   keep only the latest print per symbol and flush every N us: a slow subscriber
//                   or a burst costs at most one record per symbol per interval
// After a matcher restart it resubscribes from the last fill it saw, so no print is lost or repeated.
#include <csignal>
#include <cstdlib>
#include <unordered_map>

#include "../common/net.hpp"

using namespace om;

int main(int argc, char** argv) {
    Args a(argc, argv);
    const uint16_t port = a.num("port", 7501);
    const std::string src = a.str("matcher", "127.0.0.1:7401");
    const uint64_t conflate_us = a.num("conflate-us", 0);
    log("mdpub", "port=%u matcher-fills=%s conflate=%lluus", port, src.c_str(), (unsigned long long)conflate_us);

    asio::io_context io;
    IoStats st, sst;
    std::unordered_map<uint32_t, std::shared_ptr<RecConn<Fill>>> subs;
    uint32_t next = 0;
    uint64_t last_seq = UINT64_MAX;   // live only until we have seen a fill, then resume from it
    uint64_t prints_in = 0, prints_out = 0, conflated = 0;
    std::unordered_map<uint32_t, Fill> latest;   // conflation buffer, per symbol

    auto fan_out = [&](const Fill& f) {
        for (auto& [id, s] : subs) s->send(f);
        prints_out += subs.size();
    };

    std::function<void()> connect = [&] {
        connect_retry(io, src, [&](tcp::socket sock) {
            auto c = std::make_shared<RecConn<Fill>>(std::move(sock), true, &st);
            log("mdpub", "fill feed up, from seq %llu", (unsigned long long)last_seq);
            c->start(
                [&](RecConn<Fill>&, Fill& f) {
                    last_seq = f.seq;
                    if (!f.aggressor) return;   // one print per trade
                    ++prints_in;
                    if (!conflate_us) return fan_out(f);
                    auto [it, fresh] = latest.try_emplace(f.symbol, f);
                    if (!fresh) {
                        it->second = f;
                        ++conflated;
                    }
                },
                [&](RecConn<Fill>&) {
                    log("mdpub", "fill feed DOWN");
                    connect();
                });
            Fill req;
            req.from_seq = last_seq;
            c->send(req);
        });
    };
    connect();

    asio::steady_timer tick(io);
    std::function<void()> arm = [&] {
        tick.expires_after(std::chrono::microseconds(conflate_us));
        tick.async_wait([&](error_code ec) {
            if (ec) return;
            for (auto& [s, f] : latest) fan_out(f);
            latest.clear();
            arm();
        });
    };
    if (conflate_us) arm();

    auto acc = listen_on(io, port);
    accept_loop(*acc, [&](tcp::socket s) {
        auto c = std::make_shared<RecConn<Fill>>(std::move(s), true, &sst);
        c->id = ++next;
        subs[c->id] = c;
        c->start([](RecConn<Fill>&, Fill&) {}, [&](RecConn<Fill>& x) { subs.erase(x.id); });
    });

    Metrics metrics(io, "mdpub", a.num("metrics", 0));
    metrics.add("prints_in_total", [&] { return double(prints_in); });
    metrics.add("prints_out_total", [&] { return double(prints_out); });
    metrics.add("conflated_total", [&] { return double(conflated); });
    metrics.add("subscribers", [&] { return double(subs.size()); });

    asio::signal_set sig(io, SIGINT, SIGTERM);
    sig.async_wait([&](error_code, int) { io.stop(); });
    io.run();
    std::fprintf(stderr, "{\"svc\":\"mdpub\",\"prints_in\":%llu,\"prints_out\":%llu,\"conflated\":%llu}\n",
                 (unsigned long long)prints_in, (unsigned long long)prints_out, (unsigned long long)conflated);
    std::_Exit(0);
}
