#!/usr/bin/env bash
# Sentinel-RT host demo: run the whole system on Linux and walk through a
# scripted fault sequence, checking the supervisor's reaction at each step.
#
#   ./scripts/demo-host.sh            (run `make` first)
#   env: VIZ=0           don't start the dashboard
#        TEL_PORT=47000  VIZ_HTTP_PORT=8080
#        DEMO_KEEP=1     leave everything running at the end until Ctrl-C
#        PAUSE=1.0       seconds between steps (for recording)
#
# The same steps on the QNX target use /dev/sentinel instead of the shim
# files (cat /dev/sentinel; echo reset > /dev/sentinel); see qnx/README.md.
set -euo pipefail

cd "$(dirname "$0")/.."
BIN=${BIN:-build/host/bin}
TEL_PORT=${TEL_PORT:-47000}
VIZ_HTTP_PORT=${VIZ_HTTP_PORT:-8080}
VIZ=${VIZ:-1}
PAUSE=${PAUSE:-1.0}

for b in sentinel armsim teleop faultinj sentinelctl sentinel-dev; do
    [ -x "$BIN/$b" ] || { echo "missing $BIN/$b: run 'make' first" >&2; exit 1; }
done

export SENTINEL_NS=demo$$
export SENTINEL_RUN_DIR=/tmp/sentinel-rt-demo$$
RUN=$SENTINEL_RUN_DIR
mkdir -p "$RUN"
DEV_STATUS=$RUN/dev/sentinel      # QNX: /dev/sentinel
DEV_CTL=$RUN/dev/sentinel.ctl     # QNX: /dev/sentinel
EVENTS=$RUN/events.csv

PIDS=()
TAIL_PID=
cleanup() {
    set +e
    [ -n "$TAIL_PID" ] && kill "$TAIL_PID" 2>/dev/null
    for name in teleop armsim sentinel-dev sentinel; do
        "$BIN/faultinj" kill "$name" --term >/dev/null 2>&1
    done
    for p in "${PIDS[@]}"; do kill "$p" 2>/dev/null; done
    # only our own children: the log follower exits by itself with the sentinel
    for p in "${PIDS[@]}"; do wait "$p" 2>/dev/null; done
    rm -rf "$RUN"
}
trap cleanup EXIT INT TERM

bold() { printf '\n\033[1m== %s\033[0m\n' "$*"; }
note() { printf '   %s\n' "$*"; }
pause() { sleep "$PAUSE"; }
FAILS=0
expect() { # expect STATE TIMEOUT_MS
    if out=$("$BIN/sentinelctl" wait "$1" "$2" 2>&1); then
        note "ok: $out"
    else
        note "UNEXPECTED: $out"
        FAILS=$((FAILS + 1))
    fi
}
expect_cause() {
    local c
    c=$(grep '^cause:' "$DEV_STATUS" 2>/dev/null | awk '{print $2}')
    if [ "$c" = "$1" ]; then note "ok: cause $c"; else note "UNEXPECTED cause: '$c' (want $1)"; FAILS=$((FAILS + 1)); fi
}
dev() { # write a command to the /dev/sentinel equivalent
    note "\$ echo $1 > /dev/sentinel"
    echo "$1" >"$DEV_CTL"
    sleep 0.2
}
start() { # start NAME ARGS...
    local name=$1; shift
    "$BIN/$name" "$@" >>"$RUN/$name.log" 2>&1 &
    PIDS+=($!)
}

bold "Starting Sentinel-RT on the host (namespace $SENTINEL_NS)"
note "no SCHED_FIFO without root: expect warnings and Linux-sized jitter"
if [ "$VIZ" = 1 ] && command -v python3 >/dev/null; then
    python3 host/viz/viz.py --udp-port "$TEL_PORT" --http-port "$VIZ_HTTP_PORT" >"$RUN/viz.log" 2>&1 &
    PIDS+=($!)
    note "dashboard: http://127.0.0.1:$VIZ_HTTP_PORT/"
fi
# host deadlines for the controller are relaxed (no RT scheduling here);
# on QNX the defaults are 5 ms / 25 ms
start sentinel --telemetry "127.0.0.1:$TEL_PORT" --events-csv "$EVENTS" \
    --ctrl-warn-ms 20 --ctrl-stop-ms 150
