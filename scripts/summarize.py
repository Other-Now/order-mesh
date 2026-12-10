#!/usr/bin/env python3
"""Turn results/<dir>/*.jsonl into results/<dir>/summary.md.   scripts/summarize.py results/local [P99_LIMIT_MS]"""
import collections
import json
import os
import re
import statistics
import sys

D = sys.argv[1]
LIMIT_US = float(sys.argv[2]) * 1000 if len(sys.argv) > 2 else 10_000
HOPS = ["lg_to_gw", "gw", "gw_to_risk", "risk", "risk_to_match", "match", "match_to_risk", "risk_resp",
        "risk_to_gw", "gw_resp", "gw_to_lg"]


def load(name):
    p = os.path.join(D, name)
    return [json.loads(l) for l in open(p)] if os.path.exists(p) else []


def us(x):
    return f"{x / 1000:.1f} ms" if x >= 1000 else f"{x:.0f} µs"


def med(xs):
    return statistics.median(xs) if xs else 0


def runs_with_cpu(rows):
    """Pair each loadgen line with the cpu line that follows it."""
    out, cpu = [], {r["label"]: r["cpu"] for r in rows if "cpu" in r}
    for r in rows:
        if "us" in r:
            r = dict(r)
            r["cpu"] = cpu.get(r["label"], {})
            out.append(r)
    return out


def sustained(r):
    return r["lost"] == 0 and r["dup"] == 0 and r["wrong"] == 0 and r["achieved_rps"] >= 0.99 * r["rate"] \
        and r["us"]["e2e"]["p99"] <= LIMIT_US


def group(rows):
    g = collections.OrderedDict()
    for r in rows:
        cfg, rate = re.match(r"(.*)@(\d+)", r["label"]).groups()
        g.setdefault(cfg, collections.OrderedDict()).setdefault(int(rate), []).append(r)
    return g


def sweep_tables(rows, md):
    best = {}
    for cfg, rates in group(rows).items():
        md.append(f"\n### {cfg}\n")
        md.append("| offered/s | sustained reps | achieved/s | p50 | p99 (range over reps) | p99.9 | lost/dup/wrong | md print p99 | CPU % (user+sys) |")
        md.append("|---:|---:|---:|---:|---:|---:|---:|---:|---|")
        for rate, rs in sorted(rates.items()):
            ok = sum(sustained(r) for r in rs)
            p99s = [r["us"]["e2e"]["p99"] for r in rs]
            cpu = collections.defaultdict(list)
            for r in rs:
                for n, c in r["cpu"].items():
                    cpu[n].append(c["user"] + c["sys"])
            cpus = " ".join(f"{n} {med(v):.0f}" for n, v in sorted(cpu.items()))
            md.append(f"| {rate:,} | {ok}/{len(rs)} | {med([r['achieved_rps'] for r in rs]):,.0f} | "
                      f"{us(med([r['us']['e2e']['p50'] for r in rs]))} | {us(med(p99s))} ({us(min(p99s))}–{us(max(p99s))}) | "
                      f"{us(med([r['us']['e2e']['p999'] for r in rs]))} | "
                      f"{sum(r['lost'] for r in rs)}/{sum(r['dup'] for r in rs)}/{sum(r['wrong'] for r in rs)} | "
                      f"{us(med([r['us']['md']['p99'] for r in rs]))} | {cpus} |")
            if med(p99s) <= LIMIT_US and ok * 2 > len(rs):
                best[cfg] = max(best.get(cfg, 0), rate)
    return best


def hop_table(rows, md):
    g = group(rows)
    cfgs = list(g)
    md.append("\n| hop | " + " | ".join(f"{c} p50 / p99" for c in cfgs) + " |")
    md.append("|---|" + "---:|" * len(cfgs))
    for h in HOPS + ["e2e"]:
        cells = []
        for c in cfgs:
            rs = [r for rr in g[c].values() for r in rr]
            cells.append(f"{us(med([r['us'][h]['p50'] for r in rs]))} / {us(med([r['us'][h]['p99'] for r in rs]))}")
        md.append(f"| {h} | " + " | ".join(cells) + " |")
    for c in cfgs:
        rs = [r for rr in g[c].values() for r in rr]
        md.append(f"\n{c}: {len(rs)} reps, sent {sum(r['sent'] for r in rs):,}, lost {sum(r['lost'] for r in rs)}, "
                  f"dup {sum(r['dup'] for r in rs)}, wrong {sum(r['wrong'] for r in rs)}")


