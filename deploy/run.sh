#!/bin/sh
# Container entrypoint: run the service as a CHILD of this shell, not as PID 1.
# The kernel ignores SIGKILL sent to a namespace's PID 1 from inside it, so with the service as
# PID 1 `kill -9` (via docker/kubectl exec) would do nothing. Here kill -9 hits the service, the
# shell exits with its status, and the container restarts (compose restart: always, or the kubelet),
# keeping the volume that holds the matcher's journal.
"$@" &
child=$!
trap 'kill -TERM $child 2>/dev/null' TERM INT
wait $child
status=$?
if kill -0 $child 2>/dev/null; then wait $child; status=$?; fi   # woke up for the trap: wait for the exit
echo "run.sh: $1 exited with status $status" >&2
exit $status
