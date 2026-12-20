#!/usr/bin/env bash
# Regenerate the dashboard screenshots in docs/media/ from the recorded sample,
# with headless Chrome and the dashboard's replay mode (every shot is labelled
# SIMULATED REPLAY on screen). Each shot holds the replay at a fixed offset, so
# the images are deterministic.
#
#   ./scripts/screenshots.sh            (needs google-chrome or chromium)
#   env: SAMPLE=host/viz/samples/host-scenarios-strict.jsonl.gz  OUT=docs/media
#        PORT=8397  CHROME=google-chrome
#
# Offsets into the sample (see: python3 host/viz/viz.py --replay-list SAMPLE):
#   dashboard / 720p  35.3 s  09 no-fly breach, HOLD at the vessel margin
#   run               31.0 s  09 approach, still RUN
#   degraded          34.2 s  09 inside the warn margin
#   hold              16.6 s  04 network stall during the vessel approach
#   safe_stop         23.5 s  07 controller crash (restarted controller, latched)
#   estop             26.3 s  08 joint-velocity runaway, ghost of the HOLD pose
set -euo pipefail
cd "$(dirname "$0")/.."
SAMPLE=${SAMPLE:-host/viz/samples/host-scenarios-strict.jsonl.gz}
OUT=${OUT:-docs/media}
PORT=${PORT:-8397}
CHROME=${CHROME:-$(command -v google-chrome || command -v chromium || command -v chromium-browser || true)}
[ -n "$CHROME" ] || { echo "screenshots.sh: no google-chrome/chromium found" >&2; exit 2; }
mkdir -p "$OUT"
TMP=$(mktemp -d)
VIZ_PID=
stop_viz() {
    if [ -n "$VIZ_PID" ]; then kill "$VIZ_PID" 2>/dev/null || true; wait "$VIZ_PID" 2>/dev/null || true; fi
    VIZ_PID=
}
trap 'stop_viz; rm -rf "$TMP"' EXIT

shot() { # shot OUTFILE OFFSET_S WIDTH HEIGHT [QUERY]
    local out=$1 at=$2 w=$3 h=$4 q=${5:-kiosk=1}
    python3 host/viz/viz.py --demo-replay "$SAMPLE" --replay-at "$at" --http-port "$PORT" \
        >"$TMP/viz.log" 2>&1 &
    VIZ_PID=$!
    for _ in $(seq 50); do
        python3 -c "import urllib.request,sys; urllib.request.urlopen('http://127.0.0.1:$PORT/api/state', timeout=1)" \
            2>/dev/null && break
        sleep 0.1
    done
    kill -0 "$VIZ_PID" 2>/dev/null || { echo "screenshots.sh: dashboard did not start:" >&2; cat "$TMP/viz.log" >&2; exit 1; }
    # (no --user-data-dir: with a fresh profile headless Chrome can hang)
    timeout 60 "$CHROME" --headless=new --no-sandbox --disable-gpu --hide-scrollbars \
        --window-size="$w,$h" --virtual-time-budget=4000 \
        --screenshot="$out" "http://127.0.0.1:$PORT/?$q" >/dev/null 2>&1 || true
    stop_viz
    [ -s "$out" ] || { echo "screenshots.sh: no image for $out" >&2; exit 1; }
    echo "   $out (${w}x$h, replay at $at s)"
}

echo "== screenshots from $SAMPLE"
shot "$OUT/dashboard.png" 35.3 1920 1080
shot "$OUT/dashboard-720p.png" 35.3 1280 720
shot "$OUT/state-run.png" 31.0 1920 1080
shot "$OUT/state-degraded.png" 34.2 1920 1080
shot "$OUT/state-hold.png" 16.6 1920 1080
shot "$OUT/state-safe_stop.png" 23.5 1920 1080
shot "$OUT/state-estop.png" 26.3 1920 1080
shot "$OUT/dashboard-light.png" 35.3 1920 1080 "kiosk=1&theme=light"

# The fault timeline (OpenUI), whole recording, at desktop and phone widths. Over
# DevTools: headless Chrome's --window-size can't go as narrow as a phone.
python3 host/viz/viz.py --demo-replay "$SAMPLE" --replay-at 35.3 --http-port "$PORT" >"$TMP/viz.log" 2>&1 &
VIZ_PID=$!
python3 - "$PORT" "$OUT" <<'EOF'
import os, sys, time, urllib.request
sys.path.insert(0, "scripts/video")
import cdp
port, out = sys.argv[1:]
url = "http://127.0.0.1:%s/timeline" % port
for attempt in range(50):
    try:
        urllib.request.urlopen(url, timeout=1).close()
        break
    except OSError:
        time.sleep(0.1)
else:
    raise SystemExit("screenshots.sh: the fault timeline did not start")
with cdp.Browser(tabs=1) as b:
    b.shoot_many([(url, os.path.join(out, "timeline.png"), 1440, 900),
                  (url, os.path.join(out, "timeline-mobile.png"), 390, 844)], settle=1.5)
EOF
stop_viz
echo "   $OUT/timeline.png, $OUT/timeline-mobile.png"
