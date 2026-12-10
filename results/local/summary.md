# Results: results/local

```
Linux MANPRIT01 6.18.33.2-microsoft-standard-WSL2 #1 SMP PREEMPT_DYNAMIC Thu Jun 18 21:54:43 UTC 2026 x86_64 x86_64 x86_64 GNU/Linux
4
Model name:                              Intel(R) Core(TM) i5-9300H CPU @ 2.40GHz
g++ (Ubuntu 13.3.0-6ubuntu2~24.04.1) 13.3.0
               total        used        free      shared  buff/cache   available
Mem:            2908         451        1428           3        1104        2457
Thu Dec 10 11:20:07 UTC 2026
```

Sustained = 0 lost/dup/wrong, achieved ≥ 99% of offered, e2e p99 ≤ 10 ms. Latency is measured from each order's *scheduled* send time (open loop, coordinated-omission corrected). Cells are the median over reps.

## Throughput vs latency


### tcp-risk1-group

| offered/s | sustained reps | achieved/s | p50 | p99 (range over reps) | p99.9 | lost/dup/wrong | md print p99 | CPU % (user+sys) |
|---:|---:|---:|---:|---:|---:|---:|---:|---|
| 10,000 | 2/3 | 10,000 | 451 µs | 2.3 ms (1.6 ms–11.9 ms) | 4.8 ms | 0/0/0 | 590 µs | gw 48 matcher 42 mdpub 14 positions 17 risk1 42 |
| 25,000 | 2/3 | 25,000 | 606 µs | 9.3 ms (7.8 ms–10.9 ms) | 35.1 ms | 0/0/0 | 1.6 ms | gw 59 matcher 42 mdpub 18 positions 22 risk1 39 |
| 50,000 | 2/3 | 50,000 | 680 µs | 2.4 ms (2.3 ms–15.7 ms) | 8.1 ms | 0/0/0 | 1.0 ms | gw 63 matcher 44 mdpub 19 positions 23 risk1 38 |
| 100,000 | 3/3 | 100,000 | 754 µs | 3.3 ms (2.8 ms–7.9 ms) | 7.9 ms | 0/0/0 | 1.5 ms | gw 66 matcher 45 mdpub 19 positions 23 risk1 39 |
| 150,000 | 0/3 | 150,000 | 909 µs | 48.8 ms (21.8 ms–55.1 ms) | 72.4 ms | 0/0/0 | 4.8 ms | gw 65 matcher 46 mdpub 18 positions 23 risk1 38 |
| 200,000 | 0/3 | 200,000 | 958 µs | 19.1 ms (10.1 ms–28.0 ms) | 38.8 ms | 0/0/0 | 2.6 ms | gw 71 matcher 46 mdpub 17 positions 23 risk1 39 |

### grpc-risk1-group

| offered/s | sustained reps | achieved/s | p50 | p99 (range over reps) | p99.9 | lost/dup/wrong | md print p99 | CPU % (user+sys) |
|---:|---:|---:|---:|---:|---:|---:|---:|---|
| 10,000 | 3/3 | 10,000 | 1.4 ms | 3.7 ms (3.6 ms–4.1 ms) | 7.5 ms | 0/0/0 | 647 µs | gw 67 matcher 61 mdpub 8 positions 11 risk1 93 |
| 25,000 | 2/3 | 25,000 | 1.6 ms | 9.8 ms (5.8 ms–52.4 ms) | 16.4 ms | 0/0/0 | 2.5 ms | gw 74 matcher 59 mdpub 10 positions 13 risk1 86 |
| 50,000 | 1/3 | 50,000 | 1.7 ms | 28.0 ms (5.4 ms–41.4 ms) | 58.7 ms | 0/0/0 | 3.4 ms | gw 73 matcher 58 mdpub 9 positions 13 risk1 83 |
| 75,000 | 1/3 | 75,000 | 1.8 ms | 10.7 ms (6.3 ms–27.3 ms) | 18.9 ms | 0/0/0 | 2.4 ms | gw 116 matcher 93 mdpub 14 positions 19 risk1 130 |
| 100,000 | 1/3 | 100,000 | 2.0 ms | 10.1 ms (5.4 ms–89.1 ms) | 15.6 ms | 0/0/0 | 2.5 ms | gw 77 matcher 60 mdpub 9 positions 13 risk1 83 |

