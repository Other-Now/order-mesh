#!/usr/bin/env bash
# Throughput-vs-latency sweep. A fresh stack (empty journal, empty books) per rate point, so every
# point starts from the same state; REPS repetitions of each.
#   scripts/sweep.sh OUT.jsonl "RATES" [SECS] [REPS]      env: TRANSPORT RISK_N JMODE FSYNC LABEL HOPS
set -euo pipefail
source "$(dirname "$0")/lib.sh"
OUT=$1
RATES=${2:-"20000 50000 100000"}
SECS=${3:-8}
REPS=${4:-1}
for rep in $(seq "$REPS"); do
  for r in $RATES; do
    up
    run_load "${LABEL:-$TRANSPORT}-risk$RISK_N-$JMODE@$r#$rep" "$r" "$SECS" "$OUT" --warmup 2 --md 127.0.0.1:7501
    tail -n 2 "$OUT" | head -n 1 >"$RUN/last.jsonl"; python3 "$ROOT/scripts/show.py" "$RUN/last.jsonl" ${HOPS:+--hops}
    down
  done
done
