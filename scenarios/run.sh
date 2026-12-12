#!/bin/sh
# Sentinel-RT scenario runner: the same scripts on the Linux host and on the
# QNX 8.0 target (POSIX sh; QNX's ksh runs it unchanged).
#
#   scenarios/run.sh [options] [SCENARIO ...]      (default: all)
#     --profile strict|ci   timing profile (default: $SRT_PROFILE or strict)
#     --bin DIR             binaries (host: build/host/bin; QNX: ./bin)
#     --list                list scenarios with their expectations and bounds
#     --attach              use an already running system (don't start one)
#     --telemetry H:P       sentinel telemetry destination (default none)
#     --events-csv PATH     sentinel event log
#     --pause S             pause between scenarios (recording), default 0
#     --keep                leave the system running at the end (Ctrl-C to stop)
#   SCENARIO is a file name in scenarios/ with or without ".sh", or its number
#   ("01"), or "all".
#
# Each scenario file defines `scenario()` using the helpers below and states
# its expected state sequence and pass/fail bound in its header, plus a
# one-line CAPTION in plain words. The runner announces each scenario (id,
# title, caption, profile and its reaction-latency bound) to the sentinel with
# `sentinelctl scenario`, which forwards it in its telemetry for the dashboard;
# `step "..."` updates the caption, and faultinj marks every injection.
# Annotations are informational: the sentinel's rules never see them. The runner
# starts sentinel, armsim, sentinel-dev and teleop, runs the scenarios in
# order (each one starts from RUN and must leave the system in RUN), and
# prints a summary. Exit status 0 only if every scenario passed.
set -u
# "$@" is written ${1+"$@"} below: under set -u, QNX 8.0's ksh treats an empty
# "$@" as unset ("@: parameter not set"); found on the first QNX run.