**Highest offered rate whose median p99 ≤ 10 ms (sustained in most reps):** tcp-risk1-group: 100,000/s, grpc-risk1-group: 25,000/s

## Risk replicas 1 → 2 → 4


### tcp-risk1-group

| offered/s | sustained reps | achieved/s | p50 | p99 (range over reps) | p99.9 | lost/dup/wrong | md print p99 | CPU % (user+sys) |
|---:|---:|---:|---:|---:|---:|---:|---:|---|
| 100,000 | 2/2 | 100,000 | 954 µs | 5.9 ms (3.5 ms–8.3 ms) | 25.1 ms | 0/0/0 | 2.4 ms | gw 63 matcher 45 mdpub 18 positions 22 risk1 38 |
| 200,000 | 2/2 | 200,000 | 1.0 ms | 5.2 ms (4.9 ms–5.6 ms) | 9.5 ms | 0/0/0 | 1.9 ms | gw 77 matcher 55 mdpub 19 positions 25 risk1 44 |
| 300,000 | 1/2 | 300,000 | 1.4 ms | 13.9 ms (6.3 ms–21.5 ms) | 18.4 ms | 0/0/0 | 3.2 ms | gw 64 matcher 50 mdpub 12 positions 20 risk1 38 |

### grpc-risk1-group

| offered/s | sustained reps | achieved/s | p50 | p99 (range over reps) | p99.9 | lost/dup/wrong | md print p99 | CPU % (user+sys) |
|---:|---:|---:|---:|---:|---:|---:|---:|---|
| 50,000 | 2/2 | 50,000 | 1.6 ms | 5.9 ms (5.2 ms–6.6 ms) | 21.4 ms | 0/0/0 | 1.0 ms | gw 74 matcher 59 mdpub 10 positions 13 risk1 82 |
| 100,000 | 2/2 | 100,000 | 1.9 ms | 6.6 ms (5.3 ms–7.9 ms) | 10.9 ms | 0/0/0 | 1.7 ms | gw 101 matcher 80 mdpub 12 positions 17 risk1 110 |
| 150,000 | 1/2 | 150,000 | 2.1 ms | 9.9 ms (9.6 ms–10.2 ms) | 23.5 ms | 0/0/0 | 2.5 ms | gw 74 matcher 60 mdpub 8 positions 13 risk1 84 |

### tcp-risk2-group

| offered/s | sustained reps | achieved/s | p50 | p99 (range over reps) | p99.9 | lost/dup/wrong | md print p99 | CPU % (user+sys) |
|---:|---:|---:|---:|---:|---:|---:|---:|---|
| 100,000 | 1/2 | 100,000 | 1.0 ms | 30.7 ms (3.2 ms–58.2 ms) | 48.0 ms | 0/0/0 | 3.7 ms | gw 64 matcher 49 mdpub 18 positions 22 risk1 29 risk2 30 |
| 200,000 | 1/2 | 200,000 | 1.3 ms | 30.3 ms (6.0 ms–54.5 ms) | 44.2 ms | 0/0/0 | 3.5 ms | gw 64 matcher 50 mdpub 16 positions 21 risk1 28 risk2 28 |
| 300,000 | 0/2 | 300,000 | 2.4 ms | 51.6 ms (34.1 ms–69.2 ms) | 63.2 ms | 0/0/0 | 7.2 ms | gw 64 matcher 50 mdpub 12 positions 18 risk1 28 risk2 28 |

### grpc-risk2-group

| offered/s | sustained reps | achieved/s | p50 | p99 (range over reps) | p99.9 | lost/dup/wrong | md print p99 | CPU % (user+sys) |
|---:|---:|---:|---:|---:|---:|---:|---:|---|
| 50,000 | 1/2 | 50,000 | 2.4 ms | 20.7 ms (6.8 ms–34.6 ms) | 32.8 ms | 0/0/0 | 3.5 ms | gw 106 matcher 86 mdpub 11 positions 15 risk1 73 risk2 73 |
| 100,000 | 2/2 | 100,000 | 2.5 ms | 7.5 ms (7.5 ms–7.5 ms) | 14.5 ms | 0/0/0 | 2.3 ms | gw 82 matcher 65 mdpub 8 positions 10 risk1 55 risk2 55 |
| 150,000 | 1/2 | 150,000 | 2.9 ms | 20.1 ms (8.9 ms–31.2 ms) | 28.7 ms | 0/0/0 | 15.3 ms | gw 80 matcher 64 mdpub 6 positions 10 risk1 54 risk2 54 |

