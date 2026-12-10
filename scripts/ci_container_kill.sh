#!/usr/bin/env bash
# kill -9 test against the containerised stack (GitHub Actions only: there is no Docker on the dev box).
#   scripts/ci_container_kill.sh compose|kind RATE SECS OUT.jsonl
# Kills, in order, while loadgen runs: matcher, risk replica 1, positions. Each process is killed
# inside its container; deploy/run.sh exits, and compose (restart: always) or the kubelet restarts
# the container. Recovery = kill -> restarted matcher acks its first order / gw has both risk links /
# positions has caught up with the matcher's fill count, polled every 50 ms from inside the network.
set -euo pipefail
ENV=$1 RATE=$2 SECS=$3 OUT=$4
cd "$(dirname "$0")/.."

if [ "$ENV" = compose ]; then
  NET=$(docker inspect "$(docker compose ps -q gw)" -f '{{range $k, $v := .NetworkSettings.Networks}}{{$k}}{{end}}')
  in_net() { docker compose exec -T gw "$@"; }
  kill_in() { docker compose exec -T "$1" pkill -9 -x "$2"; }
  run_loadgen() { docker run --rm --network "$NET" order-mesh:local loadgen --host gw "$@"; }
  verify() { docker compose exec -T matcher matcher --verify /data/matcher.journal; }
  RISK1=risk1
else
  in_net() { kubectl exec deploy/gw -- "$@"; }
  kill_in() { if [ "$1" = risk1 ]; then kubectl exec risk-0 -- pkill -9 -x "$2"; else kubectl exec "deploy/$1" -- pkill -9 -x "$2"; fi; }
  run_loadgen() { kubectl run loadgen --rm -i --restart=Never --image order-mesh:local --image-pull-policy Never -- loadgen --host gw "$@"; }
  verify() { kubectl exec deploy/matcher -- matcher --verify /data/matcher.journal; }
  RISK1=risk1
fi

now_ms() { date +%s%3N; }
# Poll a condition inside the network; prints the epoch ms at which it first held.
poll() {
  in_net sh -c "for i in \$(seq 1200); do if $1; then date +%s%3N; exit 0; fi; sleep 0.05; done; echo -1"
}
M='curl -s matcher:9301/metrics'
COND_MATCHER="$M | awk '/^om_orders_total|^om_dedup_total/ {s+=\$2} END {exit !(s>0)}'"
COND_RISK="curl -s localhost:9101/metrics | awk '/^om_risk_links_up/ {exit !(\$2==2)}'"
# positions restarts empty and resubscribes from seq 0: recovered = re-applied every fill that existed at the kill
cond_pos() { echo "curl -s positions:9601/metrics | awk '/^om_positions_fills_applied/ {exit !(\$2>=$1)}'"; }

run_loadgen --rate "$RATE" --secs "$SECS" --warmup 0 --label "kill-$ENV" >/tmp/kill_lg.json 2>/tmp/kill_lg.err &
LG=$!
step=$(( SECS / 4 ))
rec=()
for v in "matcher matcher $COND_MATCHER" "$RISK1 risk $COND_RISK" "positions positions POS"; do
  sleep "$step"
  set -- $v
  svc=$1 bin=$2
  cond=${v#"$svc $bin "}
  if [ "$cond" = POS ]; then cond=$(cond_pos "$(in_net curl -s matcher:9301/metrics | awk '/^om_fills_total/ {printf "%d", $2}')"); fi
  t0=$(now_ms)
  kill_in "$svc" "$bin" || true
  t1=$(poll "$cond")
  r=$(( t1 < 0 ? -1 : t1 - t0 ))
  echo "kill $svc: recovered in $r ms" >&2
  rec+=("\"$svc\":$r")
done
wait $LG || true
cat /tmp/kill_lg.err >&2 || true
sleep 2
lg=$(grep '^{' /tmp/kill_lg.json | tail -n 1)
psum=$(in_net curl -s positions:9601/summary)
mm=$(in_net curl -s matcher:9301/metrics)
mfills=$(echo "$mm" | awk '/^om_fills_total/ {printf "%d", $2}')
mdig=$(printf '%08x%08x' "$(echo "$mm" | awk '/^om_fill_digest_hi/ {printf "%d", $2}')" "$(echo "$mm" | awk '/^om_fill_digest_lo/ {printf "%d", $2}')")
ver=$(verify || true)
python3 - "$OUT" "$ENV" "$lg" "$psum" "$mfills" "$mdig" "$ver" "{$(IFS=,; echo "${rec[*]}")}" <<'EOF'
import json, sys
out, env, lg, psum, mfills, mdig, ver, rec = sys.argv[1:]
lg, p, v, rec = json.loads(lg), json.loads(psum), json.loads(ver), json.loads(rec)
r = {"env": env, "rate": lg["rate"], "secs": lg["secs"], "recovery_ms": rec, "sent": lg["sent"], "lost": lg["lost"],
     "dup": lg["dup"], "wrong": lg["wrong"], "dedup_acks": lg["dedup_acks"], "e2e_p99_us": lg["us"]["e2e"]["p99"],
     "e2e_max_us": lg["us"]["e2e"]["max"], "executed_twice": v["executed_twice"], "matcher_fills": int(mfills),
     "positions_fills": p["fills"], "digest_match": mdig == p["fill_digest"], "gaps": p["gaps"],
     "net_qty": p["net_qty_sum_abs"], "cash_sum": p["cash_sum"]}
r["pass"] = (r["lost"] == 0 and r["dup"] == 0 and r["wrong"] == 0 and r["executed_twice"] == 0 and r["digest_match"]
             and r["matcher_fills"] == r["positions_fills"] and r["gaps"] == 0 and r["net_qty"] == 0 and r["cash_sum"] == 0)
open(out, "a").write(json.dumps(r) + "\n")
print(json.dumps(r))
sys.exit(0 if r["pass"] else 1)
EOF