def main():
    md = [f"# Results: {D}\n", "```", open(os.path.join(D, "env.txt")).read().strip() if os.path.exists(os.path.join(D, "env.txt")) else "", "```"]
    md.append(f"\nSustained = 0 lost/dup/wrong, achieved ≥ 99% of offered, e2e p99 ≤ {LIMIT_US / 1000:.0f} ms. "
              "Latency is measured from each order's *scheduled* send time (open loop, coordinated-omission corrected). "
              "Cells are the median over reps.")

    sw = runs_with_cpu(load("sweep.jsonl"))
    if sw:
        md.append("\n## Throughput vs latency\n")
        best = sweep_tables(sw, md)
        md.append(f"\n**Highest offered rate whose median p99 ≤ {LIMIT_US / 1000:.0f} ms (sustained in most reps):** " +
                  ", ".join(f"{c}: {r:,}/s" for c, r in best.items()))

    sc = runs_with_cpu(load("scaling.jsonl"))
    if sc:
        md.append("\n## Risk replicas 1 → 2 → 4\n")
        best = sweep_tables(sc, md)
        md.append(f"\n**Highest rate with median p99 ≤ {LIMIT_US / 1000:.0f} ms:** " + ", ".join(f"{c}: {r:,}/s" for c, r in best.items()))

    hp = runs_with_cpu(load("hops.jsonl"))
    if hp:
        md.append("\n## Per-hop latency, TCP vs gRPC\n")
        md.append("A hop is the difference between two CLOCK_MONOTONIC stamps carried in the order (one kernel clock). "
                  "`x_to_y` = wire + queueing + the receiver's read path; a bare service name = time inside that service.")
        hop_table(hp, md)

    pf = load("perf.jsonl")
    if pf:
        md.append("\n## Perf: matcher container growth stalls (--reserve 0 vs pre-sized)\n")
        md.append("| run | e2e p50 | e2e p99 | e2e p99.9 | risk_to_match p99 | slowest apply() | apply() > 1 ms |")
        md.append("|---|---:|---:|---:|---:|---:|---:|")
        extra = {r["label"]: r for r in pf if "slow_apply_total" in r}
        for r in pf:
            if "us" not in r:
                continue
            x = extra.get(r["label"].split("@")[0], {})
            md.append(f"| {r['label']} | {us(r['us']['e2e']['p50'])} | {us(r['us']['e2e']['p99'])} | {us(r['us']['e2e']['p999'])} | "
                      f"{us(r['us']['risk_to_match']['p99'])} | {us(x.get('apply_max_s', 0) * 1e6)} | {x.get('slow_apply_total', '')} |")

    jm = runs_with_cpu(load("journal.jsonl"))
    if jm:
        md.append("\n## Journal: one write() per order vs group commit\n")
        sweep_tables(jm, md)
        md.append("\n" + "\n".join(f"- {l.strip()}" for l in open(os.path.join(D, "journal_writes.txt"))) if os.path.exists(os.path.join(D, "journal_writes.txt")) else "")

    fs = runs_with_cpu(load("fsync.jsonl"))
    if fs:
        md.append("\n## Journal with --fsync 1: fdatasync per order (naive) vs per batch (group commit)\n")
        md.append("In the naive rows `lost` means *not acked before loadgen stopped waiting* (5 s after the last send): "
                  "the matcher was still working through the backlog; nothing was dropped.")
        sweep_tables(fs, md)

    kl = load("kill.jsonl")
    if kl:
        md.append("\n## kill -9 under load\n")
        md.append("| run | rate | kills | recovery ms (each kill) | sent | lost | dup | wrong | dedup acks | gw replayed | executed twice | fills matcher = positions | digest | PASS |")
        md.append("|---|---:|---:|---|---:|---:|---:|---:|---:|---:|---:|---|---|---|")
        for r in kl:
            md.append(f"| {r['label']} | {r['rate']:,} | {r['kills']} | {', '.join(map(str, r['recovery_ms']))} | {r['sent']:,} | {r['lost']} | "
                      f"{r['dup']} | {r['wrong']} | {r['dedup_acks']} | {r['gw_replayed']} | {r['executed_twice']} | "
                      f"{r['matcher_fills']:,} = {r['positions_fills']:,} | {'match' if r['matcher_digest'] == r['positions_digest'] else 'DIFF'} | "
                      f"{'yes' if r['pass'] else 'NO'} |")

    open(os.path.join(D, "summary.md"), "w").write("\n".join(md) + "\n")
    print("\n".join(md))


if __name__ == "__main__":
    main()
