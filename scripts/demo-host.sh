#!/usr/bin/env bash
# Sentinel-RT host demo: run the whole system on Linux with the live
# dashboard, and walk through every scripted fault scenario in scenarios/,
# asserting the supervisor's reaction (state sequence, causes, deadlines,
# acks) at each step.
#
#   ./scripts/demo-host.sh            (run `make` first)
#   env: SRT_PROFILE=strict|ci  timing profile (default strict; CI uses ci),
#                               see scenarios/profiles/
#        VIZ=0           don't start the dashboard
#        TEL_PORT=47000  VIZ_HTTP_PORT=8080
#        DEMO_KEEP=1     leave everything running at the end until Ctrl-C
#        PAUSE=1.0       seconds between scenarios (for recording)
#        SCENARIOS="01 05"  run a subset (default: all)
#
# The same scenarios run on the QNX target with scenarios/run.sh, which uses
# /dev/sentinel there (cat /dev/sentinel; echo reset > /dev/sentinel).
set -uo pipefail

cd "$(dirname "$0")/.."
BIN=${BIN:-build/host/bin}
TEL_PORT=${TEL_PORT:-47000}
VIZ_HTTP_PORT=${VIZ_HTTP_PORT:-8080}
VIZ=${VIZ:-1}
PAUSE=${PAUSE:-1.0}
PROFILE=${SRT_PROFILE:-strict}

export SENTINEL_NS=demo$$
export SENTINEL_RUN_DIR=/tmp/sentinel-rt-demo$$
export SRT_KEEP_RUN_DIR=1
RUN=$SENTINEL_RUN_DIR
mkdir -p "$RUN"
EVENTS=$RUN/events.csv

VIZ_PID=
cleanup() {
    [ -n "$VIZ_PID" ] && kill "$VIZ_PID" 2>/dev/null && wait "$VIZ_PID" 2>/dev/null
    rm -rf "$RUN"
}
trap cleanup EXIT

if [ "$VIZ" = 1 ] && command -v python3 >/dev/null; then
    python3 host/viz/viz.py --udp-port "$TEL_PORT" --http-port "$VIZ_HTTP_PORT" >"$RUN/viz.log" 2>&1 &
    VIZ_PID=$!
    echo "   dashboard: http://127.0.0.1:$VIZ_HTTP_PORT/"
fi

KEEP=()
[ "${DEMO_KEEP:-0}" = 1 ] && KEEP=(--keep)
# shellcheck disable=SC2086
scenarios/run.sh --profile "$PROFILE" --bin "$BIN" --telemetry "127.0.0.1:$TEL_PORT" \
    --events-csv "$EVENTS" --pause "$PAUSE" "${KEEP[@]}" ${SCENARIOS:-all}
rc=$?

printf '\n\033[1m== Event log (detection -> command in force at the arm)\033[0m\n'
if [ -s "$EVENTS" ]; then
    awk -F, 'NR==1{printf "   %-4s %-9s %-10s %-15s %-10s %-5s %-11s %s\n","id","from","to","cause","value","cmd","ack","latency_us"; next}
             {printf "   %-4s %-9s %-10s %-15s %-10.4g %-5s %-11s %s\n",$1,$3,$4,$5,$6,$11,$14,($13<0?"-":$13)}' "$EVENTS"
fi
if [ $rc -ne 0 ]; then
    printf '\n\033[1m== Demo finished with failures (profile %s)\033[0m\n' "$PROFILE"
    exit 1
fi
printf '\n\033[1m== Demo complete: every fault produced the expected safe state (profile %s)\033[0m\n' "$PROFILE"
