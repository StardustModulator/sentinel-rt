#!/usr/bin/env bash
# One command for the whole QNX target run, from the build host:
#   build (make TARGET=qnx + the codelab's minimal example) -> deploy to the VM ->
#   run scripts/qnx-capture.sh there as root -> copy the results back ->
#   screenshot the dashboard fed live by the target.
#
#   source ~/qnx800/qnxsdp-env.sh          # qcc + mkqnximage on PATH
#   scripts/qnx-deploy.sh [TARGET_IP]
#   then: python3 scripts/qnx-fill-docs.py build/qnx-capture/latest
#
# env: QNX_TARGET_IP   target address (default: `mkqnximage --getip` in $QNX_VM_DIR)
#      QNX_VM_DIR      mkqnximage image dir (default ~/qnx-target/sentinel-vm)
#      QNX_USER        ssh user (default root; the capture needs root)
#      QNX_TARGET_DIR  install dir on the target (default /data/home/$QNX_USER/sentinel-rt)
#      SRT_HOST_IP     this host's address as the VM sees it, for telemetry
#                      (default: the source address of the route to the VM)
#      SSH_OPTS        extra ssh/scp options
#      BENCH_N         stalls per benchmark run (default 500)
#      SRT_PROFILE     scenario profile on the target: strict (default) or ci
#      SRT_VM_LABEL    how the target runs, shown next to every number in the docs
#                      (e.g. "emulated QEMU, no KVM" when /dev/kvm is missing)
#      NO_BUILD=1      deploy build/qnx/bin as it is
#      NO_DASHBOARD=1  no host dashboard / screenshot
#      VIZ_HTTP_PORT   host dashboard port (default 8080)
#
# Writes build/qnx-capture/<UTC stamp>/ (+ symlink build/qnx-capture/latest):
# everything the target wrote, plus build-qnx.log, qcc-version.txt,
# file-sentinel.txt, getip.txt, telemetry.jsonl (dashboard recording of the
# whole run) and dashboard-qnx-live.png. Nothing is published anywhere.
set -euo pipefail
cd "$(dirname "$0")/.."

QNX_USER=${QNX_USER:-root}
QNX_VM_DIR=${QNX_VM_DIR:-$HOME/qnx-target/sentinel-vm}
QNX_TARGET_DIR=${QNX_TARGET_DIR:-/data/home/$QNX_USER/sentinel-rt}
STAMP=$(date -u +%Y%m%dT%H%M%SZ)
OUT=build/qnx-capture/$STAMP
mkdir -p "$OUT"
log() { printf '\n== %s\n' "$*"; }

# ---- target address --------------------------------------------------------
IP=${1:-${QNX_TARGET_IP:-}}
if [ -z "$IP" ] && command -v mkqnximage >/dev/null && [ -d "$QNX_VM_DIR" ]; then
    GETIP=$(cd "$QNX_VM_DIR" && mkqnximage --getip)
    printf '$ mkqnximage --getip\n%s\n' "$GETIP" >"$OUT/getip.txt"
    IP=$(printf '%s\n' "$GETIP" | tail -1 | tr -d '[:space:]')
fi
[ -n "$IP" ] || { echo "usage: scripts/qnx-deploy.sh TARGET_IP (or set QNX_TARGET_IP / boot the VM in $QNX_VM_DIR)" >&2; exit 2; }
if [ -z "${SRT_HOST_IP:-}" ]; then
    SRT_HOST_IP=$(ip route get "$IP" 2>/dev/null | sed -n 's/.* src \([0-9.]*\).*/\1/p' | head -1)
    SRT_HOST_IP=${SRT_HOST_IP:-10.0.2.2}
fi
echo "target $QNX_USER@$IP:$QNX_TARGET_DIR, telemetry to $SRT_HOST_IP:47000, results in $OUT"

# ---- build -----------------------------------------------------------------
if [ "${NO_BUILD:-0}" != 1 ]; then
    command -v qcc >/dev/null || { echo "qcc not on PATH: source ~/qnx800/qnxsdp-env.sh first" >&2; exit 1; }
    log "make TARGET=qnx"
    qcc -V >"$OUT/qcc-version.txt" 2>&1 || true
    set +e
    {
        echo "\$ rm -rf build/qnx && make TARGET=qnx"
        rm -rf build/qnx
        make TARGET=qnx 2>&1
        rc=$?
        mkdir -p build/qnx/minimal
        for p in watchdog heartbeat; do
            echo "\$ qcc -Vgcc_ntox86_64 -Wall -Wextra -o build/qnx/minimal/$p docs/codelab/minimal/$p.c"
            qcc -Vgcc_ntox86_64 -Wall -Wextra -o "build/qnx/minimal/$p" "docs/codelab/minimal/$p.c" 2>&1 || rc=1
        done
        echo "exit status: $rc"
        exit $rc
    } | tee "$OUT/build-qnx.log"
    rc=${PIPESTATUS[0]}
    set -e
    [ "$rc" = 0 ] || { echo "QNX build failed (log: $OUT/build-qnx.log)." \
        "To get binaries while fixing warnings: make TARGET=qnx WERROR=" >&2; exit 1; }
