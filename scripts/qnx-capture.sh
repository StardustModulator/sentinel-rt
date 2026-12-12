#!/bin/sh
# Capture, ON THE QNX 8.0 TARGET, every output the docs' TODO-QNX markers ask
# for, one named file per item, then pack them into a tarball.
#
#   ./qnx-capture.sh [OUTDIR]          run as root in the deploy directory
#                                      (scripts/qnx-deploy.sh does all of this)
#   env: SRT_HOST_IP   dashboard host for telemetry (default 10.0.2.2)
#        BENCH_N       stalls per benchmark run (default 500)
#        SKIP_SCENARIOS=1 / SKIP_BENCH=1   for a quick partial run
#        PORT          latbench UDP port (default 47100, see run-bench.sh)
#        SRT_PROFILE   scenario timing profile, strict (default) or ci; with ci
#                      the strict run is captured too (scenarios-strict.txt)
#        SRT_VM_LABEL  how the target runs, recorded in meta.txt and shown next
#                      to every number (e.g. "emulated QEMU, no KVM")
#
# Layout expected next to this script (what scripts/qnx-deploy.sh copies):
#   bin/  run-target.sh  run-bench.sh  scenarios/  minimal/{watchdog,heartbeat}
#
# POSIX sh only (QNX 8.0's default shell is ksh): no arrays, no [[ ]], no
# fractional sleep, no `local`. Every file starts with the command it ran
# ("$ ...") followed by its output, so it can be pasted into the docs as is.
# Exit codes go to MANIFEST. Nothing here is edited by hand afterwards:
# scripts/qnx-fill-docs.py reads the files as they are.
set -u
case $0 in */*) cd "${0%/*}" ;; esac   # no dirname: it is a toybox command on QNX
HERE=$(pwd)
BIN=$HERE/bin
STAMP=$(date -u +%Y%m%dT%H%M%SZ)
OUT=${1:-$HERE/capture-$STAMP}
HOST_IP=${SRT_HOST_IP:-10.0.2.2}
BENCH_N=${BENCH_N:-500}
PROFILE=${SRT_PROFILE:-strict}
VM_LABEL=${SRT_VM_LABEL:-}
export SRT_VM_LABEL=$VM_LABEL   # the sentinel reports it in its telemetry platform ("virt")
RUN_DIR=${SENTINEL_RUN_DIR:-/tmp/sentinel-rt}
LOG=$RUN_DIR/sentinel.log
export SENTINEL_RUN_DIR=$RUN_DIR

mkdir -p "$OUT" || exit 1
MANIFEST=$OUT/MANIFEST
: >"$MANIFEST"

say() { printf '== %s\n' "$*"; }
# cap NAME 'shell command'   append "$ command" + its output (stdout+stderr)
# to NAME.txt and record "NAME <exit>" in MANIFEST
cap() {
    _f=$OUT/$1.txt
    printf '$ %s\n' "$2" >>"$_f"
    ( eval "$2" ) >>"$_f" 2>&1
    _rc=$?
    printf '%s %s\n' "$1" "$_rc" >>"$MANIFEST"
    return 0
}
# log_mark / log_since NAME: append the sentinel log lines written since the mark
log_mark() { LOG_N=$(wc -l <"$LOG" 2>/dev/null || echo 0); LOG_N=$((LOG_N + 0)); }
log_since() {
    printf '$ tail %s   # lines written during this step\n' "$LOG" >>"$OUT/$1.txt"
    tail -n +$((LOG_N + 1)) "$LOG" >>"$OUT/$1.txt" 2>&1
}
sys_stop() { ./run-target.sh stop >/dev/null 2>&1; sleep 1; }
sys_start() {
    sys_stop
    ./run-target.sh "$HOST_IP" >"$OUT/.run-target.out" 2>&1
    sleep 2
}

[ "$(id -u)" = 0 ] || echo "qnx-capture: warning: not root; SCHED_FIFO and /dev/sentinel need root" >&2
[ -x "$BIN/sentinel" ] || { echo "qnx-capture: no $BIN/sentinel (deploy first)" >&2; exit 1; }

say "capture into $OUT"
{
    echo "captured_utc=$STAMP"
    echo "script=scripts/qnx-capture.sh"
    echo "uname_s=$(uname -s)"
    echo "uname_r=$(uname -r)"
    echo "uname_m=$(uname -m)"
    echo "bench_n=$BENCH_N"
    echo "host_ip=$HOST_IP"
    echo "profile=$PROFILE"
    echo "vm=$VM_LABEL"
} >"$OUT/meta.txt"
cap uname 'uname -a'
cap pidin-info 'pidin info'
[ "$(uname -s)" = QNX ] || echo "qnx-capture: warning: this is $(uname -s), not QNX; the files will say so" >&2

# ---- unit + integration tests ------------------------------------------------
say "tests"
sys_stop
for t in test_core test_ipc test_kin test_arm test_tel; do cap "$t" "./bin/$t"; done
cap test_integration './bin/test_integration ./bin'

# ---- codelab step 1: standalone watchdog + heartbeat -------------------------
if [ -x minimal/watchdog ] && [ -x minimal/heartbeat ]; then
    say "codelab minimal watchdog"
    printf '$ ./watchdog &\n$ ./heartbeat 300 100 200\n' >"$OUT/minimal.txt"
    ./minimal/watchdog >>"$OUT/minimal.txt" 2>&1 &
    WD=$!
    sleep 1
    ./minimal/heartbeat 300 100 200 >>"$OUT/minimal.txt" 2>&1
    echo "minimal $?" >>"$MANIFEST"
    sleep 1
    kill "$WD" 2>/dev/null
    wait "$WD" 2>/dev/null
else
    echo "qnx-capture: minimal/watchdog not deployed; skipping" >&2
fi

# ---- the running system ----------------------------------------------------
say "status"
sys_start
cat "$OUT/.run-target.out" >"$OUT/run-target.txt"
cap status './bin/sentinelctl status'

say "stall"
log_mark
cap stall './bin/faultinj stall 300'
sleep 1
log_since stall

say "hog (3 s at prio 55)"
sys_start
log_mark
cap hog './bin/faultinj hog --threads 2 --prio 55 --for 3000'
sleep 1
log_since hog
cap hog "./bin/sentinelctl status | grep -E '^(state|cause|brake_line|escalations|supervisor_loop_gap_max_ms|reaction_latency_us):'"

say "wedge"
sys_start
log_mark
cap wedge './bin/faultinj wedge'
sleep 1
log_since wedge
cap wedge "./bin/sentinelctl status | grep -E '^(state|cause|brake_line|escal)'"

say "/dev/sentinel"
sys_start
log_mark
cap devsentinel 'ls -l /dev/sentinel'
cap devsentinel 'cat /dev/sentinel'
cap devsentinel 'echo estop > /dev/sentinel'
cap devsentinel 'head -3 /dev/sentinel'
cap devsentinel './bin/faultinj kill armsim'
sleep 1
# refused while the controller is down (EBUSY); the refusal is the expected outcome
cap devsentinel 'echo reset > /dev/sentinel || echo "(write refused, exit status $?: expected, the controller is not reporting)"'
cap devsentinel 'head -3 /dev/sentinel'
log_since devsentinel

say "controller crash (slay armsim)"
sys_start
log_mark
# slay's exit status is the number of processes it slew (1 = success here)
if command -v slay >/dev/null 2>&1; then cap crash 'slay armsim; n=$?; echo "(slay: $n process slain)"; [ "$n" -ge 1 ]'; else cap crash './bin/faultinj kill armsim'; fi
sleep 1
log_since crash
cap crash "./bin/sentinelctl status | grep -E '^(state|cause|brake_line)'"
sys_stop

# ---- scenarios + benchmark -------------------------------------------------
if [ "${SKIP_SCENARIOS:-0}" != 1 ]; then
    say "scenarios ($PROFILE profile, a few minutes)"
    cap scenarios "./scenarios/run.sh --profile $PROFILE --bin ./bin --telemetry $HOST_IP:47000"
    sed -n '/== Summary/,$p' "$OUT/scenarios.txt" >"$OUT/scenarios-summary.txt"
    sys_stop
    if [ "$PROFILE" != strict ]; then
        say "scenarios (strict profile too, for reference)"
        cap scenarios-strict "./scenarios/run.sh --profile strict --bin ./bin"
        sed -n '/== Summary/,$p' "$OUT/scenarios-strict.txt" >"$OUT/scenarios-strict-summary.txt"
        sys_stop
    fi
fi
if [ "${SKIP_BENCH:-0}" != 1 ]; then
    say "benchmark N=$BENCH_N (quiet)"
    mkdir -p "$OUT/bench"
    cap bench "N=$BENCH_N OUTDIR=$OUT/bench ./run-bench.sh ./bin 2>/dev/null"
    say "benchmark N=$BENCH_N with HOG_THREADS=2 HOG_PRIO=45"
    cap bench-hog "N=$BENCH_N HOG_THREADS=2 HOG_PRIO=45 OUTDIR=$OUT/bench ./run-bench.sh ./bin 2>/dev/null"
fi

# ---- pack ------------------------------------------------------------------
rm -f "$OUT/.run-target.out"
D=${OUT%/*}; B=${OUT##*/}
if (cd "$D" && tar -cf "$B.tar" "$B"); then
    gzip -f "$D/$B.tar" 2>/dev/null && TARBALL=$D/$B.tar.gz || TARBALL=$D/$B.tar
    say "wrote $TARBALL"
fi
say "manifest (name exit-code):"
cat "$MANIFEST"
echo "CAPTURE_DIR=$OUT"