case $0 in */*) HERE=${0%/*} ;; *) HERE=. ;; esac   # no dirname (toybox on QNX)
HERE=$(cd "$HERE" && pwd)
ROOT=$(cd "$HERE/.." && pwd)
PROFILE=${SRT_PROFILE:-strict}
BIN=
ATTACH=0
LIST=0
TEL=none
EVENTS_CSV=
PAUSE=${PAUSE:-0}
KEEP=0
SEL=

while [ $# -gt 0 ]; do
    case "$1" in
    --profile) PROFILE=$2; shift 2 ;;
    --bin) BIN=$2; shift 2 ;;
    --attach) ATTACH=1; shift ;;
    --list) LIST=1; shift ;;
    --telemetry) TEL=$2; shift 2 ;;
    --events-csv) EVENTS_CSV=$2; shift 2 ;;
    --pause) PAUSE=$2; shift 2 ;;
    --keep) KEEP=1; shift ;;
    -h|--help) sed -n '2,/^set -u/p' "$0" | sed '$d'; exit 0 ;;
    -*) echo "run.sh: unknown option $1" >&2; exit 2 ;;
    *) SEL="$SEL $1"; shift ;;
    esac
done

[ -f "$HERE/profiles/$PROFILE.env" ] || { echo "run.sh: no profile '$PROFILE'" >&2; exit 2; }
. "$HERE/profiles/$PROFILE.env"

# ---- platform ---------------------------------------------------------------
OS=$(uname -s)
if [ "$OS" = QNX ]; then
    [ -n "$BIN" ] || { [ -d "$ROOT/bin" ] && BIN=$ROOT/bin || BIN=./bin; }
    # QNX defaults: controller heartbeat 5/25 ms, ack deadline 10 ms
    CTRL_WARN_MS=5; CTRL_STOP_MS=25; ACK_MS=10
    DEV_STATUS=/dev/sentinel; DEV_CTL=/dev/sentinel
else
    [ -n "$BIN" ] || BIN=$ROOT/build/host/bin
    # Linux host has no SCHED_FIFO without root: relaxed controller deadlines
    CTRL_WARN_MS=20; CTRL_STOP_MS=150; ACK_MS=20
fi
TELEOP_WARN_MS=25; TELEOP_HOLD_MS=50; TELEOP_STOP_MS=1000; KEEPALIVE_MS=100
RT=0
[ "$(id -u 2>/dev/null || echo 1)" = 0 ] && RT=1   # root: SCHED_FIFO priorities apply
# QNX 8.0's getconf knows NPROCESSORS_ONLN but not the _-prefixed name (found
# on the first QNX run: the CPU hog storm used 2 threads on a 4-CPU target).
NCPU=$(getconf _NPROCESSORS_ONLN 2>/dev/null || getconf NPROCESSORS_ONLN 2>/dev/null || echo 2)
SENTINEL_ARGS="--ctrl-warn-ms $CTRL_WARN_MS --ctrl-stop-ms $CTRL_STOP_MS --ack-timeout-ms $ACK_MS --keepalive-ms $KEEPALIVE_MS"
export TELEOP_WARN_MS TELEOP_HOLD_MS TELEOP_STOP_MS CTRL_WARN_MS CTRL_STOP_MS ACK_MS KEEPALIVE_MS RT NCPU

ALL=$(cd "$HERE" && ls [0-9][0-9]-*.sh 2>/dev/null)
resolve() { # name -> file
    for f in $ALL; do
        case "$f" in "$1"|"$1.sh"|"$1"-*) echo "$f"; return 0 ;; esac
    done
    return 1
}
LIST_FILES=
if [ -z "$SEL" ] || [ "$SEL" = " all" ] || [ "$SEL" = " demo" ]; then
    LIST_FILES=$ALL
else
    for s in $SEL; do
        f=$(resolve "$s") || { echo "run.sh: no scenario '$s'" >&2; exit 2; }
        LIST_FILES="$LIST_FILES $f"
    done
fi

if [ "$LIST" = 1 ]; then
    for f in $LIST_FILES; do
        printf '%s\n' "$f"
        sed -n -e 's/^# TITLE:/   title: /p' -e 's/^# EXPECT:/   expect:/p' \
            -e 's/^# BOUND:/   bound: /p' "$HERE/$f"
    done
    exit 0
fi

for b in sentinel armsim teleop faultinj sentinelctl sentinel-dev; do
    [ -x "$BIN/$b" ] || { echo "run.sh: missing $BIN/$b (run make first)" >&2; exit 2; }
done

# ---- output helpers ---------------------------------------------------------
if [ -t 1 ]; then B=$(printf '\033[1m'); N=$(printf '\033[0m'); else B=; N=; fi
say() { printf '%s\n' "$*"; }
note() { printf '   %s\n' "$*"; }

# ---- system ------------------------------------------------------------------
if [ "$ATTACH" = 0 ]; then
    SENTINEL_NS=${SENTINEL_NS:-scn$$}
    SENTINEL_RUN_DIR=${SENTINEL_RUN_DIR:-/tmp/sentinel-rt-$SENTINEL_NS}
    export SENTINEL_NS SENTINEL_RUN_DIR
fi
RUN=${SENTINEL_RUN_DIR:-/tmp/sentinel-rt-${SENTINEL_NS:-main}}
mkdir -p "$RUN"
if [ "$OS" != QNX ]; then
    DEV_STATUS=$RUN/dev/sentinel; DEV_CTL=$RUN/dev/sentinel.ctl
fi

PIDS=
start_proc() { # start_proc NAME ARGS...
    _n=$1; shift
    "$BIN/$_n" ${1+"$@"} >>"$RUN/$_n.log" 2>&1 &
    PIDS="$PIDS $!"
}
alive() { # alive NAME: its pid file names a live process
    [ -f "$RUN/$1.pid" ] && kill -0 "$(cat "$RUN/$1.pid")" 2>/dev/null
}
cleanup() {
    if [ "$ATTACH" = 0 ]; then
        for n in teleop armsim sentinel-dev sentinel; do
            "$BIN/faultinj" kill "$n" --term --wait-ms 1000 --no-mark >/dev/null 2>&1
        done
        for p in $PIDS; do kill "$p" 2>/dev/null; done
        wait 2>/dev/null
        [ "${SRT_KEEP_RUN_DIR:-0}" = 1 ] || rm -rf "$RUN"
    fi
}
trap cleanup EXIT
trap 'exit 130' INT TERM

start_system() {
    _tel="--telemetry $TEL"
    _csv=
    [ -n "$EVENTS_CSV" ] && _csv="--events-csv $EVENTS_CSV"
    # shellcheck disable=SC2086
    start_proc sentinel $_tel $_csv $SENTINEL_ARGS
    "$BIN/sentinelctl" wait HOLD 3000 >/dev/null || { say "sentinel did not start"; return 1; }
    start_proc armsim
    start_proc sentinel-dev
    start_proc teleop --path figure8
    "$BIN/sentinelctl" wait RUN $((5000 * SRT_WAIT_SCALE)) >/dev/null
}

# ---- scenario DSL -----------------------------------------------------------
# Every helper is a no-op once the scenario has failed, so scenario bodies are
# straight-line code. SCN_RC: 0 ok, 1 fail, 3 inconclusive (host stall).
SCN_RC=0; CURSOR=0; T0=0; SCN_WHY=
fail_scn() { [ "$SCN_RC" = 0 ] && SCN_RC=${2:-1}; SCN_WHY=$1; note "${B}FAIL${N}: $1"; }

# need_state STATE [MS]: precondition / plain wait
need_state() {
    [ "$SCN_RC" = 0 ] || return 0
    _o=$("$BIN/sentinelctl" wait "$1" $((${2:-3000} * SRT_WAIT_SCALE)) 2>&1) || fail_scn "$_o"
}
# mark: the time reference (t0) and event cursor for the next expect
mark() {
    [ "$SCN_RC" = 0 ] || return 0
    _m=$("$BIN/sentinelctl" mark) || { fail_scn "sentinel unreachable"; return 0; }
    CURSOR=${_m% *}; T0=${_m#* }
}
# inject FAULTINJ-ARGS...: fault injection (faultinj)
inject() {
    [ "$SCN_RC" = 0 ] || return 0
    note "\$ faultinj $*"
    "$BIN/faultinj" ${1+"$@"} >/dev/null 2>>"$RUN/faultinj.log" || fail_scn "faultinj $* failed"
}
# expect "SEQ" WITHIN_MS [sentinelctl expect options]: assert the transitions
expect() {
    [ "$SCN_RC" = 0 ] || return 0
    _seq=$1; _within=$(($2 * SRT_WAIT_SCALE)); shift 2
    _out=$("$BIN/sentinelctl" expect "$_seq" --since "$CURSOR" --t0 "$T0" --within "$_within" ${1+"$@"})
    _rc=$?
    printf '%s\n' "$_out" | grep -v '^cursor ' | sed 's/^/ /'
    if [ $_rc = 0 ]; then
        CURSOR=$(printf '%s\n' "$_out" | sed -n 's/^cursor //p')
    elif [ $_rc = 3 ]; then
        fail_scn "inconclusive: host stalled during '$_seq'" 3
    else
        fail_scn "expected '$_seq'"
    fi
}
# settle STATE [QUIET_MS] [opts]: nothing but allowed noise, and end in STATE
settle() {
    [ "$SCN_RC" = 0 ] || return 0
    _st=$1; _q=${2:-300}; [ $# -ge 2 ] && shift 2 || shift 1
    _out=$("$BIN/sentinelctl" expect "" --since "$CURSOR" --t0 "$T0" \
        --quiet-for $((_q * SRT_WAIT_SCALE)) --final "$_st" ${1+"$@"})
    _rc=$?
    if [ $_rc = 0 ]; then
        CURSOR=$(printf '%s\n' "$_out" | sed -n 's/^cursor //p')
        note "settled in $_st"
    else
        printf '%s\n' "$_out" | sed 's/^/ /'
        [ $_rc = 3 ] && fail_scn "inconclusive: host stalled while settling" 3 || fail_scn "did not settle in $_st"
    fi
}
# step "TEXT": narrate (stdout) and update the dashboard caption
step() {
    [ "$SCN_RC" = 0 ] || return 0
    note "-- $*"
    "$BIN/sentinelctl" step "$*" >/dev/null 2>&1 || :
}
# operator estop|reset|hold: write the command to /dev/sentinel (QNX) or its
# host stand-in. reset retries until accepted (e.g. until a restarted
# controller heartbeats), for at most 3 s.
operator() {
    [ "$SCN_RC" = 0 ] || return 0
    note "\$ echo $1 > /dev/sentinel"
    "$BIN/sentinelctl" step "Operator: echo $1 > /dev/sentinel" >/dev/null 2>&1 || :
    if [ "$1" != reset ]; then
        echo "$1" >"$DEV_CTL" 2>/dev/null || "$BIN/sentinelctl" "$1" >/dev/null
        return 0
    fi
    _i=0
    while [ $_i -lt $((30 * SRT_WAIT_SCALE)) ]; do
        echo reset >"$DEV_CTL" 2>/dev/null
        sleep 0.1
        "$BIN/sentinelctl" status 2>/dev/null | grep -q '^latched: RUN' && return 0
        _i=$((_i + 1))
    done
    fail_scn "RESET never accepted"
}
# restart_armsim: start a fresh controller (after a crash or a kill)
restart_armsim() {
    [ "$SCN_RC" = 0 ] || return 0
    alive armsim && "$BIN/faultinj" kill armsim --no-mark >/dev/null 2>&1
    note "restart armsim"
    start_proc armsim
}
show_status() { # show_status KEY... : print lines of the status (cat /dev/sentinel)
    [ "$SCN_RC" = 0 ] || return 0
    _st=$("$BIN/sentinelctl" status 2>/dev/null)
    for _k in ${1+"$@"}; do
        printf '%s\n' "$_st" | grep "^$_k:" | sed 's/^/      /'
    done
}

# Bring the system back to RUN after a failed scenario.
recover() {
    "$BIN/faultinj" clear >/dev/null 2>&1
    if ! alive teleop; then start_proc teleop --path figure8; else "$BIN/faultinj" path figure8 --no-mark >/dev/null 2>&1; fi
    if ! alive armsim || [ "$SCN_RC" != 0 ]; then
        "$BIN/faultinj" kill armsim --no-mark >/dev/null 2>&1
        start_proc armsim
    fi
    _i=0
    while [ $_i -lt 60 ]; do
        "$BIN/sentinelctl" reset >/dev/null 2>&1 && "$BIN/sentinelctl" wait RUN 2000 >/dev/null 2>&1 && return 0
        _i=$((_i + 1))
        sleep 0.1
    done
    return 1
}

# ---- run ----------------------------------------------------------------------
say ""
say "${B}== Sentinel-RT scenarios on $OS, profile $PROFILE${N} (bin $BIN)"
note "deadlines: teleop $TELEOP_WARN_MS/$TELEOP_HOLD_MS/$TELEOP_STOP_MS ms, controller $CTRL_WARN_MS/$CTRL_STOP_MS ms, ack $ACK_MS ms, keepalive $KEEPALIVE_MS ms; RT priorities: $([ $RT = 1 ] && echo yes || echo 'no (not root)')"
note "tolerance: detect +$SRT_TOL_DETECT_MS ms, ack <= $SRT_TOL_ACK_US us, query rtt <= $SRT_TOL_RTT_MS ms, noise $([ "$SRT_ALLOW_NOISE" = 1 ] && echo tolerated || echo 'not tolerated'), retry on host stall: $([ "$SRT_RETRY_STALLED" = 1 ] && echo yes || echo no)"
if [ "$ATTACH" = 0 ]; then
    start_system || { say "system did not reach RUN"; exit 1; }
    note "system up (namespace $SENTINEL_NS); status: cat $DEV_STATUS"
fi

SUMMARY=
NPASS=0; NFAIL=0; NRETRY=0; IDX=0
for f in $LIST_FILES; do
    IDX=$((IDX + 1))
    name=${f%.sh}
    title=$(sed -n 's/^# TITLE: //p' "$HERE/$f")
    caption=$(sed -n 's/^# CAPTION: //p' "$HERE/$f")
    attempt=1
    while :; do
        say ""
        say "${B}== $name: $title${N}$([ $attempt -gt 1 ] && echo " (retry after host stall)")"
        sed -n 's/^# EXPECT: /   expect: /p; s/^# BOUND: /   bound:  /p' "$HERE/$f"
        SCN_RC=0; SCN_WHY=; CURSOR=0; T0=0
        "$BIN/sentinelctl" scenario "$name" "$title" "$caption" --profile "$PROFILE" \
            --bound-us "$SRT_TOL_ACK_US" >/dev/null 2>&1 || :
        unset -f scenario 2>/dev/null
        . "$HERE/$f"
        need_state RUN 3000
        mark
        scenario
        # every scenario must leave the system healthy for the next one
        if [ "$SCN_RC" = 0 ]; then need_state RUN 5000; fi
        if [ "$SCN_RC" = 3 ] && [ "$SRT_RETRY_STALLED" = 1 ] && [ $attempt = 1 ]; then
            recover
            attempt=2
            NRETRY=$((NRETRY + 1))
            continue
        fi
        break
    done
    "$BIN/sentinelctl" scenario --end >/dev/null 2>&1 || :
    if [ "$SCN_RC" = 0 ]; then
        res=PASS; NPASS=$((NPASS + 1)); [ $attempt -gt 1 ] && res="PASS (retried)"
    else
        res=FAIL; [ "$SCN_RC" = 3 ] && res=INCONCLUSIVE; NFAIL=$((NFAIL + 1))
        recover || note "could not recover the system to RUN"
    fi
    SUMMARY="$SUMMARY$(printf '   %-30s %s' "$name" "$res")
"
    [ "$PAUSE" != 0 ] && sleep "$PAUSE"
done

say ""
say "${B}== Summary: $NPASS passed, $NFAIL failed, $NRETRY retried (profile $PROFILE)${N}"
printf '%s' "$SUMMARY"
"$BIN/sentinelctl" status 2>/dev/null | grep -E '^(reaction_latency_us|escalations|arm_overruns|arm_jitter_max_us|supervisor_loop_gap_max_ms):' | sed 's/^/   /'

if [ "$KEEP" = 1 ]; then
    say ""
    say "${B}== Still running (Ctrl-C to stop)${N}"
    while :; do sleep 1; done   # short sleeps: sh runs the TERM trap only between commands
fi
[ "$NFAIL" = 0 ]
