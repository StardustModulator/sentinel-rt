#!/usr/bin/env bash
# Record shots 4-9 of the demo video LIVE on the QNX target (a QEMU VM reached by ssh):
# the real terminal output of every command shown, and the whole run's telemetry
# (the dashboard's input) recorded by viz.py --record. build_video.py --qnx renders the
# video from these files; nothing in them is synthesised.
#
#   SRT_VM_LABEL="emulated QEMU, no KVM" scripts/video/capture-qnx-live.sh OUTDIR
#   env: QNX_SSH         ssh destination (default qnxvm)
#        QNX_TARGET_DIR  deploy dir on the target (default /data/home/root/sentinel-rt)
#        SRT_HOST_IP     this host as the target sees it (default 10.0.2.2, QEMU user net)
#        VIZ_HTTP_PORT   (default 18082)
#        HOG_THREADS     CPU hog threads (default: the target's CPU count)
#
# Writes OUTDIR/: shot5.txt ... shot9.txt (one "$ command" + output per block, '# ' lines
# are notes), marks.txt ("shot index target_seconds command": the target's own clock at the
# moment each command was issued), qnx-live-run.jsonl.gz (the telemetry), meta.txt, run-target.txt.
# Needs the deployed build (scripts/qnx-deploy.sh) and a running VM; as root on the target.
set -uo pipefail
cd "$(dirname "$0")/../.."
OUT=${1:?usage: capture-qnx-live.sh OUTDIR}
SSH=${QNX_SSH:-qnxvm}
DIR=${QNX_TARGET_DIR:-/data/home/root/sentinel-rt}
HOST_IP=${SRT_HOST_IP:-10.0.2.2}
LABEL=${SRT_VM_LABEL:?set SRT_VM_LABEL, e.g. "emulated QEMU, no KVM" (shown on the dashboard)}
PORT=${VIZ_HTTP_PORT:-18082}
mkdir -p "$OUT"; : >"$OUT/marks.txt"
RUNDIR=/tmp/sentinel-rt
# S CMD: run CMD on the target in the deploy dir, bin/ on PATH (ssh -n: no stdin, so
# background processes started by CMD cannot hold the session open)
# One multiplexed ssh connection: a fresh login per command costs the emulated target enough CPU
# to make the controller's heartbeat late for ~100 ms (a DEGRADED blip on the dashboard).
CTL=/tmp/srt-video-ssh-$$
S() { ssh -n -o ConnectTimeout=20 -o ControlMaster=auto -o ControlPath=$CTL -o ControlPersist=600 "$SSH" "cd $DIR && export PATH=$DIR/bin:\$PATH SENTINEL_RUN_DIR=$RUNDIR SRT_VM_LABEL='$LABEL' && $1" 2>&1; }
# armsim restarts are housekeeping and are not shown
armsim_restart() { S "faultinj kill armsim --no-mark >/dev/null 2>&1; (armsim >>$RUNDIR/armsim.log 2>&1 &) ; sleep 1" >/dev/null; }
wait_run() { S "sentinelctl wait RUN 6000" >/dev/null; }
VIZ_PID=
cleanup() {
    [ -n "$VIZ_PID" ] && { kill "$VIZ_PID" 2>/dev/null; wait "$VIZ_PID" 2>/dev/null; }
    S "./run-target.sh stop" >/dev/null 2>&1
    ssh -O exit -o ControlPath=$CTL "$SSH" >/dev/null 2>&1
}
trap cleanup EXIT

S "./run-target.sh stop" >/dev/null; sleep 2
S true; S true; sleep 1   # open the shared connection before recording
python3 host/viz/viz.py --bind 0.0.0.0 --udp-port 47000 --http-port "$PORT" --record "$OUT/qnx-live-run.jsonl" >"$OUT/.viz.log" 2>&1 &
VIZ_PID=$!
sleep 1
S "./run-target.sh $HOST_IP" >"$OUT/run-target.txt" || { echo "target did not start" >&2; exit 1; }
{
    echo "captured_utc=$(date -u +%Y%m%dT%H%M%SZ)"
    echo "vm=$LABEL"
    echo "uname=$(S 'uname -a')"
    echo "host_kvm=$([ -e /dev/kvm ] && echo yes || echo no)"
} >"$OUT/meta.txt"
sleep 12     # shot 4: the system running, arm following the teleop path (played 1:1)