### tcp-risk4-group

| offered/s | sustained reps | achieved/s | p50 | p99 (range over reps) | p99.9 | lost/dup/wrong | md print p99 | CPU % (user+sys) |
|---:|---:|---:|---:|---:|---:|---:|---:|---|
| 100,000 | 2/2 | 100,000 | 1.5 ms | 5.6 ms (4.9 ms–6.4 ms) | 8.8 ms | 0/0/0 | 3.3 ms | gw 88 matcher 62 mdpub 16 positions 23 risk1 30 risk2 29 risk3 30 risk4 28 |
| 200,000 | 2/2 | 200,000 | 1.9 ms | 7.9 ms (7.3 ms–8.4 ms) | 12.0 ms | 0/0/0 | 4.3 ms | gw 65 matcher 49 mdpub 12 positions 16 risk1 22 risk2 22 risk3 21 risk4 20 |
| 300,000 | 0/2 | 300,000 | 2.6 ms | 14.5 ms (11.8 ms–17.3 ms) | 19.4 ms | 0/0/0 | 10.3 ms | gw 63 matcher 50 mdpub 10 positions 16 risk1 20 risk2 20 risk3 20 risk4 20 |

### grpc-risk4-group

| offered/s | sustained reps | achieved/s | p50 | p99 (range over reps) | p99.9 | lost/dup/wrong | md print p99 | CPU % (user+sys) |
|---:|---:|---:|---:|---:|---:|---:|---:|---|
| 50,000 | 1/2 | 50,000 | 3.3 ms | 9.4 ms (8.8 ms–10.1 ms) | 18.2 ms | 0/0/0 | 2.0 ms | gw 109 matcher 87 mdpub 8 positions 12 risk1 48 risk2 48 risk3 48 risk4 47 |
| 100,000 | 0/2 | 100,000 | 4.8 ms | 18.9 ms (11.4 ms–26.5 ms) | 38.5 ms | 0/0/0 | 5.6 ms | gw 82 matcher 62 mdpub 4 positions 7 risk1 34 risk2 34 risk3 34 risk4 34 |
| 150,000 | 0/2 | 150,000 | 5.4 ms | 20.4 ms (18.4 ms–22.5 ms) | 32.4 ms | 0/0/0 | 13.0 ms | gw 80 matcher 62 mdpub 4 positions 6 risk1 34 risk2 33 risk3 33 risk4 33 |

**Highest rate with median p99 ≤ 10 ms:** tcp-risk1-group: 200,000/s, grpc-risk1-group: 100,000/s, grpc-risk2-group: 100,000/s, tcp-risk4-group: 200,000/s

## Per-hop latency, TCP vs gRPC

A hop is the difference between two CLOCK_MONOTONIC stamps carried in the order (one kernel clock). `x_to_y` = wire + queueing + the receiver's read path; a bare service name = time inside that service.

| hop | hops-tcp-risk1-group p50 / p99 | hops-grpc-risk1-group p50 / p99 |
|---|---:|---:|
| lg_to_gw | 66 µs / 496 µs | 66 µs / 975 µs |
| gw | 0 µs / 0 µs | 0 µs / 0 µs |
| gw_to_risk | 57 µs / 373 µs | 315 µs / 2.6 ms |
| risk | 0 µs / 1 µs | 0 µs / 1 µs |
| risk_to_match | 54 µs / 352 µs | 256 µs / 1.7 ms |
| match | 14 µs / 156 µs | 14 µs / 352 µs |
| match_to_risk | 66 µs / 373 µs | 320 µs / 1.8 ms |
| risk_resp | 0 µs / 0 µs | 0 µs / 0 µs |
| risk_to_gw | 68 µs / 410 µs | 248 µs / 2.0 ms |
| gw_resp | 0 µs / 0 µs | 0 µs / 0 µs |
| gw_to_lg | 47 µs / 344 µs | 50 µs / 557 µs |
| e2e | 541 µs / 2.6 ms | 1.5 ms / 16.1 ms |

