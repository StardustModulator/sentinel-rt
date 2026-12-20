#!/usr/bin/env bash
# Dashboard UI test in headless Chrome (skipped when no Chrome/Chromium).
#
# Runs the real page against two replays and checks the rendered DOM:
#   - a synthetic recording whose telemetry says QNX 8.0.0 / qnx-native
#     -> the platform strip says "QNX 8.0.0 native" and "QNX mechanisms";
#   - the shipped host recording -> "host: Linux shim", "shim-emulated", and
#     never "native": the page only says QNX when the telemetry does;
#   - both are marked SIMULATED REPLAY (data-mode="replay"), the scenario
#     caption and fault marker come from the marks, ?kiosk=1 sets kiosk mode.
set -uo pipefail
cd "$(dirname "$0")/.."
CHROME=${CHROME:-$(command -v google-chrome || command -v chromium || command -v chromium-browser || true)}
if [ -z "$CHROME" ]; then echo "test_viz_ui: SKIP (no google-chrome/chromium)"; exit 0; fi
PORT=${UI_TEST_PORT:-8398}
TMP=$(mktemp -d)
VIZ_PID=
stop_viz() {
    if [ -n "$VIZ_PID" ]; then kill "$VIZ_PID" 2>/dev/null; wait "$VIZ_PID" 2>/dev/null; fi
    VIZ_PID=
}
trap 'stop_viz; rm -rf "$TMP"' EXIT
FAILS=0
CHECKS=0

dom() { # dom RECORDING OFFSET QUERY [PAGE] -> $TMP/dom.html
    python3 host/viz/viz.py --demo-replay "$1" --replay-at "$2" --http-port "$PORT" >"$TMP/viz.log" 2>&1 &
    VIZ_PID=$!
    for _ in $(seq 50); do
        python3 -c "import urllib.request; urllib.request.urlopen('http://127.0.0.1:$PORT/api/state', timeout=1)" 2>/dev/null && break
        sleep 0.1
    done
    if ! kill -0 "$VIZ_PID" 2>/dev/null; then echo "test_viz_ui: dashboard did not start"; cat "$TMP/viz.log"; exit 1; fi
    timeout 60 "$CHROME" --headless=new --no-sandbox --disable-gpu --window-size=1920,1080 \
        --virtual-time-budget=3000 --dump-dom "http://127.0.0.1:$PORT/${4:-}?$3" >"$TMP/dom.html" 2>/dev/null
    stop_viz
}
has() { # has DESCRIPTION REGEX
    CHECKS=$((CHECKS + 1))
    if grep -qE -- "$2" "$TMP/dom.html"; then return 0; fi
    echo "  FAIL: $1 (no match for /$2/)"; FAILS=$((FAILS + 1))
}
hasnt() {
    CHECKS=$((CHECKS + 1))
    if ! grep -qE -- "$2" "$TMP/dom.html"; then return 0; fi
    echo "  FAIL: $1 (unexpected match for /$2/)"; FAILS=$((FAILS + 1))
}

# 1) telemetry that says QNX
python3 - "$TMP/qnx.jsonl" <<'EOF'
import json, sys
plat = {"os": "QNX", "release": "8.0.0", "machine": "x86_64", "ipc": "qnx-native",
        "sched": "SCHED_FIFO", "prio": 63, "timers": 4}
base = {"type": "state", "state": "RUN", "demand": "RUN", "latched": "RUN", "cause": "none",
        "q": [0, 0.6, -1.8], "qd": [0, 0, 0], "base": [0, 0, 0], "shoulder": [0, 0, 0.3],
        "elbow": [0.28, 0, 0.5], "tip": [0.4, 0, 0.22], "arm_mode": "RUN",
        "teleop_age_ms": 2, "ctrl_age_ms": 0.5, "rules": {}, "events": 0,
        "nofly": {"enabled": True, "c": [0.45, 0, 0.1], "r": 0.04, "hold": 0.06, "warn": 0.09, "dist": 0.12},
        "limits": {"q_min": [-2.5, -0.3, -2.5], "q_max": [2.5, 1.8, 0]},
        "arm": {"overruns": 0, "jitter_max_us": 3, "ticks": 100},
        "cmd": {"brake": False, "outstanding": False, "rtt_us": 40, "ack_timeout_ms": 10,
                "keepalive_ms": 100, "escalations": 0},
        "platform": plat, "ipc": {"msgs": 5, "pulses": 900, "hb_pulses": 800, "timer_pulses": 90,
                                  "deadline_pulses": 1, "ack_pulses": 3, "cmd_pulses": 3},
        "dev": {"kind": "resmgr", "age_ms": 20}, "profile": {"name": "strict", "ack_bound_us": 2000},
        "scenario": {"id": "01-network-stall", "title": "Network stall", "caption": "UI test caption", "t0": 50.0}}
