#!/usr/bin/env bash
# Shared helpers for the local (WSL) bench scripts. Source this.
#
# Topology (all on 127.0.0.1):
#   loadgen -> gw :7101 -> risk-i :720i -> matcher :7301 --fills :7401--> positions (Go) :9601
#                                                                     \-> mdpub :7501 -> loadgen --md
# Prometheus text metrics: gw :9101, risk-i :921i, matcher :9301, mdpub :9501, positions :9601/metrics
ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
BIN=${BIN:-$HOME/om-build}
RUN=${RUN:-$HOME/om-run}
POSBIN=${POSBIN:-$HOME/om-build/positions}
CLK=$(getconf CLK_TCK)
mkdir -p "$RUN"

TRANSPORT=${TRANSPORT:-tcp}   # gw->risk and risk->matcher
RISK_N=${RISK_N:-1}
JMODE=${JMODE:-group}
FSYNC=${FSYNC:-0}
DEDUP=${DEDUP:-1}
WITH_MD=${WITH_MD:-1}
WITH_POS=${WITH_POS:-1}
JOURNAL=${JOURNAL:-$RUN/matcher.journal}

# start NAME CMD...   (background, log in $RUN/NAME.log, pid in $RUN/NAME.pid)
start() {
  local n=$1; shift
  nohup "$@" >>"$RUN/$n.log" 2>&1 &
  echo $! >"$RUN/$n.pid"
}
pid_of() { cat "$RUN/$1.pid" 2>/dev/null; }
kill9() { kill -9 "$(pid_of "$1")" 2>/dev/null || true; }
stop() { kill -TERM "$(pid_of "$1")" 2>/dev/null || true; }
wait_port() {   # wait_port PORT [timeout_s]
  local t=$(( ${2:-10} * 20 ))
  for _ in $(seq "$t"); do (exec 3<>/dev/tcp/127.0.0.1/"$1") 2>/dev/null && return 0; sleep 0.05; done
  echo "port $1 never opened" >&2; return 1
}
risk_addrs() { local s=""; for i in $(seq 1 "$RISK_N"); do s+="${s:+,}127.0.0.1:$((7200 + i))"; done; echo "$s"; }

start_matcher() {
  start matcher "$BIN/matcher" --port 7301 --fill-port 7401 --transport "$TRANSPORT" --journal "$JOURNAL" \
    --journal-mode "$JMODE" --fsync "$FSYNC" --dedup "$DEDUP" --reserve "${RESERVE:-4000000}" --metrics 9301
  wait_port 7401
}
start_risk() {   # start_risk I
  start "risk$1" "$BIN/risk" --id "$1" --port $((7200 + $1)) --transport "$TRANSPORT" --matcher 127.0.0.1:7301 \
    --metrics $((9210 + $1))
}
start_positions() { start positions "$POSBIN" --fills 127.0.0.1:7401 --http :9601; }

up() {   # fresh stack: empty journal, all services
  down
  rm -f "$RUN"/*.log "$JOURNAL"
  start_matcher
  for i in $(seq 1 "$RISK_N"); do start_risk "$i"; done
  if [ "$TRANSPORT" = tcp ]; then for i in $(seq 1 "$RISK_N"); do wait_port $((7200 + i)); done; else sleep 0.3; fi
  start gw "$BIN/gw" --port 7101 --transport "$TRANSPORT" --risk "$(risk_addrs)" --replay "${GW_REPLAY:-1}" --metrics 9101
  wait_port 7101
  [ "$WITH_MD" = 1 ] && { start mdpub "$BIN/mdpub" --port 7501 --matcher 127.0.0.1:7401 --metrics 9501; wait_port 7501; }
  [ "$WITH_POS" = 1 ] && [ -x "$POSBIN" ] && { start_positions; wait_port 9601; }
  sleep 0.5   # let every link connect
}

down() {
  for f in "$RUN"/*.pid; do [ -e "$f" ] || continue; kill -TERM "$(cat "$f")" 2>/dev/null || true; done
  sleep 0.3
  for f in "$RUN"/*.pid; do [ -e "$f" ] || continue; kill -9 "$(cat "$f")" 2>/dev/null || true; rm -f "$f"; done
}

# utime+stime (ticks) of a pid
cpu_ticks() { awk '{print $14, $15}' "/proc/$1/stat" 2>/dev/null || echo "0 0"; }

# run_load LABEL RATE SECS OUT.jsonl [extra loadgen flags]
# One loadgen JSON line, then one "cpu" line with each service's CPU (% of one core) during the run.
run_load() {
  local label=$1 rate=$2 secs=$3 out=$4; shift 4
  declare -A u0 s0
  local names=()
  for f in "$RUN"/*.pid; do
    local n; n=$(basename "$f" .pid); names+=("$n")
    read -r u0[$n] s0[$n] < <(cpu_ticks "$(cat "$f")")
  done
  local t0; t0=$(date +%s.%N)
  "$BIN/loadgen" --rate "$rate" --secs "$secs" --label "$label" --json "$out" "$@" || true
  local t1; t1=$(date +%s.%N)
  local line="{\"label\":\"$label\",\"cpu\":{" first=1
  for n in "${names[@]}"; do
    [ -e "$RUN/$n.pid" ] || continue
    local u s; read -r u s < <(cpu_ticks "$(cat "$RUN/$n.pid")")
    local pu ps
    pu=$(awk -v a="${u0[$n]}" -v b="$u" -v t0="$t0" -v t1="$t1" -v c="$CLK" 'BEGIN{printf "%.0f", (b-a)/c/(t1-t0)*100}')
    ps=$(awk -v a="${s0[$n]}" -v b="$s" -v t0="$t0" -v t1="$t1" -v c="$CLK" 'BEGIN{printf "%.0f", (b-a)/c/(t1-t0)*100}')
    [ $first = 1 ] || line+=","
    line+="\"$n\":{\"user\":$pu,\"sys\":$ps}"
    first=0
  done
  echo "$line}}" >>"$out"
}

metric() {   # metric PORT NAME  -> value
  curl -s "http://127.0.0.1:$1/metrics" 2>/dev/null | awk -v n="om_$2" 'index($0, n"{")==1 || index($0, n" ")==1 {print $2; exit}'
}
