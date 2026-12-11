#!/usr/bin/env bash
# Build the silent demo video docs/media/video/sentinel-rt-demo-silent.mp4
# (1920x1080, 30 fps, H.264, no audio) end to end, following docs/video/SCRIPT.md.
#
#   ./scripts/make-video.sh
#   env: WORK=/tmp/srtfin/video/work  JOBS=8  BENCH=1 (0: reuse WORK/bench)
#        REPO_URL="github.com/StardustModulator/sentinel-rt"  (end card text)
#
# HONESTY: there is no QNX footage in this cut. Every dashboard shot is a replay
# of host/viz/samples/host-scenarios-strict.jsonl.gz (a Linux-host recording)
# and is labelled "Linux host replay - QNX re-record pending"; terminal cards
# and the benchmark are real runs of the Linux host build made by this script,
# labelled "Linux host". See docs/media/video/README.md for swapping in the
# QNX recordings shot by shot.
#
# Needs: gcc, python3, ffmpeg, google-chrome (or chromium). Takes ~15-25 min
# (benchmark ~2 min, ~1500 dashboard frames over JOBS private headless Chromes, ffmpeg).
set -euo pipefail
cd "$(dirname "$0")/.."
WORK=${WORK:-/tmp/srtfin/video/work}
JOBS=${JOBS:-8}
BENCH=${BENCH:-1}
BIN=$WORK/bin
mkdir -p "$WORK" "$BIN"
start=$(date +%s)

for t in gcc python3 ffmpeg ffprobe; do
    command -v "$t" >/dev/null || { echo "make-video.sh: $t not found" >&2; exit 2; }
done

echo "== 1. host build (gcc, same sources and flags as 'make') -> $BIN"
F="-std=c11 -O2 -Wall -pthread -D_GNU_SOURCE -Isrc/common -Isrc/sentinel -Isrc/armsim -Isrc/teleop"
LIB="src/common/srt_util.c src/common/arm_model.c src/common/sipc_linux.c src/sentinel/sentinel_core.c src/sentinel/ctl_client.c"
# shellcheck disable=SC2086
{
gcc $F -o "$BIN/sentinel" src/sentinel/sentinel_main.c src/sentinel/telemetry.c $LIB -lm
gcc $F -o "$BIN/sentinelctl" src/sentinel/sentinelctl.c $LIB -lm
gcc $F -o "$BIN/armsim" src/armsim/armsim.c src/armsim/arm_dyn.c $LIB -lm
gcc $F -o "$BIN/teleop" src/teleop/teleop.c src/teleop/trajectory.c $LIB -lm
gcc $F -o "$BIN/faultinj" src/faultinj/faultinj.c $LIB -lm
gcc $F -o "$BIN/sentinel-dev" src/resmgr/devshim_linux.c $LIB -lm
gcc $F -o "$BIN/latbench" bench/latbench.c $LIB -lm
}

echo "== 2. benchmark on this Linux host (N=200, idle and with 2 CPU hogs)"
if [ "$BENCH" = 1 ] || [ ! -s "$WORK/bench/latency-linux_hog2_45.csv" ]; then
    mkdir -p "$WORK/bench"
    # bench() LOG ENV...: up to 3 tries, 5 min each (a run can stall if the sentinel's
    # escalation kills armsim under load); a private telemetry port avoids clashes
    bench() {
        _log=$1; shift
        for _try in 1 2 3; do
            env "$@" PORT=$((47300 + RANDOM % 500)) N=200 OUTDIR="$WORK/bench" \
                timeout 300 sh bench/run-bench.sh "$BIN" >"$WORK/bench/$_log" 2>&1 && return 0
            echo "   bench $_log: try $_try failed, retrying"
        done
        return 1
    }
    bench idle.txt HOG_THREADS=0
    bench hog.txt HOG_THREADS=2 HOG_PRIO=45
    echo "Linux host, no RT (not root: no SCHED_FIFO), $(uname -r) $(uname -m), $(date +%Y-%m-%d): N=200 bench/run-bench.sh, and N=200 HOG_THREADS=2 HOG_PRIO=45 (hogs at normal priority on this host)" \
        >"$WORK/bench/META"
fi
grep -A3 "metric" "$WORK/bench/idle.txt" "$WORK/bench/hog.txt" | sed 's/^/   /' || true

echo "== 3. scenarios (strict profile) for the checklist card"
timeout 300 scenarios/run.sh --profile strict --bin "$BIN" >"$WORK/scenarios.txt" 2>&1 || true
SUMMARY=$(sed -n 's/.*== Summary: \(.*\) (profile \(.*\)).*/\1 (\2 profile)/p' "$WORK/scenarios.txt" | tail -1)
SUMMARY="${SUMMARY:-scenario run failed} on $(date +%Y-%m-%d)"
echo "   $SUMMARY"

echo "== 4. terminal transcripts from the running host system"
rm -rf "$WORK/term"
timeout 120 scripts/video/capture-host-terminal.sh "$BIN" "$WORK/term" >/dev/null 2>&1
ls "$WORK/term"

echo "== 5. cards, dashboard replay frames, segments, final encode"
python3 scripts/video/build_video.py --work "$WORK" --term "$WORK/term" --bench "$WORK/bench" \
    --scenarios-summary "$SUMMARY" --jobs "$JOBS"
mkdir -p docs/media/video/bench-host
cp "$WORK/bench/latency-linux.csv" "$WORK/bench/latency-linux_hog2_45.csv" "$WORK/bench/META" docs/media/video/bench-host/

ffprobe -v error -show_entries stream=codec_name,width,height,pix_fmt,r_frame_rate -show_entries format=duration,size \
    -of default=nw=1 docs/media/video/sentinel-rt-demo-silent.mp4
echo "== done in $(( $(date +%s) - start )) s"