hops-tcp-risk1-group: 3 reps, sent 360,000, lost 0, dup 0, wrong 0

hops-grpc-risk1-group: 3 reps, sent 360,000, lost 0, dup 0, wrong 0

## Perf: matcher container growth stalls (--reserve 0 vs pre-sized)

| run | e2e p50 | e2e p99 | e2e p99.9 | risk_to_match p99 | slowest apply() | apply() > 1 ms |
|---|---:|---:|---:|---:|---:|---:|
| reserve0-rep1@100000 | 836 µs | 41.4 ms | 95.4 ms | 39.8 ms | 99.9 ms | 14 |
| reserve4000000-rep1@100000 | 795 µs | 9.4 ms | 40.4 ms | 1.9 ms | 3.1 ms | 6 |
| reserve0-rep2@100000 | 827 µs | 103.8 ms | 169.9 ms | 103.8 ms | 173.1 ms | 14 |
| reserve4000000-rep2@100000 | 786 µs | 3.6 ms | 7.3 ms | 704 µs | 1.3 ms | 1 |
| reserve0-rep3@100000 | 901 µs | 39.8 ms | 88.1 ms | 36.7 ms | 92.2 ms | 13 |
| reserve4000000-rep3@100000 | 819 µs | 6.4 ms | 20.7 ms | 1.1 ms | 2.1 ms | 3 |

## Journal: one write() per order vs group commit


### tcp-risk1-naive

| offered/s | sustained reps | achieved/s | p50 | p99 (range over reps) | p99.9 | lost/dup/wrong | md print p99 | CPU % (user+sys) |
|---:|---:|---:|---:|---:|---:|---:|---:|---|
| 25,000 | 2/2 | 25,000 | 569 µs | 1.6 ms (1.5 ms–1.7 ms) | 4.6 ms | 0/0/0 | 537 µs | gw 65 matcher 48 mdpub 22 positions 25 risk1 44 |
| 50,000 | 2/2 | 50,000 | 614 µs | 2.3 ms (2.2 ms–2.4 ms) | 7.5 ms | 0/0/0 | 606 µs | gw 63 matcher 46 mdpub 20 positions 24 risk1 39 |
| 100,000 | 2/2 | 100,000 | 819 µs | 4.1 ms (2.7 ms–5.4 ms) | 9.5 ms | 0/0/0 | 1.3 ms | gw 64 matcher 52 mdpub 18 positions 23 risk1 38 |

### tcp-risk1-group

| offered/s | sustained reps | achieved/s | p50 | p99 (range over reps) | p99.9 | lost/dup/wrong | md print p99 | CPU % (user+sys) |
|---:|---:|---:|---:|---:|---:|---:|---:|---|
| 25,000 | 2/2 | 25,000 | 573 µs | 5.2 ms (5.2 ms–5.3 ms) | 27.7 ms | 0/0/0 | 967 µs | gw 57 matcher 42 mdpub 18 positions 22 risk1 38 |
| 50,000 | 2/2 | 50,000 | 623 µs | 2.6 ms (1.9 ms–3.3 ms) | 5.8 ms | 0/0/0 | 799 µs | gw 84 matcher 58 mdpub 28 positions 31 risk1 51 |
| 100,000 | 2/2 | 100,000 | 758 µs | 4.1 ms (2.8 ms–5.4 ms) | 21.5 ms | 0/0/0 | 1.7 ms | gw 64 matcher 45 mdpub 20 positions 22 risk1 38 |

- fsync naive @50000 (last rep):
- fsync group @50000 (last rep): {"svc":"matcher","orders":392056,"dedup":0,"journal_records":392056,"journal_writes":2837,"fills":432378,"fill_digest":"439c16be0a8290fc","resting":251,"recovered":0,"msgs_in":392056,"reads":2837,"msgs_out":392056,"writes":2838}

## Journal with --fsync 1: fdatasync per order (naive) vs per batch (group commit)

In the naive rows `lost` means *not acked before loadgen stopped waiting* (5 s after the last send): the matcher was still working through the backlog; nothing was dropped.

### fsync-tcp-risk1-naive

