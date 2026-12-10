// matcher: price-time matching engine with a write-ahead journal and an exactly-once fill feed.
//
// Order path (from risk, over tcp or grpc):
//   1. dedup: if this ord_key was already executed, answer with the ORIGINAL ack (dedup=1) and do
//      nothing else. Risk replays in-flight orders after a matcher restart, and some of them were
//      executed (journaled) just before the kill; without this they would execute twice.
//   2. append the order to the journal, execute it, queue the ack and the fills.
//   3. acks and fills leave only after the journal write that covers them (write-ahead), so
//      anything a client or subscriber has seen is recoverable.
//
// Journal modes (the perf story):
//   --journal-mode naive  one write() per order, then that order's ack
//   --journal-mode group  orders executed in one io_context turn (one read batch from every link)
//                         share one write(); their acks follow it (group commit)
//   --fsync 1             fdatasync() after every journal write (both modes); off by default:
//                         kill -9 loses nothing from the page cache, a power cut would
//
// Restart: the journal is replayed through the same Engine, which is deterministic, so the books,
// the dedup map and every fill's sequence number come back identical. A torn trailing record (kill
// in the middle of write()) is truncated away; that order was never acked, so risk replays it.
//
// Fill feed (--fill-port): subscribers (Go positions service, md-pub) send one Fill record whose
// from_seq says "I have applied everything up to here"; they get every fill after it, then live
// fills. from_seq = UINT64_MAX means live only. Fills are kept in memory (64 B each) for resubscribe.
//
// --dedup 0 is the control for the kill test: replayed orders execute again, and the fills
// digest the positions service reconciles against no longer matches a clean run.
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <csignal>
#include <unordered_map>

#include "../common/link.hpp"
#include "engine.hpp"

using namespace om;

namespace {

struct Done {   // what the original ack said, for answering a replayed copy
    uint32_t filled;
    int64_t last_px;
    uint64_t journal_seq;
};

struct Pending {   // an ack waiting for the journal write that covers its order
    std::weak_ptr<Link> link;
    Msg m;
};

int open_journal(const std::string& path) {
    int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0) {
        std::perror(("open " + path).c_str());
        std::exit(1);
    }
    return fd;
}

void write_all(int fd, const char* p, size_t n) {
    while (n) {
        ssize_t w = ::write(fd, p, n);
        if (w < 0) {
            if (errno == EINTR) continue;
            std::perror("journal write");
            std::exit(1);
        }
        p += w;
        n -= size_t(w);
    }
}

}  // namespace