with open(sys.argv[1], "w") as f:
    for i in range(10):
        f.write(json.dumps(dict(base, seq=i, t=50.0 + 0.02 * i)) + "\n")
        if i == 2:
            f.write(json.dumps({"type": "mark", "id": 1, "t": 50.05, "kind": "fault", "text": "stall 300"}) + "\n")
EOF
dom "$TMP/qnx.jsonl" 10 "kiosk=1"
has "replay mode on <html>" '<html[^>]*data-mode="replay"'
has "kiosk mode on <html>" '<html[^>]*data-kiosk="1"'
has "QNX platform from telemetry" 'id="ev-plat"[^>]*>QNX 8\.0\.0 native<'
has "QNX platform kind" 'id="ev-plat" data-kind="qnx"|data-kind="qnx"[^>]*id="ev-plat"'
has "QNX mechanisms label" '>QNX mechanisms<'
has "SCHED_FIFO from telemetry" 'SCHED_FIFO prio 63'
has "resmgr tag" '/dev/sentinel resmgr'
has "scenario caption from telemetry" 'id="narr-cap"[^>]*>UI test caption<'
has "fault marker" 'id="nf-what"[^>]*>stall 300<'
has "bound verdict" 'strict bound|no reactions yet'

# 1b) the same recording, with the operator's label for how the target is hosted
sed 's/"timers": 4/"timers": 4, "virt": "emulated QEMU, no KVM"/' "$TMP/qnx.jsonl" >"$TMP/qnx-virt.jsonl"
dom "$TMP/qnx-virt.jsonl" 10 "kiosk=1"
has "emulated label from telemetry" 'id="ev-plat"[^>]*>QNX 8\.0\.0 · emulated QEMU, no KVM<'
hasnt "no 'native' once the label says how it is hosted" 'id="ev-plat"[^>]*>[^<]*native'

# 2) the shipped host recording
dom host/viz/samples/host-scenarios-strict.jsonl.gz 35.3 ""
has "replay mode on <html>" '<html[^>]*data-mode="replay"'
hasnt "no kiosk without ?kiosk=1" '<html[^>]*data-kiosk="1"'
has "host platform from telemetry" 'id="ev-plat"[^>]*>host: Linux shim<'
has "shim label" '>shim-emulated<'
hasnt "never claims QNX on the host" 'QNX [0-9.]+ native|QNX mechanisms'
has "replay file named on screen" 'host-scenarios-strict\.jsonl\.gz'
has "hold state shown" 'id="hero-state"[^>]*>Hold<'
has "bound verdict pass" 'data-v="pass"'
has "timeline fault flags" 'class="tl-fault-flag"'

# 3) after the last scenario: no fault narrated; the runner's teardown kills
#    are listed as housekeeping, not as injected faults
dom host/viz/samples/host-scenarios-strict.jsonl.gz 44.1 "kiosk=1"
has "between scenarios" 'id="narr-id"[^>]*>between scenarios<'
has "fault box hidden" 'id="narr-fault"[^>]*hidden'
has "teardown listed as housekeeping" 'faultinj \(no scenario\)'
hasnt "teardown not called a fault" 'fault injected</td><td colspan="3">kill sentinel'

# 4) the fault timeline, drawn by the OpenUI bundle from the whole recording
dom host/viz/samples/host-scenarios-strict.jsonl.gz 35.3 "" timeline
has "timeline is marked as a replay" '<html[^>]*data-mode="replay"'
has "timeline state lane" 'class="ft-seg" data-state="HOLD"'
has "timeline fault rows" 'data-kind="fault"'
has "timeline cause from the event" 'teleop link silent \(teleop_stale\)'
has "timeline platform from telemetry" 'Linux host shim, not QNX'
hasnt "timeline drawn without errors" 'ft-alert'

# 5) a telemetry gap is shown as stale, and its lost event as unknown
python3 - "$TMP/gap.jsonl" <<'EOF'
import json, sys
with open(sys.argv[1], "w") as f:
    for seq, t, state in ((1, 1.0, "RUN"), (2, 1.02, "RUN"), (3, 4.02, "HOLD"), (4, 4.04, "HOLD")):
        f.write(json.dumps({"type": "state", "seq": seq, "t": t, "state": state}) + "\n")
EOF
dom "$TMP/gap.jsonl" 0 "" timeline
has "stale span in the lane" 'class="ft-seg" data-state="STALE"'
has "stale row" 'No telemetry for 3\.00 s'
has "unknown cause" 'Unknown: the sampled state changed'

if [ "$FAILS" = 0 ]; then echo "test_viz_ui: $CHECKS checks, 0 failures"; exit 0; fi
echo "test_viz_ui: $CHECKS checks, $FAILS failures"
exit 1
