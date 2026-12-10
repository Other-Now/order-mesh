// Boost.Asio layer shared by the C++ services (adapted from trading-microservices).
//
// Every service is single-threaded: one io_context, one thread, callbacks, no locks. gRPC links
// (grpc_link.hpp) run their blocking reads/writes on helper threads and post every message back
// onto the io_context, so service logic still runs on one thread.
//
// RecConn<T> moves fixed-size records over TCP. With batch=true, records queued while a write is in
// flight are coalesced into one send() when it completes (the fix found in trading-microservices).
#pragma once
#include <boost/asio.hpp>
#include <cstdio>
#include <cstring>
#include <array>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "msg.hpp"

namespace om {

namespace asio = boost::asio;
using tcp = asio::ip::tcp;
using error_code = boost::system::error_code;

struct IoStats {
    uint64_t msgs_in = 0, msgs_out = 0, reads = 0, writes = 0;
};

template <class T>
class RecConn : public std::enable_shared_from_this<RecConn<T>> {
public:
    using OnRec = std::function<void(RecConn&, T&)>;
    using OnClose = std::function<void(RecConn&)>;

    RecConn(tcp::socket s, bool batch, IoStats* st) : sock_(std::move(s)), batch_(batch), st_(st) {
        error_code ec;
        sock_.set_option(tcp::no_delay(true), ec);
    }
    void start(OnRec on_rec, OnClose on_close) {
        on_rec_ = std::move(on_rec);
        on_close_ = std::move(on_close);
        do_read();
    }
    void send(const T& m) {
        if (closed_) return;
        ++st_->msgs_out;
        const char* p = reinterpret_cast<const char*>(&m);
        out_.insert(out_.end(), p, p + sizeof(T));
        if (!writing_) do_write();
    }
    void close() {
        if (closed_) return;
        closed_ = true;
        error_code ec;
        sock_.shutdown(tcp::socket::shutdown_both, ec);
        sock_.close(ec);
        if (on_close_) {
            auto cb = std::move(on_close_);
            on_close_ = nullptr;
            cb(*this);
        }
    }
    bool closed() const { return closed_; }
    uint32_t id = 0;

private:
    void do_read() {
        auto self = this->shared_from_this();
        sock_.async_read_some(asio::buffer(rbuf_.data() + rused_, rbuf_.size() - rused_), [this, self](error_code ec, size_t n) {
            if (ec) return close();
            ++st_->reads;
            rused_ += n;
            size_t off = 0;
            while (rused_ - off >= sizeof(T)) {
                T m;
                std::memcpy(&m, rbuf_.data() + off, sizeof(T));
                off += sizeof(T);
                ++st_->msgs_in;
                on_rec_(*this, m);
                if (closed_) return;
            }
            if (off) {
                std::memmove(rbuf_.data(), rbuf_.data() + off, rused_ - off);
                rused_ -= off;
            }
            do_read();
        });
    }
    void do_write() {
        if (out_.empty()) {
            writing_ = false;
            return;
        }
        writing_ = true;
        auto self = this->shared_from_this();
        // batch mode: everything queued so far in one send(); naive mode: one record per send()
        if (batch_) {
            wbuf_.swap(out_);
            out_.clear();
        } else {
            wbuf_.assign(out_.begin(), out_.begin() + long(sizeof(T)));
            out_.erase(out_.begin(), out_.begin() + long(sizeof(T)));
        }
        asio::async_write(sock_, asio::buffer(wbuf_), [this, self](error_code ec, size_t) {
            if (ec) return close();
            ++st_->writes;
            do_write();
        });
    }

