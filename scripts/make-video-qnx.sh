#!/usr/bin/env bash
# Rebuild the silent demo video in QNX mode: shots 4-9 from the recorded live run on the QNX 8.0 VM
# (docs/media/video/qnx-live/), shot 10 from the QNX + Linux latency CSVs, shot 11 from the QNX scenario
# results. Needs only python3, ffmpeg and google-chrome (no VM, no QNX install).
#
#   ./scripts/make-video-qnx.sh            env: WORK=/tmp/srtfin/video/work-qnx  JOBS=8
#
# HONESTY: the QNX VM is emulated (QEMU, no KVM). The dashboard flag in shots 4-9 reads "REPLAY OF A
# RECORDED QNX RUN" and the platform strip reads "QNX <release> · emulated QEMU, no KVM"; nothing is
# shown as live that is not. To re-capture the QNX run itself, see scripts/video/capture-qnx-live.sh.
# (scripts/make-video.sh builds the older all-Linux-host stand-in cut and would overwrite this one.)
set -euo pipefail
cd "$(dirname "$0")/.."
WORK=${WORK:-/tmp/srtfin/video/work-qnx}
JOBS=${JOBS:-8}
for t in python3 ffmpeg ffprobe; do
    command -v "$t" >/dev/null || { echo "make-video-qnx.sh: $t not found" >&2; exit 2; }
done
python3 scripts/video/build_video.py --work "$WORK" --qnx-live docs/media/video/qnx-live \
    --qnx-run docs/qnx-run --bench docs/media/video/bench-host --jobs "$JOBS"
ffprobe -v error -show_entries stream=codec_name,width,height,pix_fmt,r_frame_rate -show_entries format=duration,size \
    -of default=nw=1 docs/media/video/sentinel-rt-demo-silent.mp4
