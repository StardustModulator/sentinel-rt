#!/bin/sh
# Reaction-latency benchmark: start sentinel + armsim, optionally a CPU hog,
# then run latbench (which plays the teleop link and injects N stalls).
#
#   bench/run-bench.sh [BIN_DIR]
#   env: N=200  HOG_THREADS=0  HOG_PRIO=45  LABEL=host  CSV=build/bench/latency-<label>.csv
#
# POSIX sh so the same script runs on the QNX target (deploy with qnx/deploy.sh).
set -eu

BIN=${1:-build/host/bin}
N=${N:-200}
HOG_THREADS=${HOG_THREADS:-0}
HOG_PRIO=${HOG_PRIO:-45}
PORT=${PORT:-47100}
LABEL=${LABEL:-$(uname -s | tr 'A-Z' 'a-z')}
[ "$HOG_THREADS" -gt 0 ] && LABEL="$LABEL+hog${HOG_THREADS}@${HOG_PRIO}"
OUTDIR=${OUTDIR:-build/bench}
CSV=${CSV:-$OUTDIR/latency-$(echo "$LABEL" | tr '+@' '__').csv}
case $CSV in */*) mkdir -p "${CSV%/*}" ;; esac   # no dirname (toybox on QNX)

SENTINEL_NS=bench$$
SENTINEL_RUN_DIR=/tmp/sentinel-rt-bench$$
export SENTINEL_NS SENTINEL_RUN_DIR
mkdir -p "$SENTINEL_RUN_DIR"

PIDS=""
cleanup() {
    for p in $PIDS; do kill "$p" 2>/dev/null || true; done
    wait 2>/dev/null || true
    rm -rf "$SENTINEL_RUN_DIR"
}
trap cleanup EXIT INT TERM

"$BIN/sentinel" --telemetry "127.0.0.1:$PORT" --hold-recover-ms 50 --degraded-recover-ms 30 \
    --ctrl-warn-ms 20 --ctrl-stop-ms 200 --quiet &
PIDS="$PIDS $!"
"$BIN/armsim" --quiet &
PIDS="$PIDS $!"

if [ "$HOG_THREADS" -gt 0 ]; then
    # one bounded hog (faultinj caps it at 60 s), killed on exit
    "$BIN/faultinj" hog --threads "$HOG_THREADS" --prio "$HOG_PRIO" --for 60000 >/dev/null 2>&1 &
    PIDS="$PIDS $!"
fi

"$BIN/latbench" -n "$N" --port "$PORT" --csv "$CSV" --label "$LABEL"
