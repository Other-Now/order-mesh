# order-mesh

A small C++ trading stack split into services, measured under open-loop load:

```
loadgen ──tcp──> gw ──tcp|grpc──> risk ×N ──tcp|grpc──> matcher ──fill feed──> positions (Go, P&L)
                                                           │      └───────────> md-pub ──> subscribers
                                                           └─ write-ahead journal + dedup
```

| service | language | what it does |
|---|---|---|
| `gw` | C++ / Boost.Asio | order entry; round-robin to risk replicas; replays a dead replica's in-flight orders |
| `risk` | C++ / Boost.Asio | stateless pre-trade checks (qty, price band, notional); re-sends in-flight orders after a matcher restart |
| `matcher` | C++ / Boost.Asio | price-time order book per symbol, write-ahead journal, dedup on a stable order key, fill feed with resume-from-sequence |
| `mdpub` | C++ / Boost.Asio | trade prints to subscribers, optional per-symbol conflation |
| `positions` | Go | positions and mark-to-market P&L from the fill feed; `/summary` reconciliation; Prometheus `/metrics` |
| `loadgen` | C++ | open-loop, coordinated-omission-corrected load; counts lost / duplicated / wrong acks; per-hop histograms |

Every C++ service is one thread on one `io_context`. Orders are fixed 160-byte records carrying 11
CLOCK_MONOTONIC stamps, so per-hop latency is a subtraction. The gw→risk and risk→matcher links run
over raw TCP or gRPC (a bidirectional stream of frames packing N records), selected with `--transport`.
Every service exposes Prometheus metrics; there are Docker Compose (with Prometheus) and Kubernetes
manifests, both exercised from GitHub Actions.

