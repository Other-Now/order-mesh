// gRPC order links: one bidirectional stream per link.
//
// gRPC's synchronous API blocks, and the services are single-threaded Asio loops, so each link has
//   - a reader thread: stream->Read() -> asio::post(io, deliver every record in the Frame)
//   - a writer thread: waits on a condition variable, takes everything send() queued, writes ONE
//     Frame (same coalescing as the TCP batch mode)
// The two thread hand-offs per direction are part of what "gRPC per hop" costs in this design.
// (The async completion-queue API would avoid them; not tried.)
#include <grpcpp/grpcpp.h>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

#include "link.hpp"
#include "mesh.grpc.pb.h"

namespace om {
namespace {

std::atomic<uint64_t> g_frames_out{0};

class GrpcLink : public Link, public std::enable_shared_from_this<GrpcLink> {
public:
    explicit GrpcLink(asio::io_context& io) : io_(io) {}

    void start(OnMsg on_msg, OnClose on_close) override {
        on_msg_ = std::move(on_msg);
        on_close_ = std::move(on_close);
    }
    void send(const Msg& m) override {
        if (io_closed_) return;
        {
            std::lock_guard<std::mutex> l(mu_);
            out_.append(reinterpret_cast<const char*>(&m), sizeof m);
        }
        cv_.notify_one();
    }
    void close() override {   // io thread
        cancel();
        fire_close();
    }
    bool closed() const override { return io_closed_; }

    // writer thread
    template <class Stream>
    void write_loop(Stream* s) {
        std::string buf;
        for (;;) {
            {
                std::unique_lock<std::mutex> l(mu_);
                cv_.wait(l, [&] { return done_ || !out_.empty(); });
                if (done_) return;
                buf.swap(out_);
            }
            Frame f;
            f.set_data(std::move(buf));
            buf.clear();
            ++g_frames_out;
            if (!s->Write(f)) return;
        }
    }
    // reader thread: hand a Frame's records to the io thread
    void deliver(std::string&& data) {
        auto self = shared_from_this();
        asio::post(io_, [self, d = std::move(data)] {
            for (size_t off = 0; off + sizeof(Msg) <= d.size(); off += sizeof(Msg)) {
                if (self->io_closed_) return;
                Msg m;
                std::memcpy(&m, d.data() + off, sizeof m);
                self->on_msg_(*self, m);
            }
        });
    }
    // reader thread, after the stream ended
    void finish() {
        {
            std::lock_guard<std::mutex> l(mu_);
            done_ = true;
        }
        cv_.notify_all();
        auto self = shared_from_this();
        asio::post(io_, [self] { self->fire_close(); });
    }

    std::mutex ctx_mu;
    grpc::ServerContext* sctx = nullptr;   // server side (valid while the handler runs)
    grpc::ClientContext cctx;              // client side
    bool is_client = false;
    std::unique_ptr<MeshHop::Stub> stub;
    std::unique_ptr<grpc::ClientReaderWriter<Frame, Frame>> cstream;

private:
    void cancel() {
        std::lock_guard<std::mutex> l(ctx_mu);
        if (is_client) cctx.TryCancel();
        else if (sctx) sctx->TryCancel();
    }
    void fire_close() {
        if (io_closed_) return;
        io_closed_ = true;
        if (on_close_) {
            auto cb = std::move(on_close_);
            on_close_ = nullptr;
            cb(*this);
        }
    }

    asio::io_context& io_;
    OnMsg on_msg_;
    OnClose on_close_;
    bool io_closed_ = false;   // io thread only
    std::mutex mu_;
    std::condition_variable cv_;
    std::string out_;
    bool done_ = false;
};

class HopService final : public MeshHop::Service {
public:
    HopService(asio::io_context& io, std::function<void(LinkPtr)> on_accept) : io_(io), on_accept_(std::move(on_accept)) {}
    grpc::Status Stream(grpc::ServerContext* ctx, grpc::ServerReaderWriter<Frame, Frame>* s) override {
        auto link = std::make_shared<GrpcLink>(io_);
        link->sctx = ctx;
        asio::post(io_, [this, link] { on_accept_(link); });   // runs before any delivered record
        std::thread w([&] { link->write_loop(s); });
        Frame f;
        while (s->Read(&f)) link->deliver(std::move(*f.mutable_data()));
        link->finish();
        w.join();
        std::lock_guard<std::mutex> l(link->ctx_mu);
        link->sctx = nullptr;
        return grpc::Status::OK;
    }

private:
    asio::io_context& io_;
    std::function<void(LinkPtr)> on_accept_;
};

}  // namespace

uint64_t GrpcStats::frames_out() { return g_frames_out.load(); }

void grpc_serve(asio::io_context& io, uint16_t port, std::function<void(LinkPtr)> on_accept) {
    static std::unique_ptr<HopService> service;   // one gRPC listener per process
    static std::unique_ptr<grpc::Server> server;
    service = std::make_unique<HopService>(io, std::move(on_accept));
    grpc::ServerBuilder b;
    b.AddListeningPort("0.0.0.0:" + std::to_string(port), grpc::InsecureServerCredentials());
    b.RegisterService(service.get());
    server = b.BuildAndStart();
    if (!server) throw std::runtime_error("grpc: cannot listen on port " + std::to_string(port));
}

void grpc_connect(asio::io_context& io, const std::string& addr, std::function<void(LinkPtr)> on_ok) {
    std::thread([&io, addr, on_ok] {
        grpc::ChannelArguments args;
        args.SetInt(GRPC_ARG_INITIAL_RECONNECT_BACKOFF_MS, 100);
        args.SetInt(GRPC_ARG_MAX_RECONNECT_BACKOFF_MS, 200);
        auto ch = grpc::CreateCustomChannel(addr, grpc::InsecureChannelCredentials(), args);
        while (!ch->WaitForConnected(std::chrono::system_clock::now() + std::chrono::milliseconds(100))) {
        }
        auto link = std::make_shared<GrpcLink>(io);
        link->is_client = true;
        link->stub = MeshHop::NewStub(ch);
        link->cstream = link->stub->Stream(&link->cctx);
        asio::post(io, [link, on_ok] { on_ok(link); });
        std::thread w([link] { link->write_loop(link->cstream.get()); });
        Frame f;
        while (link->cstream->Read(&f)) link->deliver(std::move(*f.mutable_data()));
        link->finish();
        w.join();
    }).detach();
}

}  // namespace om
