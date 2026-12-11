#!/usr/bin/env bash
# Capture REAL Linux-host terminal output for the video's terminal cards.
# Starts the host build (sentinel, armsim, sentinel-dev shim, teleop) with the
# same host deadlines as scenarios/run.sh, runs the operator commands of shots
# 5-9, and writes one transcript per shot to OUTDIR/*.txt. On the host the
# "device" is the shim's status file + FIFO under $SENTINEL_RUN_DIR/dev/ (no
# resource manager), so the transcripts say "dev/sentinel", never /dev/sentinel.
#
#   scripts/video/capture-host-terminal.sh BIN OUTDIR
set -uo pipefail
BIN=$(cd "$1" && pwd); OUT=$2
mkdir -p "$OUT"
export SENTINEL_NS=vid$$
export SENTINEL_RUN_DIR=/tmp/srtfin/video/run$$
RUN=$SENTINEL_RUN_DIR
mkdir -p "$RUN"
ARGS="--ctrl-warn-ms 20 --ctrl-stop-ms 150 --ack-timeout-ms 20 --keepalive-ms 100"
PIDS=
start() { "$BIN/$1" "${@:2}" >>"$RUN/$1.log" 2>&1 & PIDS="$PIDS $!"; }
cleanup() {
    for n in teleop armsim sentinel-dev sentinel; do
        "$BIN/faultinj" kill "$n" --term --wait-ms 1000 --no-mark >/dev/null 2>&1
    done
    for p in $PIDS; do kill "$p" 2>/dev/null; done
    wait 2>/dev/null
    rm -rf "$RUN"
}
trap cleanup EXIT

# run "CMD" : print "$ CMD" and its real output (cwd = the run dir)
run() { printf '$ %s\n' "$1"; (cd "$RUN" && PATH="$BIN:$PATH" bash -c "$1" 2>&1); }
waitst() { "$BIN/sentinelctl" wait "$1" "${2:-3000}" >/dev/null; }

start sentinel $ARGS
waitst HOLD || { echo "sentinel did not start" >&2; exit 1; }
start armsim
start sentinel-dev
start teleop --path figure8
waitst RUN 5000 || { echo "no RUN" >&2; exit 1; }
sleep 1.5

{ run "cat dev/sentinel"; } >"$OUT/devsentinel-cat.txt"
{ run "sentinelctl status"; } >"$OUT/sentinelctl-status.txt"

# shot 5: stall 300 -> DEGRADED, HOLD, back to RUN
C=$("$BIN/sentinelctl" mark); C=${C%% *}
{ run "faultinj stall 300"; sleep 1.2; run "sentinelctl events $C"; } >"$OUT/stall.txt"
waitst RUN 3000; sleep 0.5

# shot 6: wedge -> ESTOP arm_no_ack
{ run "faultinj wedge"; sleep 0.6; run "head -3 dev/sentinel"; run "sentinelctl status | grep -E '^(brake_line|escalations|arm_link):'"
  printf '$ grep ESCALATION sentinel.log\n'; grep -i escalat "$RUN/sentinel.log" | tail -2; } >"$OUT/wedge.txt"
"$BIN/faultinj" kill armsim --no-mark >/dev/null 2>&1; start armsim; sleep 0.8

# shot 7: reset, kill armsim -> SAFE_STOP latched
{ run "echo reset > dev/sentinel.ctl"; sleep 1.0; run "head -2 dev/sentinel"; } >"$OUT/reset.txt"
waitst RUN 3000; sleep 0.5
{ run "faultinj kill armsim"; sleep 0.6; run "head -3 dev/sentinel"; } >"$OUT/kill.txt"
start armsim; sleep 1.0
{ printf '# (armsim restarted: the stop stays latched)\n'; run "head -3 dev/sentinel"; } >>"$OUT/kill.txt"
echo reset >"$RUN/dev/sentinel.ctl"; waitst RUN 3000; sleep 0.5

# shot 8: hog, the same command as scenario 10 in the replayed recording
# (no SCHED_FIFO without root: normal priority on this host)
{ run "faultinj hog --threads 8 --prio 55 --for 1500"; sleep 0.2; run "sentinelctl status | grep -E '^(state|supervisor_loop_gap_max_ms):'"; } >"$OUT/hog.txt"
sleep 0.5

# shot 9: operator E-stop through the device shim
{ run "echo estop > dev/sentinel.ctl"; sleep 0.4; run "head -3 dev/sentinel"; } >"$OUT/estop.txt"
echo reset >"$RUN/dev/sentinel.ctl"; waitst RUN 3000
echo "captured: $(ls "$OUT")"
