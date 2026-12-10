// Transport-independent connect/listen for order links: "tcp" (raw 160-byte records) or "grpc"
// (bidirectional stream of Frames). Callbacks always run on the service's io thread.
#pragma once
#include "net.hpp"

namespace om {

// gRPC implementations (grpc_link.cpp)
void grpc_serve(asio::io_context& io, uint16_t port, std::function<void(LinkPtr)> on_accept);
void grpc_connect(asio::io_context& io, const std::string& addr, std::function<void(LinkPtr)> on_ok);
struct GrpcStats {
    static uint64_t frames_out();   // total Frames written by this process
};

inline void serve_links(asio::io_context& io, uint16_t port, const std::string& transport, bool batch, IoStats* st,
                        std::function<void(LinkPtr)> on_accept_raw, std::unique_ptr<tcp::acceptor>& keep) {
    auto on_accept = [f = std::move(on_accept_raw)](LinkPtr l) {
        l->self = l;
        f(l);
    };
    if (transport == "grpc") return grpc_serve(io, port, on_accept);
    keep = listen_on(io, port);
    accept_loop(*keep, [=](tcp::socket s) { on_accept(std::make_shared<TcpLink>(std::move(s), batch, st)); });
}

inline void connect_link(asio::io_context& io, const std::string& addr, const std::string& transport, bool batch,
                         IoStats* st, std::function<void(LinkPtr)> on_ok_raw) {
    auto on_ok = [f = std::move(on_ok_raw)](LinkPtr l) {
        l->self = l;
        f(l);
    };
    if (transport == "grpc") return grpc_connect(io, addr, on_ok);
    connect_retry(io, addr, [=](tcp::socket s) { on_ok(std::make_shared<TcpLink>(std::move(s), batch, st)); });
}

}  // namespace om
