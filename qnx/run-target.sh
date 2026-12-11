#!/bin/sh
# Start Sentinel-RT on the QNX target (POSIX sh; run as root so SCHED_FIFO,
# name_attach and resmgr_attach on /dev/sentinel are permitted).
#
#   ./run-target.sh [HOST_IP]   telemetry goes to HOST_IP:47000 (the dashboard
#                               host; QEMU user networking reaches the host as
#                               10.0.2.2) and to 127.0.0.1:47000
#   ./run-target.sh stop
set -eu
# ${0%/*} instead of $(dirname "$0"): dirname is a toybox command on QNX 8.0
# and may not be in a minimal image; the expansion is built into ksh.
case $0 in */*) cd "${0%/*}" ;; esac
BIN=./bin
export SENTINEL_RUN_DIR=${SENTINEL_RUN_DIR:-/tmp/sentinel-rt}
mkdir -p "$SENTINEL_RUN_DIR"

if [ "${1:-}" = stop ]; then
    for n in teleop armsim sentinel-dev sentinel; do "$BIN/faultinj" kill "$n" --term || true; done
    exit 0
fi
HOST=${1:-10.0.2.2}

"$BIN/sentinel" --telemetry "$HOST:47000" --telemetry 127.0.0.1:47000 \
    --events-csv "$SENTINEL_RUN_DIR/events.csv" >"$SENTINEL_RUN_DIR/sentinel.log" 2>&1 &
sleep 0.2 2>/dev/null || sleep 1 # fractional sleep only if the image's sleep takes it
"$BIN/armsim" >"$SENTINEL_RUN_DIR/armsim.log" 2>&1 &
"$BIN/sentinel-dev" >"$SENTINEL_RUN_DIR/sentinel-dev.log" 2>&1 &
"$BIN/teleop" --path figure8 >"$SENTINEL_RUN_DIR/teleop.log" 2>&1 &
"$BIN/sentinelctl" wait RUN 5000
echo
echo "cat /dev/sentinel                  # status"
echo "$BIN/faultinj stall 300            # network stall  -> HOLD"
echo "$BIN/faultinj hog --threads 2 --prio 55 --for 3000   # starve the controller -> ESTOP (no ack)"
echo "$BIN/faultinj wedge                # hung controller IPC thread -> ESTOP within 110 ms"
echo "slay armsim   (or $BIN/faultinj kill armsim)         # controller crash -> SAFE_STOP"
echo "echo reset > /dev/sentinel         # operator reset"
echo "echo estop > /dev/sentinel         # operator E-stop"
echo "./run-target.sh stop"