Builds on code from [trading-microservices](https://github.com/Other-Now/trading-microservices)
(the Asio record connection, write coalescing, the open-loop loadgen and gateway failover). New here:
the matcher with its journal/dedup/replay, the fill feed, the Go positions service, gRPC transport,
md-pub, kind/compose deployment and the reconciliation checks. Design notes: [docs/NOTES.md](docs/NOTES.md).

## Results

Local numbers: one laptop, WSL2, 4 vCPUs (i5-9300H), every process on the same 4 cores
([env](results/local/env.txt), [full tables](results/local/summary.md)). Latency is measured from each
order's *scheduled* send time. Low-rate p99 on this box is noisy (WSL vCPU scheduling: the load
generator's own send lag spikes in the same runs), so cells are medians over reps.

**Throughput vs latency** (1 risk replica, fresh stack per point, 3 reps × 8 s; 0 lost / dup / wrong in every run):

| offered/s | TCP p50 | TCP p99 (range) | gRPC p50 | gRPC p99 (range) |
|---:|---:|---:|---:|---:|
| 10,000 | 451 µs | 2.3 ms (1.6–11.9) | 1.38 ms | 3.7 ms (3.6–4.1) |
| 25,000 | 606 µs | 9.3 ms (7.8–10.9) | 1.62 ms | 9.8 ms (5.8–52) |
| 50,000 | 680 µs | 2.4 ms (2.3–15.7) | 1.69 ms | 28 ms (5.4–41) |
| 100,000 | 754 µs | 3.3 ms (2.8–7.9) | 1.98 ms | 10.1 ms (5.4–89) |
| 150,000 | 909 µs | 49 ms (22–55) | — | — |
| 200,000 | 958 µs | 19 ms (10–28) | — | — |

- Highest rate with median p99 ≤ 10 ms: **TCP 100,000 orders/s**. TCP carried 300,000/s with 0 lost in a
  separate 2-rep run (p99 6–21 ms). gRPC p99 is too noisy here to give one number; its p50 is the stable signal.
- md-pub print latency (matcher → subscriber) p99: 0.5–1.8 ms at 10k–100k/s over TCP.

**Per hop at 12,000/s** (3 reps × 10 s, 360,000 orders each, 0 lost):

| hop | TCP p50 / p99 | gRPC p50 / p99 |
|---|---:|---:|
| gw → risk | 57 µs / 373 µs | 315 µs / 2.6 ms |
| risk → matcher | 54 µs / 352 µs | 256 µs / 1.7 ms |
| matcher (journal + match) | 14 µs / 156 µs | 14 µs / 352 µs |
| matcher → risk | 66 µs / 373 µs | 320 µs / 1.8 ms |
| risk → gw | 68 µs / 410 µs | 248 µs / 2.0 ms |
| **end to end** | **541 µs / 2.6 ms** | **1.5 ms / 16 ms** |

gRPC costs about **+200–260 µs p50 per hop**. In this design that is HTTP/2 framing plus two thread hand-offs
per direction (the sync gRPC API blocks, so each link has a reader and a writer thread that post into the
Asio loop). The async completion-queue API would remove the hand-offs; it was not tried.

**Scaling risk replicas 1 → 2 → 4** (2 reps × 8 s): it did not help. TCP p50 at 300k/s: 1.3–1.5 ms
→ 1.9–2.8 ms → 2.4–2.9 ms. gRPC p50 at 100k/s: 1.8–2.0 ms → 2.5–2.6 ms → 4.1–5.6 ms. Risk was never the
bottleneck (≈0 µs per order inside it), and every extra process competes for the same 4 vCPUs.
Replicas here buy failover, not throughput.

**Perf: the 100k/s tail was the matcher's containers growing.** p99 was 40–104 ms. The whole tail sat
in the `risk → matcher` hop, while the matcher measured < 1 ms per order at about a third of a core.
Moving the journal to tmpfs changed nothing. A stall detector around `apply()` showed 17–173 ms pauses at
exactly the sizes where the fills `std::vector` doubles (2^18, 2^19) and the dedup `unordered_map` rehashes.
Amortized O(1) growth is an O(n) copy on the only thread, and arriving orders wait in the socket
meanwhile. Pre-sizing both (`--reserve`) fixed it (3 reps × 10 s at 100k/s):

| | e2e p99 | risk → matcher p99 | slowest `apply()` |
|---|---:|---:|---:|
| `--reserve 0` | 41 / 104 / 40 ms | 40 / 104 / 37 ms | 100 / 173 / 92 ms |
| pre-sized | 9.4 / 3.6 / 6.4 ms | 1.9 / 0.7 / 1.1 ms | 3.1 / 1.3 / 2.1 ms |

**Group commit only matters with fsync.** Without fsync, one `write()` per order and one per batch measured
the same: page-cache writes are cheap. With `--fsync 1`:
- One `fdatasync` per order saturated at **0.8–1.75k orders/s**.
- One per io_context turn sustained **50,000/s, 0 lost**, at p50 about 7 ms, with ~138 orders per fsync.

**kill -9 under load** (local, 20,000/s; each victim restarted immediately):

| run | kills | orders | lost | dup | wrong | executed twice | positions = matcher | recovery (each kill) |
|---|---:|---:|---:|---:|---:|---:|---|---|
| matcher (TCP) | 6 | 600,000 | 0 | 0 | 0 | 0 | 647,882 fills, digest match | 222 → 952 ms |
| risk replicas (TCP) | 6 | 600,000 | 0 | 0 | 0 | 0 | yes | 114–137 ms |
| positions | 3 | 600,000 | 0 | 0 | 0 | 0 | yes | 173–240 ms |
| mixed (TCP) | 8 | 800,000 | 0 | 0 | 0 | 0 | yes | 118–941 ms |
| mixed (gRPC) | 8 | 800,000 | 0 | 0 | 0 | 0 | yes | 119–1,396 ms |
| control: matcher `--dedup 0` | 6 | 600,000 | 0 | 0 | 0 | **11** | yes (both sides double-count) | — |
| control: gateway `--replay 0` | 6 | 600,000 | **109** | 0 | 0 | 0 | yes | — |

- Recovery for the matcher means kill → the restarted process acks its first order. It grows with the
  journal (222 ms at about 85k journaled orders, 952 ms at about 515k), because restart replays the whole
  journal and there are no snapshots.
- For risk it is kill → the gateway has every risk link back. No order waits for it, because the other
  replica takes the replay.
- The `--dedup 0` control shows why the journal check exists. Positions mirror whatever fills the matcher
  produced, so the fill digest still matched; only `matcher --verify` caught the 11 double executions.

**CI-only numbers** (GitHub Actions `ubuntu-24.04` runner, not this laptop). The runner is much quieter:
- TCP at 12k/s: p50 148 µs, p99 197 µs; gRPC: p50 344 µs, p99 541 µs.
- Docker Compose, kill -9 at 5k/s: 0 lost/dup, positions reconciled, Prometheus scraping all 6 targets.
  Matcher back in 443–616 ms.
- kind, kill -9 at 5k/s: 0 lost/dup, positions reconciled. Matcher back in 2.6–3.6 s (kubelet container
  restart), risk in 1.3 s.

## Not built / limits

- One matcher, no standby: a dead matcher stalls trading until restart (no orders lost, but none filled).
- Failure detection is a closed connection; a silent partition would need heartbeats.
- The dedup map and the fill history grow without bound (no snapshot or compaction).
- Risk uses static reference prices, not live market data.
- gRPC: sync API with helper threads only; no async completion queue, no TLS.
- Compose and kind numbers exist only from CI (no Docker on the dev machine).

## Run it

```bash
bash scripts/build.sh                  # C++ (needs Boost headers, libgrpc++-dev, protobuf-compiler-grpc)
(cd positions && go build -o ~/om-build/positions .)
BUILD_DIR=~/om-build bash scripts/build.sh && ~/om-build/unit_tests
TRANSPORT=tcp bash scripts/sweep.sh out.jsonl "12000 50000" 8 1   # stack up, load, stack down
bash scripts/kill_test.sh mixed 20000 40 8 kill.jsonl
python3 scripts/summarize.py results/local 10
docker compose up -d --build           # + Prometheus on :9090
kubectl apply -f deploy/k8s/order-mesh.yaml
```