    tcp::socket sock_;
    bool batch_;
    IoStats* st_;
    OnRec on_rec_;
    OnClose on_close_;
    bool closed_ = false, writing_ = false;
    std::array<char, 1 << 16> rbuf_{};
    size_t rused_ = 0;
    std::vector<char> out_, wbuf_;
};

// ---- Link: an order-carrying connection, over TCP or gRPC ------------------------------------

struct Link {
    using OnMsg = std::function<void(Link&, Msg&)>;
    using OnClose = std::function<void(Link&)>;
    virtual ~Link() = default;
    virtual void start(OnMsg on_msg, OnClose on_close) = 0;   // call on the io thread
    virtual void send(const Msg& m) = 0;                      // call on the io thread
    virtual void close() = 0;
    virtual bool closed() const = 0;
    uint32_t id = 0;
    std::weak_ptr<Link> self;   // set by whoever owns it, so callbacks can hold the link weakly
};
using LinkPtr = std::shared_ptr<Link>;

class TcpLink : public Link, public std::enable_shared_from_this<TcpLink> {
public:
    TcpLink(tcp::socket s, bool batch, IoStats* st) : c_(std::make_shared<RecConn<Msg>>(std::move(s), batch, st)) {}
    void start(OnMsg on_msg, OnClose on_close) override {
        auto self = shared_from_this();
        c_->start([self, on_msg](RecConn<Msg>&, Msg& m) { on_msg(*self, m); },
                  [self, on_close](RecConn<Msg>&) { if (on_close) on_close(*self); });
    }
    void send(const Msg& m) override { c_->send(m); }
    void close() override { c_->close(); }
    bool closed() const override { return c_->closed(); }

private:
    std::shared_ptr<RecConn<Msg>> c_;
};

// ---- helpers ----------------------------------------------------------------------------------

struct Args {   // "--key value"
    std::map<std::string, std::string> kv;
    Args(int argc, char** argv) {
        for (int i = 1; i + 1 < argc; i += 2) kv[std::string(argv[i]).substr(2)] = argv[i + 1];
    }
    std::string str(const std::string& k, const std::string& d) const {
        auto it = kv.find(k);
        return it == kv.end() ? d : it->second;
    }
    long long num(const std::string& k, long long d) const {
        auto it = kv.find(k);
        return it == kv.end() ? d : std::stoll(it->second);
    }
};

inline std::vector<std::string> split_csv(const std::string& s) {
    std::vector<std::string> out;
    for (size_t p = 0, q; p <= s.size(); p = q + 1) {
        q = s.find(',', p);
        if (q == std::string::npos) q = s.size();
        if (q > p) out.push_back(s.substr(p, q - p));
    }
    return out;
}

inline std::pair<std::string, std::string> split_hostport(const std::string& s) {
    auto c = s.rfind(':');
    return {s.substr(0, c), s.substr(c + 1)};
}

inline void accept_loop(tcp::acceptor& acc, std::function<void(tcp::socket)> fn) {
    acc.async_accept([&acc, fn](error_code ec, tcp::socket s) {
        if (!ec) fn(std::move(s));
        if (acc.is_open()) accept_loop(acc, fn);
    });
}

inline std::unique_ptr<tcp::acceptor> listen_on(asio::io_context& io, uint16_t port) {
    auto acc = std::make_unique<tcp::acceptor>(io);
    tcp::endpoint ep(tcp::v4(), port);
    acc->open(ep.protocol());
    acc->set_option(asio::socket_base::reuse_address(true));
    acc->bind(ep);
    acc->listen(1024);
    return acc;
}

// Connect to host:port, retrying every 100 ms (services start in any order; under Docker or
// Kubernetes the DNS name may not resolve yet).
inline void connect_retry(asio::io_context& io, std::string addr, std::function<void(tcp::socket)> on_ok) {
    auto [host, port] = split_hostport(addr);
    error_code ec;
    tcp::resolver r(io);
    auto eps = r.resolve(host, port, ec);
    auto sock = std::make_shared<tcp::socket>(io);
    auto retry = [&io, addr, on_ok]() {
        auto t = std::make_shared<asio::steady_timer>(io, std::chrono::milliseconds(100));
        t->async_wait([&io, addr, on_ok, t](error_code) { connect_retry(io, addr, on_ok); });
    };
    if (ec) return retry();
    asio::async_connect(*sock, eps, [sock, on_ok, retry](error_code ec2, const tcp::endpoint&) {
        if (ec2) return retry();
        on_ok(std::move(*sock));
    });
}

inline void log(const char* svc, const char* fmt, auto... a) {
    std::fprintf(stderr, "[%s] ", svc);
    std::fprintf(stderr, fmt, a...);
    std::fputc('\n', stderr);
    std::fflush(stderr);
}

// ---- Prometheus text exposition on a tiny HTTP endpoint -----------------------------------------
// GET anything -> "om_<name>{svc="<svc>"} <value>" for every registered gauge/counter.
class Metrics {
public:
    Metrics(asio::io_context& io, const std::string& svc, uint16_t port) : svc_(svc) {
        if (!port) return;
        acc_ = listen_on(io, port);
        accept_loop(*acc_, [this](tcp::socket s) { serve(std::make_shared<tcp::socket>(std::move(s))); });
    }
    void add(const std::string& name, std::function<double()> f) { vals_.emplace_back(name, std::move(f)); }

private:
    void serve(std::shared_ptr<tcp::socket> s) {
        auto buf = std::make_shared<std::array<char, 4096>>();
        s->async_read_some(asio::buffer(*buf), [this, s, buf](error_code ec, size_t) {
            if (ec) return;
            std::string body;
            char line[256];
            for (auto& [n, f] : vals_) {
                std::snprintf(line, sizeof line, "om_%s{svc=\"%s\"} %.17g\n", n.c_str(), svc_.c_str(), f());
                body += line;
            }
            auto resp = std::make_shared<std::string>("HTTP/1.1 200 OK\r\nContent-Type: text/plain; version=0.0.4\r\n"
                                                      "Connection: close\r\nContent-Length: " +
                                                      std::to_string(body.size()) + "\r\n\r\n" + body);
            asio::async_write(*s, asio::buffer(*resp), [s, resp](error_code, size_t) {
                error_code e;
                s->shutdown(tcp::socket::shutdown_both, e);
            });
        });
    }
    std::string svc_;
    std::unique_ptr<tcp::acceptor> acc_;
    std::vector<std::pair<std::string, std::function<double()>>> vals_;
};

}  // namespace om
