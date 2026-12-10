// Wire formats. Every record is a fixed-size struct sent as raw bytes (all services are x86-64,
// little-endian), so a byte stream is cut into records every sizeof(T) bytes: no parser.
//
//   Msg  (160 B)  order / ack, client <-> gateway <-> risk <-> matcher
//   Fill  (64 B)  one side of a trade, matcher -> positions (Go) and matcher -> md-pub
//
// The t_* fields are stamped with CLOCK_MONOTONIC by each service as the order passes. All
// processes on one host (or containers on one kind node) share one kernel clock, so per-hop
// latency is a plain subtraction.
#pragma once
#include <chrono>
#include <cstdint>
#include <type_traits>

namespace om {

inline uint64_t now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
}

enum MsgType : uint8_t { kNewOrder = 1, kAck = 2, kSubscribe = 3 };
enum Side : uint8_t { kBuy = 0, kSell = 1 };
enum Tif : uint8_t { kDay = 0, kIoc = 1 };
enum Verdict : uint8_t { kAccept = 0, kReject = 1 };
enum Reason : uint16_t {
    kOk = 0,
    kBadQty = 1,      // risk: qty 0 or above max
    kPriceBand = 2,   // risk: limit price too far from the reference price
    kNotional = 3,    // risk: price*qty above max notional
    kNoRisk = 4,      // gateway: no live risk instance
    kReasonCount = 5
};
inline const char* reason_name(uint16_t r) {
    static const char* n[] = {"ok", "bad_qty", "price_band", "notional", "no_risk"};
    return r < kReasonCount ? n[r] : "?";
}

enum Hop : int {   // timestamp slots, in path order
    T_CLIENT_SEND, T_GW_IN, T_GW_OUT, T_RISK_IN, T_RISK_OUT, T_MATCH_IN, T_MATCH_OUT,
    T_RISK_IN_RESP, T_RISK_OUT_RESP, T_GW_IN_RESP, T_GW_OUT_RESP, kStamps
};

struct Msg {
    uint8_t type = 0;
    uint8_t verdict = 0;
    uint16_t reason = 0;
    uint32_t symbol = 0;
    uint64_t cl_ord_id = 0;   // routing id: each hop swaps in its own while the order is downstream
    uint64_t ord_key = 0;     // stable client order key: never changes; the matcher dedups on it
    uint32_t account = 0;
    uint32_t qty = 0;
    int64_t price = 0;        // ticks of 0.01
    uint8_t side = 0;
    uint8_t tif = 0;
    uint8_t dedup = 0;        // ack: 1 = matcher had already executed this ord_key (replayed copy)
    uint8_t pad0 = 0;
    uint32_t filled = 0;      // ack: quantity executed immediately
    int64_t last_px = 0;      // ack: price of the last fill
    uint32_t risk_id = 0;     // which risk replica handled it
    uint32_t pad1 = 0;
    uint64_t journal_seq = 0; // ack: matcher journal record number of this order
    uint64_t t[kStamps] = {}; // per-hop timestamps (ns, steady clock)
};
static_assert(sizeof(Msg) == 160, "wire size is part of the protocol");
static_assert(std::is_trivially_copyable_v<Msg>);

struct Fill {
    uint64_t seq = 0;         // fill sequence number, dense from 1; deterministic on journal replay
    uint64_t trade_id = 0;
    uint64_t ord_key = 0;
    uint32_t symbol = 0;
    uint32_t account = 0;
    int64_t price = 0;
    uint32_t qty = 0;
    uint8_t side = 0;
    uint8_t aggressor = 0;
    uint16_t pad = 0;
    uint64_t t_match = 0;     // when the matcher produced it (md latency)
    uint64_t from_seq = 0;    // kSubscribe frames only: send fills with seq > from_seq
};
static_assert(sizeof(Fill) == 64);
static_assert(std::is_trivially_copyable_v<Fill>);

// Symbol universe: reference price 1000.00 + 10.00*s (risk's price band, loadgen's prices).
inline int64_t base_price(uint32_t sym) { return 100000 + 1000 * static_cast<int64_t>(sym); }

}  // namespace om