SENTINEL_PID=${PIDS[-1]}
"$BIN/sentinelctl" wait HOLD 3000 >/dev/null
touch "$RUN/sentinel.log"
tail -n +1 -f --pid="$SENTINEL_PID" "$RUN/sentinel.log" | grep --line-buffered ' -> \|RESET' | sed -u 's/^/      | /' &
TAIL_PID=$!
start armsim
start sentinel-dev
start teleop --path figure8
expect RUN 5000
pause
note "\$ cat /dev/sentinel"
sed 's/^/      /' "$DEV_STATUS" | head -6

bold "1. Network stall: teleop goes silent for 300 ms"
"$BIN/faultinj" stall 300 2>/dev/null
expect HOLD 1000
note "link back: HOLD from teleop staleness is not latched, recovers after dwell"
expect RUN 3000
pause

bold "2. Slow link: +30 ms per teleop cycle for 2 s"
"$BIN/faultinj" latency 30000 --for 2000 2>/dev/null
expect DEGRADED 1500
expect RUN 5000
pause

bold "3. Lossy link: 60% of teleop cycles dropped for 2 s"
"$BIN/faultinj" drop 60 --for 2000 2>/dev/null
sleep 2.2
note "state during/after loss: $("$BIN/sentinelctl" state)"
expect RUN 5000
pause

bold "4. CPU hog: 2 busy threads for 2 s (SCHED_FIFO 45 when root)"
"$BIN/faultinj" hog --threads 2 --prio 45 --for 2000 2>/dev/null
note "state after hog: $("$BIN/sentinelctl" state)"
expect RUN 5000
pause

bold "5. Controller runaway: 12 N m torque bias on the base joint"
"$BIN/faultinj" runaway --joint 0 --torque 12 2>/dev/null
expect ESTOP 2000
"$BIN/faultinj" clear >/dev/null 2>&1
note "ESTOP is latched; operator resets through the device"
sleep 0.5
dev reset
expect RUN 3000
pause

bold "6. Controller hang: armsim control loop frozen for 400 ms"
"$BIN/faultinj" freeze 400 2>/dev/null
expect SAFE_STOP 2000
sleep 0.6
dev reset
expect RUN 3000
pause

bold "7. Controller crash: SIGKILL armsim"
"$BIN/faultinj" kill armsim 2>/dev/null
expect SAFE_STOP 2000
note "restart the controller; SAFE_STOP stays latched until reset"
start armsim
sleep 0.5
note "state: $("$BIN/sentinelctl" state)"
dev reset
expect RUN 3000
pause

bold "8. No-fly zone: operator steers toward the vessel"
"$BIN/faultinj" kill teleop --term 2>/dev/null
start teleop --path approach
expect RUN 3000
expect HOLD 12000
sleep 0.3
expect_cause nofly_zone
grep -E '^(nofly_clearance_m|tip_m):' "$DEV_STATUS" | sed 's/^/      /'
note "operator retracts (figure-8 again) and resets: grace window allows the retreat"
"$BIN/faultinj" kill teleop --term 2>/dev/null
start teleop --path figure8
sleep 0.2
dev reset
expect RUN 4000
pause

bold "9. Operator E-stop through the device"
dev estop
expect ESTOP 1000
sleep 0.5
note "still latched: $("$BIN/sentinelctl" state)"
dev reset
expect RUN 3000

bold "Event log (detection -> arm acknowledged latency)"
kill "$TAIL_PID" 2>/dev/null || true
TAIL_PID=
sleep 0.2
awk -F, 'NR==1{printf "   %-4s %-9s %-10s %-15s %-10s %-5s %s\n","id","from","to","cause","value","cmd","latency_us"; next}
         {printf "   %-4s %-9s %-10s %-15s %-10.4g %-5s %s\n",$1,$3,$4,$5,$6,$11,($13<0?"(no ack)":$13)}' "$EVENTS"
echo
grep -E '^(reaction_latency_us|arm_overruns|arm_jitter_max_us):' "$DEV_STATUS" | sed 's/^/   /'

if [ "${DEMO_KEEP:-0}" = 1 ]; then
    bold "Still running (Ctrl-C to stop)"
    wait "$SENTINEL_PID"
fi
if [ "$FAILS" -ne 0 ]; then
    bold "Demo finished with $FAILS unexpected result(s)"
    exit 1
fi
bold "Demo complete: every fault produced the expected safe state"