int main(int argc, char** argv) {
    Args a(argc, argv);
    if (a.kv.count("verify")) {   // offline: count journal records and duplicate ord_keys
        const std::string path = a.str("verify", "");
        int fd = ::open(path.c_str(), O_RDONLY);
        if (fd < 0) return std::perror("open"), 1;
        std::unordered_map<uint64_t, uint32_t> seen;
        Msg m;
        uint64_t n = 0, dups = 0;
        while (::read(fd, &m, sizeof m) == sizeof m) {
            ++n;
            if (seen[m.ord_key]++) ++dups;
        }
        std::printf("{\"journal_records\":%llu,\"distinct_orders\":%zu,\"executed_twice\":%llu}\n",
                    (unsigned long long)n, seen.size(), (unsigned long long)dups);
        return dups ? 3 : 0;
    }

    const uint16_t port = a.num("port", 7301);
    const uint16_t fill_port = a.num("fill-port", 7401);
    const std::string transport = a.str("transport", "tcp");
    const bool batch = a.num("batch", 1);
    const std::string jpath = a.str("journal", "matcher.journal");
    const bool group = a.str("journal-mode", "group") == "group";
    const bool fsync_on = a.num("fsync", 0);
    const bool dedup_on = a.num("dedup", 1);
    const uint32_t nsym = a.num("symbols", 100);
    // Pre-size the per-order containers. Without it, the fills vector doubling and the dedup map
    // rehashing are O(n) copies on the only thread: 17-39 ms stalls at a few hundred thousand
    // orders, which is where the 100k/s p99 tail came from. 0 = no reservation (the control).
    const size_t reserve = a.num("reserve", 4'000'000);
    log("matcher", "port=%u fill-port=%u transport=%s journal=%s mode=%s fsync=%d dedup=%d reserve=%zu", port,
        fill_port, transport.c_str(), jpath.c_str(), group ? "group" : "naive", fsync_on, dedup_on, reserve);

    asio::io_context io;
    IoStats st, fst;
    Engine eng(nsym);
    std::vector<Fill> fills;                    // every fill, index = seq-1
    std::unordered_map<uint64_t, Done> done;    // ord_key -> original ack
    uint64_t jseq = 0;                           // journal records
    uint64_t orders = 0, dups = 0, jwrites = 0, replayed_from_journal = 0;
    uint64_t digest = 0;
    std::vector<Fill> scratch;
    if (reserve) {
        fills.reserve(2 * reserve);   // ~1.1 fills per order in the loadgen mix; pages are touched lazily
        done.reserve(reserve);
    }
    uint64_t apply_max_ns = 0, slow_applies = 0;   // stall detector: one apply() > 1 ms

    auto apply = [&](const Msg& m, uint64_t now) {   // execute + remember; returns the ack fields
        const uint64_t t0 = now_ns();
        struct Timer {
            uint64_t t0;
            uint64_t &mx, &slow;
            size_t nf, nd;
            ~Timer() {
                const uint64_t d = now_ns() - t0;
                mx = std::max(mx, d);
                if (d > 1'000'000 && ++slow <= 50)
                    log("matcher", "slow apply %.1f ms (fills=%zu done=%zu)", d / 1e6, nf, nd);
            }
        } timer{t0, apply_max_ns, slow_applies, fills.size(), done.size()};
        scratch.clear();
        ExecResult r = eng.execute(m, now, scratch);
        for (auto& f : scratch) digest += fill_digest_term(f);
        fills.insert(fills.end(), scratch.begin(), scratch.end());
        ++jseq;
        done[m.ord_key] = Done{r.filled, r.last_px, jseq};
        return r;
    };

    // ---- recovery ----
    {
        const uint64_t t0 = now_ns();
        int fd = ::open(jpath.c_str(), O_RDONLY);
        if (fd >= 0) {
            struct stat sb{};
            fstat(fd, &sb);
            const off_t whole = sb.st_size / off_t(sizeof(Msg)) * off_t(sizeof(Msg));
            Msg m;
            while (::pread(fd, &m, sizeof m, off_t(jseq * sizeof m)) == sizeof m) {
                apply(m, m.t[T_MATCH_IN]);
                ++replayed_from_journal;
            }
            ::close(fd);
            if (whole != sb.st_size) {
                log("matcher", "journal: truncating torn tail (%lld bytes)", (long long)(sb.st_size - whole));
                if (::truncate(jpath.c_str(), whole) != 0) std::perror("truncate");
            }
        }
        log("matcher", "recovered %llu orders, %zu fills, %zu resting from journal in %.1f ms",
            (unsigned long long)replayed_from_journal, fills.size(), eng.resting(), (now_ns() - t0) / 1e6);
    }
    const int jfd = open_journal(jpath);

    // ---- fill feed ----
    struct Sub {
        std::shared_ptr<RecConn<Fill>> c;
        uint64_t next = 0;   // index into fills of the next one to send
        bool subscribed = false;
    };
    std::unordered_map<uint32_t, Sub> subs;
    uint32_t next_sub = 0;
    size_t published = fills.size();   // fills[0..published) have been released to subscribers
    auto publish = [&] {
        for (auto& [id, s] : subs) {
            if (!s.subscribed || s.c->closed()) continue;
            for (; s.next < published; ++s.next) s.c->send(fills[s.next]);
        }
    };
    auto facc = listen_on(io, fill_port);
    accept_loop(*facc, [&](tcp::socket sock) {
        auto c = std::make_shared<RecConn<Fill>>(std::move(sock), true, &fst);
        c->id = ++next_sub;
        subs[c->id] = Sub{c, 0, false};
        c->start(
            [&](RecConn<Fill>& conn, Fill& req) {
                Sub& s = subs[conn.id];
                s.next = req.from_seq == UINT64_MAX ? published : std::min<uint64_t>(req.from_seq, published);
                s.subscribed = true;
                log("matcher", "subscriber %u from seq %llu (%llu to catch up)", conn.id,
                    (unsigned long long)s.next, (unsigned long long)(published - s.next));
                publish();
            },
            [&](RecConn<Fill>& conn) { subs.erase(conn.id); });
    });

    // ---- journal + acks ----
    std::string jbuf;
    std::vector<Pending> acks;
    bool flush_posted = false;
    auto flush = [&] {
        flush_posted = false;
        if (!jbuf.empty()) {
            write_all(jfd, jbuf.data(), jbuf.size());
            if (fsync_on) ::fdatasync(jfd);
            ++jwrites;
            jbuf.clear();
        }
        published = fills.size();
        for (auto& p : acks)
            if (auto l = p.link.lock()) {
                p.m.t[T_MATCH_OUT] = now_ns();
                l->send(p.m);
            }
        acks.clear();
        publish();
    };

    auto on_order = [&](Link& link, Msg& m) {
        if (m.type != kNewOrder) return;
        const uint64_t now = now_ns();
        m.t[T_MATCH_IN] = now;
        Msg ack = m;
        ack.type = kAck;
        ack.verdict = kAccept;
        ack.reason = kOk;
        if (auto it = done.find(m.ord_key); dedup_on && it != done.end()) {
            ++dups;
            ack.dedup = 1;
            ack.filled = it->second.filled;
            ack.last_px = it->second.last_px;
            ack.journal_seq = it->second.journal_seq;
        } else {
            ++orders;
            jbuf.append(reinterpret_cast<const char*>(&m), sizeof m);
            ExecResult r = apply(m, now);
            ack.filled = r.filled;
            ack.last_px = r.last_px;
            ack.journal_seq = jseq;
        }
        acks.push_back(Pending{link.self, ack});
        if (!group) flush();
        else if (!flush_posted) {
            flush_posted = true;
            asio::post(io, flush);
        }
    };

    std::unique_ptr<tcp::acceptor> keep;
    serve_links(io, port, transport, batch, &st, [&](LinkPtr l) {
        log("matcher", "risk link %s connected", transport.c_str());
        l->start(on_order, [&](Link&) { log("matcher", "risk link closed"); });
    }, keep);

    Metrics metrics(io, "matcher", a.num("metrics", 0));
    metrics.add("orders_total", [&] { return double(orders); });
    metrics.add("dedup_total", [&] { return double(dups); });
    metrics.add("fills_total", [&] { return double(fills.size()); });
    metrics.add("journal_writes_total", [&] { return double(jwrites); });
    metrics.add("resting_orders", [&] { return double(eng.resting()); });
    metrics.add("apply_max_seconds", [&] { return apply_max_ns / 1e9; });
    metrics.add("slow_apply_total", [&] { return double(slow_applies); });
    metrics.add("subscribers", [&] { return double(subs.size()); });
    metrics.add("fill_digest_hi", [&] { return double(digest >> 32); });
    metrics.add("fill_digest_lo", [&] { return double(digest & 0xffffffffu); });

    asio::signal_set sig(io, SIGINT, SIGTERM);
    sig.async_wait([&](error_code, int) { io.stop(); });
    io.run();
    flush();
    std::fprintf(stderr,
                 "{\"svc\":\"matcher\",\"orders\":%llu,\"dedup\":%llu,\"journal_records\":%llu,\"journal_writes\":%llu,"
                 "\"fills\":%zu,\"fill_digest\":\"%016llx\",\"resting\":%zu,\"recovered\":%llu,\"msgs_in\":%llu,"
                 "\"reads\":%llu,\"msgs_out\":%llu,\"writes\":%llu}\n",
                 (unsigned long long)orders, (unsigned long long)dups, (unsigned long long)jseq,
                 (unsigned long long)jwrites, fills.size(), (unsigned long long)digest, eng.resting(),
                 (unsigned long long)replayed_from_journal, (unsigned long long)st.msgs_in,
                 (unsigned long long)st.reads, (unsigned long long)st.msgs_out, (unsigned long long)st.writes);
    std::_Exit(0);   // detached gRPC threads may still be blocked in Read()
}
