#!/usr/bin/env bash
# kill -9 under load, then reconcile.
#   scripts/kill_test.sh TARGET RATE SECS KILLS OUT.jsonl
#   TARGET: risk (alternates risk1/risk2) | matcher | positions | mixed (cycles all three)
#   env: TRANSPORT, DEDUP=0 (matcher control), GW_REPLAY=0 (gateway control), RISK_N (default 2)
#
# Each victim is restarted immediately (what a supervisor / kubelet does). Recovery time for the
# matcher = kill -> the restarted process has acked its first order (om_orders_total+om_dedup_total
# > 0, polled every 10 ms); for risk = kill -> the gateway has both risk links up again; for
# positions = kill -> the restarted service (which starts empty and resubscribes from seq 0) has
# re-applied every fill that existed at the moment of the kill.
#
# Pass criteria printed in the result line:
#   loadgen: lost = dup = wrong = 0        every order acked exactly once, with the right verdict
#   journal: executed_twice = 0            no order executed twice by the matcher
#   positions vs matcher: same fill count, same digest, gaps = 0, net qty = cash = 0
set -euo pipefail
export RISK_N=${RISK_N:-2}
source "$(dirname "$0")/lib.sh"
TARGET=$1 RATE=$2 SECS=$3 KILLS=$4 OUT=$5
TAG="kill-$TARGET-$TRANSPORT${LABEL:+-$LABEL}"

ms() { echo $(( $(date +%s%N) / 1000000 )); }
poll_until() {   # poll_until CMD...  (every 10 ms, max 30 s) -> echo ms since the kill (T_KILL)
  for _ in $(seq 3000); do "$@" && { echo $(( $(ms) - T_KILL )); return 0; }; sleep 0.01; done
  echo -1
}
matcher_acking() { local a b; a=$(metric 9301 orders_total); b=$(metric 9301 dedup_total); [ -n "$a" ] && [ "$(echo "$a + $b > 0" | bc)" = 1 ]; }
risk_links_full() { [ "$(metric 9101 risk_links_up)" = "$RISK_N" ]; }
POS_TARGET=0
positions_caught_up() {   # has re-applied every fill that existed when it was killed
  local p; p=$(curl -s localhost:9601/metrics | awk '/^om_positions_fills_applied/ {printf "%d", $2}')
  [ -n "$p" ] && [ "$p" -ge "$POS_TARGET" ]
}

up
"$BIN/loadgen" --rate "$RATE" --secs "$SECS" --warmup 0 --label "$TAG" --json "$RUN/kill_lg.jsonl" --ts "$RUN/kill_ts.csv" \
  >/dev/null 2>"$RUN/kill_lg.err" &
LG=$!
interval=$(echo "$SECS / ($KILLS + 1)" | bc -l)
rec=()
victims=()
for k in $(seq "$KILLS"); do
  sleep "$interval"
  case $TARGET in
    mixed) v=$(echo "risk1 matcher positions risk2" | cut -d' ' -f$(( (k - 1) % 4 + 1 )));;
    risk) v=risk$(( (k - 1) % RISK_N + 1 ));;
    *) v=$TARGET;;
  esac
  victims+=("$v")
  T_KILL=$(ms)
  kill9 "$v"
  case $v in
    matcher) start_matcher; rec+=("$(poll_until matcher_acking)");;
    risk*) start_risk "${v#risk}"; rec+=("$(poll_until risk_links_full)");;
    positions) m=$(metric 9301 fills_total); POS_TARGET=${m%.*}; start_positions; rec+=("$(poll_until positions_caught_up)");;
  esac
  echo "[kill $k] $v recovered in ${rec[-1]} ms" >&2
done
wait $LG || true
sleep 1
psum=$(curl -s localhost:9601/summary)
mfills=$(metric 9301 fills_total); hi=$(metric 9301 fill_digest_hi); lo=$(metric 9301 fill_digest_lo)
mdig=$(printf '%08x%08x' "${hi%.*}" "${lo%.*}")
gw_replayed=$(metric 9101 replayed_total)
down
verify=$("$BIN/matcher" --verify "$JOURNAL" || true)
python3 - "$OUT" "$TAG" "$RUN/kill_lg.jsonl" "$psum" "${mfills%.*}" "$mdig" "$verify" "${gw_replayed%.*}" \
  "$(IFS=,; echo "${rec[*]}")" "$(IFS=,; echo "${victims[*]}")" "$RATE" "$SECS" <<'EOF'
import json, sys
out, tag, lgf, psum, mfills, mdig, verify, gwrep, rec, victims, rate, secs = sys.argv[1:]
lg = json.loads(open(lgf).read().strip().splitlines()[-1])
p = json.loads(psum) if psum else {}
v = json.loads(verify) if verify else {}
rec = [int(x) for x in rec.split(",") if x]
r = {"label": tag, "rate": int(rate), "secs": float(secs), "kills": len(rec), "victims": victims.split(","),
     "recovery_ms": rec, "sent": lg["sent"], "lost": lg["lost"], "dup": lg["dup"], "wrong": lg["wrong"],
     "dedup_acks": lg["dedup_acks"], "no_risk": lg["reasons"]["no_risk"], "gw_replayed": int(gwrep or 0),
     "e2e_max_us": lg["us"]["e2e"]["max"], "e2e_p99_us": lg["us"]["e2e"]["p99"],
     "journal_records": v.get("journal_records"), "executed_twice": v.get("executed_twice"),
     "matcher_fills": int(mfills or 0), "matcher_digest": mdig, "positions_fills": p.get("fills"),
     "positions_digest": p.get("fill_digest"), "positions_gaps": p.get("gaps"),
     "positions_net_qty": p.get("net_qty_sum_abs"), "positions_cash_sum": p.get("cash_sum")}
r["reconciled"] = (r["matcher_fills"] == r["positions_fills"] and mdig == r["positions_digest"]
                   and r["positions_gaps"] == 0 and r["positions_net_qty"] == 0 and r["positions_cash_sum"] == 0)
r["pass"] = r["lost"] == 0 and r["dup"] == 0 and r["wrong"] == 0 and r["executed_twice"] == 0 and r["reconciled"]
open(out, "a").write(json.dumps(r) + "\n")
print(f'{tag}: kills={r["kills"]} recovery_ms={rec} sent={r["sent"]} lost={r["lost"]} dup={r["dup"]} '
      f'wrong={r["wrong"]} dedup_acks={r["dedup_acks"]} executed_twice={r["executed_twice"]} '
      f'fills m/p={r["matcher_fills"]}/{r["positions_fills"]} digest_match={mdig == r["positions_digest"]} '
      f'reconciled={r["reconciled"]} PASS={r["pass"]}')
EOF
