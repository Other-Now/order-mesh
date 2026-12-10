# Design notes (interview prep)

## Path of one order

```
loadgen ──tcp──> gw ──tcp|grpc──> risk-i ──tcp|grpc──> matcher ──fills (tcp)──> positions (Go)
   ^                                                      │  └──────fills──────> md-pub ──prints──> loadgen --md
   └──────────────── ack (same path back) ────────────────┘
```

Every service is one thread running one Boost.Asio `io_context`: no locks in the service logic. A
`Msg` is a fixed 160-byte struct sent as raw bytes; it carries 11 CLOCK_MONOTONIC stamps, one per
hop boundary, so per-hop latency is a subtraction (every process shares one kernel clock).

## Why each piece is the way it is

| decision | why | what it costs |
|---|---|---|
| fixed-size raw structs on the wire | no parser; a byte stream is cut every 160 B | x86-64/little-endian only, no versioning |
| coalesced writes (batch mode) | carried over from trading-microservices: one `send()` per drained queue, not per message | none measurable here |
| `ord_key` separate from `cl_ord_id` | every hop swaps `cl_ord_id` for its own routing id; the matcher needs an id that survives a replay through a different risk replica | 8 bytes |
| write-ahead journal, ack after the write | anything a client or subscriber has seen is in the journal, so a restart can rebuild it | one `write()` per io_context turn (group commit) |
| dedup map `ord_key -> original ack` | risk replays its in-flight orders after a matcher restart; some were journaled just before the kill | one map entry per order (memory grows; no compaction) |
| deterministic engine | replaying the journal reproduces the books and every fill's sequence number exactly | the engine must not read the clock or anything else non-replayable when deciding |
| fill feed with `from_seq` | subscribers resume exactly where they were; the matcher keeps all fills in memory | 64 B per fill, unbounded (fine for a day of test load, not production) |
| risk is stateless | killing it costs only a replay from the gateway | static reference prices instead of live market data |
| gRPC = bidi stream of `Frame{bytes}` with N packed Msgs | compares transport, not serialization; same coalescing as TCP | gRPC sync API needs 2 helper threads per link and 2 thread hand-offs per direction |

## Failure handling

- **risk killed**: its TCP/gRPC stream breaks at once; the gateway replays that link's in-flight
  orders, in original order, to the other replicas. Orders that had already reached the matcher come
  back as `dedup=1` acks. No live replica: reject with `no_risk` (fail closed).
- **matcher killed**: risk keeps its in-flight orders and queues new ones; reconnect every 100 ms;
  on reconnect it re-sends everything in flight. The restarted matcher replays its journal (a torn
  last record is truncated: it was never acked), then answers replays from the dedup map.
- **positions killed**: restarts with nothing and resubscribes from seq 0; the matcher re-sends every fill.
- **md-pub**: resubscribes from the last fill it saw.

Not handled: a silent partition (no heartbeats; death is detected by the connection closing), the
matcher's disk dying (`--fsync 1` only covers power loss), a second matcher replica.

## How "exactly once" is checked, not assumed

1. loadgen: every order is a pure function of (connection, seq), so the receiver knows the expected
   verdict and counts lost / duplicated / wrong acks.
2. `matcher --verify journal`: counts ord_keys executed more than once.
3. positions vs matcher: same fill count and the same order-independent fill digest (the hash
   function is implemented twice, C++ and Go); across all accounts net quantity per symbol and cash
   must both sum to zero.

`--dedup 0` (matcher) and `--replay 0` (gateway) are the controls that show each check can fail.

## Perf story: the stall was container growth, not the disk

At 100k orders/s the e2e p99 was 40–100 ms and the tail sat entirely in the `risk_to_match` hop
while the matcher itself measured < 1 ms per order and ran at about a third of a core. The first
guess, journal `write()` blocking on dirty-page writeback, was wrong: moving the journal to tmpfs
did not change the tail. A stall detector around `apply()` showed 17–173 ms pauses exactly when
`fills` (a `std::vector`) crossed 2^18 / 2^19 elements and when the dedup `unordered_map` rehashed:
amortized O(1) growth is an O(n) copy on the only thread, and every order arriving meanwhile waits in
the socket, which is why it showed up as wire time in the hop before. Pre-sizing both (`--reserve`)
fixed it; `--reserve 0` is kept as the control.