| offered/s | sustained reps | achieved/s | p50 | p99 (range over reps) | p99.9 | lost/dup/wrong | md print p99 | CPU % (user+sys) |
|---:|---:|---:|---:|---:|---:|---:|---:|---|
| 1,000 | 0/2 | 866 | 4311.7 ms | 6135.3 ms (5492.6 ms–6778.0 ms) | 6141.1 ms | 2141/0/0 | 859.8 ms | gw 4 matcher 4 mdpub 0 positions 0 risk1 3 |
| 5,000 | 0/2 | 894 | 307 µs | 539 µs (512 µs–565 µs) | 2.1 ms | 65700/0/0 | 935.3 ms | gw 14 matcher 3 mdpub 0 positions 0 risk1 6 |
| 25,000 | 0/2 | 1,165 | 371 µs | 16.8 ms (13.8 ms–19.9 ms) | 38.8 ms | 381361/0/0 | 1304.4 ms | gw 38 matcher 4 mdpub 0 positions 0 risk1 20 |
| 50,000 | 0/2 | 1,742 | 334 µs | 18.1 ms (14.7 ms–21.5 ms) | 59.5 ms | 772125/0/0 | 1010.8 ms | gw 35 matcher 4 mdpub 0 positions 0 risk1 19 |

### fsync-tcp-risk1-group

| offered/s | sustained reps | achieved/s | p50 | p99 (range over reps) | p99.9 | lost/dup/wrong | md print p99 | CPU % (user+sys) |
|---:|---:|---:|---:|---:|---:|---:|---:|---|
| 1,000 | 0/2 | 1,000 | 5.9 ms | 22.7 ms (12.3 ms–33.0 ms) | 43.0 ms | 0/0/0 | 6.2 ms | gw 10 matcher 7 mdpub 1 positions 2 risk1 6 |
| 5,000 | 0/2 | 5,000 | 5.6 ms | 14.2 ms (13.6 ms–14.7 ms) | 37.2 ms | 0/0/0 | 7.2 ms | gw 31 matcher 8 mdpub 2 positions 3 risk1 15 |
| 25,000 | 0/2 | 25,000 | 6.7 ms | 11.4 ms (11.1 ms–11.7 ms) | 14.5 ms | 0/0/0 | 4.5 ms | gw 52 matcher 10 mdpub 2 positions 4 risk1 34 |
| 50,000 | 0/2 | 50,000 | 7.2 ms | 21.4 ms (15.1 ms–27.8 ms) | 38.5 ms | 0/0/0 | 6.9 ms | gw 65 matcher 13 mdpub 2 positions 5 risk1 44 |

## kill -9 under load

| run | rate | kills | recovery ms (each kill) | sent | lost | dup | wrong | dedup acks | gw replayed | executed twice | fills matcher = positions | digest | PASS |
|---|---:|---:|---|---:|---:|---:|---:|---:|---:|---:|---|---|---|
| kill-matcher-tcp | 20,000 | 6 | 222, 358, 440, 667, 756, 952 | 600,000 | 0 | 0 | 0 | 16 | 0 | 0 | 647,882 = 647,882 | match | yes |
| kill-risk-tcp | 20,000 | 6 | 118, 122, 134, 137, 114, 114 | 600,000 | 0 | 0 | 0 | 16 | 64 | 0 | 647,770 = 647,770 | match | yes |
| kill-positions-tcp | 20,000 | 3 | 180, 173, 240 | 600,000 | 0 | 0 | 0 | 0 | 0 | 0 | 647,798 = 647,798 | match | yes |
| kill-mixed-tcp | 20,000 | 8 | 133, 346, 157, 125, 153, 941, 371, 118 | 800,000 | 0 | 0 | 0 | 25 | 70 | 0 | 863,076 = 863,076 | match | yes |
| kill-mixed-grpc | 20,000 | 8 | 155, 551, 321, 153, 138, 1396, 631, 119 | 800,000 | 0 | 0 | 0 | 48 | 159 | 0 | 862,818 = 862,818 | match | yes |
| kill-matcher-tcp-dedup0 | 20,000 | 6 | 272, 348, 575, 674, 755, 979 | 600,000 | 0 | 0 | 0 | 0 | 0 | 11 | 648,022 = 648,022 | match | NO |
| kill-risk-tcp-replay0 | 20,000 | 6 | 121, 121, 125, 122, 125, 134 | 600,000 | 109 | 0 | 0 | 0 | 0 | 0 | 647,650 = 647,650 | match | NO |
