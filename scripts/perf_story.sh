#!/usr/bin/env bash
# Before/after for the matcher stall: --reserve 0 (containers grow by doubling/rehash on the only
# thread) vs --reserve 4000000 (pre-sized). Fresh stack per run, 100k orders/s for SECS seconds.
#   scripts/perf_story.sh OUT.jsonl [REPS] [SECS] [RATE]
set -euo pipefail
source "$(dirname "$0")/lib.sh"
OUT=$1
REPS=${2:-3}
SECS=${3:-10}
RATE=${4:-100000}
for rep in $(seq "$REPS"); do
  for res in 0 4000000; do
    RESERVE=$res up
    run_load "reserve$res-rep$rep@$RATE" "$RATE" "$SECS" "$OUT" --warmup 2
    printf '{"label":"reserve%s-rep%s","slow_apply_total":%s,"apply_max_s":%s}\n' "$res" "$rep" \
      "$(metric 9301 slow_apply_total)" "$(metric 9301 apply_max_seconds)" >>"$OUT"
    tail -n 3 "$OUT" | head -n 1 >"$RUN/last.jsonl"; python3 "$ROOT/scripts/show.py" "$RUN/last.jsonl" --hops
    tail -n 1 "$OUT"
    down
  done
done