fi
[ -x build/qnx/bin/sentinel ] || { echo "no build/qnx/bin/sentinel" >&2; exit 1; }
{ echo "\$ file build/qnx/bin/sentinel"; file build/qnx/bin/sentinel; } >"$OUT/file-sentinel.txt" 2>&1 || true

# ---- deploy ----------------------------------------------------------------
log "deploy"
# shellcheck disable=SC2086
SSH="ssh ${SSH_OPTS:-} $QNX_USER@$IP"
qnx/deploy.sh "$IP"
$SSH "mkdir -p $QNX_TARGET_DIR/minimal"
# shellcheck disable=SC2086
scp ${SSH_OPTS:-} scripts/qnx-capture.sh "$QNX_USER@$IP:$QNX_TARGET_DIR/"
if [ -x build/qnx/minimal/watchdog ]; then
    # shellcheck disable=SC2086
    scp ${SSH_OPTS:-} build/qnx/minimal/watchdog build/qnx/minimal/heartbeat "$QNX_USER@$IP:$QNX_TARGET_DIR/minimal/"
fi
$SSH "chmod +x $QNX_TARGET_DIR/qnx-capture.sh $QNX_TARGET_DIR/minimal/* 2>/dev/null; true"

# ---- host dashboard (records the whole run) ----------------------------------
VIZ_PID=
stop_viz() { if [ -n "$VIZ_PID" ]; then kill "$VIZ_PID" 2>/dev/null || true; wait "$VIZ_PID" 2>/dev/null || true; VIZ_PID=; fi; }
trap stop_viz EXIT
if [ "${NO_DASHBOARD:-0}" != 1 ]; then
    python3 host/viz/viz.py --bind 0.0.0.0 --udp-port 47000 --http-port "${VIZ_HTTP_PORT:-8080}" \
        --record "$OUT/telemetry.jsonl" >"$OUT/.viz.log" 2>&1 &
    VIZ_PID=$!
    echo "dashboard: http://127.0.0.1:${VIZ_HTTP_PORT:-8080}/?kiosk=1 (pid $VIZ_PID)"
fi

# ---- capture on the target ---------------------------------------------------
log "capture on the target (tests, faults, /dev/sentinel, scenarios, 2 x $((${BENCH_N:-500})) stalls; ~15 min)"
RDIR=$QNX_TARGET_DIR/capture
$SSH "rm -rf $RDIR $RDIR.tar $RDIR.tar.gz; cd $QNX_TARGET_DIR && SRT_HOST_IP=$SRT_HOST_IP BENCH_N=${BENCH_N:-500} SRT_PROFILE=${SRT_PROFILE:-strict} SRT_VM_LABEL='${SRT_VM_LABEL:-}' ./qnx-capture.sh $RDIR" \
    | tee "$OUT/.capture-console.txt" || echo "capture exited non-zero; fetching what it wrote" >&2

log "fetch results"
# shellcheck disable=SC2086
if scp ${SSH_OPTS:-} "$QNX_USER@$IP:$RDIR.tar.gz" "$OUT/.capture.tar.gz" 2>/dev/null; then
    tar -xzf "$OUT/.capture.tar.gz" -C "$OUT" --strip-components=1
else
    # shellcheck disable=SC2086
    scp ${SSH_OPTS:-} -r "$QNX_USER@$IP:$RDIR/." "$OUT/"
fi

# ---- the dashboard fed live by the target -------------------------------------
CHROME=$(command -v google-chrome || command -v chromium || command -v chromium-browser || true)
if [ -n "$VIZ_PID" ] && [ -n "$CHROME" ]; then
    log "screenshot of the live dashboard"
    $SSH "cd $QNX_TARGET_DIR && ./run-target.sh $SRT_HOST_IP >/dev/null 2>&1" || true
    sleep 4
    # (no --user-data-dir: with a fresh profile headless Chrome can hang)
    timeout 60 "$CHROME" --headless=new --no-sandbox --disable-gpu --hide-scrollbars --window-size=1920,1080 \
        --virtual-time-budget=4000 --screenshot="$OUT/dashboard-qnx-live.png" \
        "http://127.0.0.1:${VIZ_HTTP_PORT:-8080}/?kiosk=1" >/dev/null 2>&1 || true
    $SSH "cd $QNX_TARGET_DIR && ./run-target.sh stop >/dev/null 2>&1" || true
    [ -s "$OUT/dashboard-qnx-live.png" ] || echo "no dashboard screenshot (check $OUT/.viz.log)" >&2
fi
stop_viz
[ -s "$OUT/telemetry.jsonl" ] && gzip -f "$OUT/telemetry.jsonl"

ln -sfn "$STAMP" build/qnx-capture/latest
log "done: $OUT"
cat "$OUT/MANIFEST" 2>/dev/null | awk '$2 != 0 {print "  non-zero exit: " $0}'
grep -h '^uname_s=' "$OUT/meta.txt" 2>/dev/null || echo "  no meta.txt: the capture did not run" >&2
echo
echo "next: python3 scripts/qnx-fill-docs.py $OUT"
echo "      (optional notes it pastes next to the facts: $OUT/notes/portability.md, snags.md)"
