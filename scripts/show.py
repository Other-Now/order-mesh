#!/usr/bin/env python3
"""Print loadgen JSON lines as a table: scripts/show.py FILE.jsonl [--hops]"""
import json
import sys

HOPS = ["lg_to_gw", "gw", "gw_to_risk", "risk", "risk_to_match", "match", "match_to_risk", "risk_resp",
        "risk_to_gw", "gw_resp", "gw_to_lg"]

def main():
    hops = "--hops" in sys.argv
    for line in open(sys.argv[1]):
        d = json.loads(line)
        if "us" not in d:
            continue
        u = d["us"]
        e = u["e2e"]
        print(f'{d["label"]:34s} acked/s={d["achieved_rps"]:>7} lost={d["lost"]} dup={d["dup"]} wrong={d["wrong"]} '
              f'p50={e["p50"]:>8.1f} p99={e["p99"]:>9.1f} p99.9={e["p999"]:>9.1f} max={e["max"]:>9.1f} us  '
              f'lag_p99={u["sender_lag"]["p99"]:.0f} md_p99={u["md"]["p99"]:.0f}')
        if hops:
            print("    " + "  ".join(f'{h}={u[h]["p50"]:.0f}/{u[h]["p99"]:.0f}' for h in HOPS))

if __name__ == "__main__":
    main()