# step SHOT INDEX COMMAND [display-command]: stamp the target clock, run, record "$ cmd" + output
step() {
    local shot=$1 idx=$2 cmd=$3 shown=${4:-$3} o t
    o=$(S "sentinelctl mark | sed 's/^/MARK /'; $cmd")
    t=$(printf '%s\n' "$o" | sed -n 's/^MARK [0-9]* \([0-9]*\).*/\1/p' | head -1)
    printf '%s %s %s %s\n' "$shot" "$idx" "$(awk "BEGIN{printf \"%.6f\", ${t:-0}/1e9}")" "$shown" >>"$OUT/marks.txt"
    { printf '$ %s\n' "$shown"; printf '%s\n' "$o" | grep -v '^MARK '; } >>"$OUT/shot$shot.txt"
}
note() { printf '# %s\n' "$2" >>"$OUT/shot$1.txt"; }
for n in 5 6 7 8 9; do : >"$OUT/shot$n.txt"; done

# shot 5: the device, then a 300 ms network stall -> DEGRADED, HOLD, RUN
step 5 0 "cat /dev/sentinel"; sleep 4
C=$(S "sentinelctl mark" | awk '{print $1}')
step 5 1 "faultinj stall 300"; sleep 2
step 5 2 "sentinelctl events $C"
wait_run; sleep 3

# shot 6: wedged controller -> ESTOP arm_no_ack, brake line, escalation
step 6 0 "faultinj wedge"; sleep 0.6
step 6 1 "head -3 /dev/sentinel"
step 6 2 "sentinelctl status | grep -E '^(brake_line|escalations|arm_link):'"
step 6 3 "grep ESCALATION $RUNDIR/sentinel.log | tail -2"
sleep 2; armsim_restart; sleep 1

# shot 7: operator reset, then the controller is killed -> SAFE_STOP, latched across the restart
step 7 0 "echo reset > /dev/sentinel"; sleep 1.2
step 7 1 "head -2 /dev/sentinel"
wait_run; sleep 3
step 7 2 "slay armsim"; sleep 0.8
step 7 3 "head -3 /dev/sentinel"
S "(armsim >>$RUNDIR/armsim.log 2>&1 &); sleep 1.5" >/dev/null
note 7 "(armsim restarted: the stop stays latched)"
step 7 4 "head -3 /dev/sentinel"
S "echo reset > /dev/sentinel" >/dev/null; wait_run; sleep 3

# shot 8: CPU hog at SCHED_FIFO 55 on every CPU -> controller starved, sentinel on time
NT=${HOG_THREADS:-$(S "getconf NPROCESSORS_ONLN" | tr -d '[:space:]')}
step 8 0 "faultinj hog --threads $NT --prio 55 --for 1500"; sleep 3.5
step 8 1 "sentinelctl status | grep -E '^(state|supervisor_loop_gap_max_ms):'"
armsim_restart; S "echo reset > /dev/sentinel" >/dev/null; wait_run; sleep 3

# shot 9: operator E-stop from any shell
step 9 0 "echo estop > /dev/sentinel"; sleep 0.6
step 9 1 "head -3 /dev/sentinel"
sleep 3; S "echo reset > /dev/sentinel" >/dev/null; wait_run; sleep 4

kill "$VIZ_PID" 2>/dev/null; wait "$VIZ_PID" 2>/dev/null; VIZ_PID=
gzip -f "$OUT/qnx-live-run.jsonl"
echo "captured: $(ls "$OUT" | tr '\n' ' ')"
