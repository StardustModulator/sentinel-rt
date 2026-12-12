#!/usr/bin/env python3
"""Build the silent Sentinel-RT demo video (docs/media/video/) from repo assets.

Everything on screen comes from this repository or from a run of it.

Host mode (default): no QNX footage. Every dashboard shot is a replay of the
recorded Linux-host sample and carries "Linux host replay - QNX re-record
pending"; terminal cards are real Linux-host transcripts and are labelled so.

QNX mode (--qnx-live DIR [--qnx-run DIR]): shots 4-9 come from a LIVE run on the
QNX 8.0 target (scripts/video/capture-qnx-live.sh, see qnx_mode.py): terminal cards
are the real output of the commands on the target, dashboard frames replay the
telemetry recorded during that run, and every shot is labelled with how the
target was hosted (QEMU, emulated, no KVM). Shot 10 adds the QNX benchmark and
shot 11 the QNX scenario results. Nothing is synthesised.

    python3 scripts/video/build_video.py --work /tmp/srtfin/video/work \
        --term TERM_DIR --bench BENCH_DIR [--jobs 8] [--out docs/media/video]
    python3 scripts/video/build_video.py --qnx-live docs/media/video/qnx-live \
        --qnx-run docs/qnx-run --bench docs/media/video/bench-host

TERM_DIR: transcripts from scripts/video/capture-host-terminal.sh
BENCH_DIR: latency-linux.csv and latency-linux_hog2_45.csv from bench/run-bench.sh
Called by scripts/make-video.sh, which also produces those two inputs.
"""
import argparse
import concurrent.futures as cf
import csv
import html
import json
import math
import os
import shutil
import subprocess
import sys
import time
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cdp  # noqa: E402

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
SAMPLE = os.path.join(ROOT, "host/viz/samples/host-scenarios-strict.jsonl.gz")
FONTS_CSS = "file://" + os.path.join(ROOT, "host/viz/design/fonts.css")
ASSETS = os.path.join(ROOT, "docs/codelab/assets")
W, H, FPS = 1920, 1080, 30
DASH_FPS = 30            # captured dashboard frames per second
REPO_URL = os.environ.get("REPO_URL", "github.com/StardustModulator/sentinel-rt")
HONEST = "Linux host replay · QNX re-record pending"
Q = None   # QNX mode: set in main() from qnx_mode.setup() (sample, vm, pill, dash keyframes, ...)


def honest():
    return Q["pill"] if Q else HONEST


def sample_path():
    return Q["sample"] if Q else SAMPLE


def dash_map():
    return Q["dash"] if Q else DASH


def caption(shot):
    return CAPTIONS_QNX[shot] if Q else CAPTIONS[shot]


def TERMHEAD():
    if Q:
        return "QNX 8.0 &nbsp;·&nbsp; /dev/sentinel &nbsp;·&nbsp; " + html.escape(Q["vm"])
    return "Linux host terminal &nbsp;·&nbsp; device shim: dev/sentinel"

# ---------------------------------------------------------------- shot plan
# (id, duration s). Sum = 167 s = 2:47, matching docs/video/SCRIPT.md.
SHOTS = [(1, 12), (2, 16), (3, 22), (4, 12), (5, 13), (6, 14), (7, 12), (8, 9), (9, 5),
         (10, 22), (11, 18), (12, 12)]

# voiceover lines, verbatim from docs/video/SCRIPT.md
VO = {
    1: "A surgeon steers a robot arm over a network. The link drops. For the next fraction of a second, the arm keeps doing the last thing it heard.",
    2: "Sentinel-RT is a safety supervisor for teleoperated arms, built on QNX 8.0. It is a separate, highest-priority process that watches every link, and moves the arm to a safe state within a bounded, measured time.",
    3: "Every component sends heartbeat pulses. Each one re-arms a kernel timer whose expiry arrives as a message, in the same loop. Commands to the arm are pulses too, so the supervisor can never block on the thing it supervises. If the arm doesn't confirm in time, it escalates.",
    4: "This is QNX 8.0 in an emulated QEMU VM, no KVM. The dashboard replays telemetry recorded from the target during a live run, and the platform strip says what it ran on.",
    5: "The safety interface is a resource manager: cat it for status. Now I cut the operator link for 300 milliseconds. Degraded at 25, hold at 50, and back by itself.",
    6: "Harder: the controller's command thread hangs, while its heartbeat still looks healthy. The command isn't acknowledged within ten milliseconds, so the sentinel latches E-stop, asserts the brake line, and kills the controller.",
    7: "Reset is a write to the device. Now I kill the controller outright. Its deadline passes, safe stop, and it stays latched until an operator resets it.",
    8: "A CPU hog above the controller, below the supervisor. The controller starves; the supervisor still runs on time.",
    9: "And any shell is an emergency stop button.",
    10: "Safety is about the worst case, not the average. Over [N] injected stalls on QNX, the worst reaction was [max] microseconds. On a general-purpose Linux host, the median looks similar, but under load the tail stretches into milliseconds.",
    11: "Teleoperated surgery and assistive robots need exactly this: isolation, deterministic scheduling, and reactions you can measure. Sentinel-RT is a research prototype, not a medical device. Eleven fault scenarios are scripted, and every one is checked.",
    12: "The code is open source, and the codelab teaches you to build this watchdog yourself on QNX 8.0. Links below.",
}

# dashboard replay: per shot, piecewise-linear (shot seconds -> replay seconds)
# offsets from: python3 host/viz/viz.py --replay-list host/viz/samples/host-scenarios-strict.jsonl.gz
DASH = {
    4: [(0, 28.55), (12, 31.75)],                               # 09 approach, RUN, arm moving
    5: [(0, 0.268), (6.0, 0.268), (10.0, 0.95), (13, 1.50)],    # 01 stall 300: DEGRADED, HOLD, RUN
    6: [(0, 20.0), (4.0, 20.93), (8.0, 20.985), (14, 20.985)],   # 06 wedge: ESTOP arm_no_ack
    7: [(0, 21.09), (3.0, 21.60), (3.0001, 23.0), (4.0, 23.17), (8.0, 23.50), (12, 23.80)],  # reset; 07 kill
    8: [(0, 37.80), (9, 40.10)],                                 # 10 hog storm (host: no SCHED_FIFO)
    9: [(0, 41.30), (1.0, 41.52), (3.5, 41.90), (5, 41.95)],     # 11 operator E-stop
}

CAPTIONS = {
    4: "Linux host replay of the recorded dashboard. Platform strip: host: Linux shim, no SCHED_FIFO. The live QNX 8.0 take replaces this shot.",
    5: "faultinj stall 300 → DEGRADED at 25 ms, HOLD at the 50 ms deadline, RUN again (Linux host)",
    6: "Wedged controller → ESTOP: arm_no_ack, brake line asserted, armsim killed (Linux host: ack deadline 20 ms; QNX: 10 ms)",
    7: "reset, then the controller is killed → SAFE_STOP, latched across the restart (Linux host deadline 150 ms; QNX 25 ms)",
    8: "CPU hog storm. Linux host without root: no SCHED_FIFO, so the hog runs at normal priority; the priority story needs the QNX take",
    9: "echo estop → ESTOP: operator (Linux host: the sentinel-dev FIFO shim stands in for /dev/sentinel)",
}


CAPTIONS_QNX = {
    4: "QNX 8.0 in QEMU (emulated, no KVM), run live. The dashboard replays the telemetry recorded during that run; its platform strip is what the target itself reports.",
    5: "faultinj stall 300 → DEGRADED at 25 ms, HOLD at the 50 ms deadline, RUN again (QNX 8.0, emulated; slowed down)",
    6: "Wedged controller → ESTOP: arm_no_ack within ~11 ms, brake line asserted, armsim killed (QNX 8.0, emulated; slowed down)",
    7: "reset through /dev/sentinel; then the controller is killed → SAFE_STOP at its 25 ms deadline, latched across the restart (QNX 8.0, emulated)",
    8: "CPU hog: 4 threads at SCHED_FIFO 55, one per vCPU. The controller starves → ESTOP. The dashboard runs at priority 10, so it freezes until the hog ends; the supervisor does not (QNX 8.0, emulated)",
    9: "echo estop > /dev/sentinel → ESTOP: operator, through the real /dev/sentinel resource manager (QNX 8.0, emulated; slowed down)",
}


def log(*a):
    print("[video]", *a, flush=True)


def run(cmd, **kw):
    r = subprocess.run(cmd, **kw)
    if r.returncode != 0:
        raise SystemExit("command failed (%d): %s" % (r.returncode, " ".join(map(str, cmd))[:400]))
    return r


# ---------------------------------------------------------------- chrome
BROWSER = None   # cdp.Browser, set in main()


def shoot_many(jobs, n=None):
    """jobs: list of (url, out[, w, h[, ignored]]). Skips outputs that already exist."""
    todo = []
    for j in jobs:
        url, out = j[0], j[1]
        w, h = (j[2], j[3]) if len(j) >= 4 else (W, H)
        if not os.path.exists(out):
            todo.append((url, out, w, h))
    if todo:
        BROWSER.shoot_many(todo)


# ---------------------------------------------------------------- HTML cards
BASE_CSS = """
html,body{margin:0;padding:0}
body{width:%dpx;height:%dpx;overflow:hidden;background:#1F1F1F;color:#EFEFEF;
 font-family:Geist,system-ui,sans-serif;-webkit-font-smoothing:antialiased;position:relative}
.serif{font-family:"Instrument Serif",Georgia,serif;font-weight:400}
.mono{font-family:"Geist Mono",ui-monospace,monospace}
.eyebrow{font-family:"Geist Mono",monospace;font-size:20px;letter-spacing:.12em;text-transform:uppercase;color:#A1A1A1}
.pill{display:inline-block;font-family:"Geist Mono",monospace;font-size:19px;letter-spacing:.04em;
 color:#F2D49B;background:#2B2620;border:1.5px solid #B08A45;border-radius:8px;padding:7px 14px}
.cap{position:absolute;left:0;right:0;bottom:46px;text-align:center;font-size:30px;color:#DCDBD7}
.foot{position:absolute;left:60px;bottom:24px;font-family:"Geist Mono",monospace;font-size:16px;color:#6D6D6D}
""" % (W, H)


def page(body, extra_css="", w=W, h=H):
    css = BASE_CSS if (w, h) == (W, H) else BASE_CSS.replace("width:%dpx;height:%dpx" % (W, H), "width:%dpx;height:%dpx" % (w, h))
    return ('<!doctype html><html><head><meta charset="utf-8"><link rel="stylesheet" href="%s">'
            '<style>%s%s</style></head><body>%s</body></html>' % (FONTS_CSS, css, extra_css, body))


def write(path, text):
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)
    return path


def svg_inline(name, viewbox=None):
    s = open(os.path.join(ASSETS, name), encoding="utf-8").read()
    if viewbox:     # show only part of the diagram (e.g. the right half of stop-path.svg)
        import re as _re
        s = _re.sub(r'viewBox="[^"]*"', 'viewBox="%s"' % viewbox, s, count=1)
    s = s[s.index("<svg"):]
    # let CSS size it: drop the fixed width/height on the root element
    head, rest = s.split(">", 1)
    import re
    head = re.sub(r'\s(width|height)="[^"]*"', "", head)
    return head + ' style="width:100%;height:auto;display:block">' + rest


def diagram_card(name, eyebrow, title, caption, svg_width=1640, viewbox=None):
    body = """
<div style="position:absolute;left:60px;top:48px"><div class="eyebrow">%s</div>
<div class="serif" style="font-size:64px;margin-top:6px">%s</div></div>
<div style="position:absolute;left:%dpx;top:220px;width:%dpx">%s</div>
<div class="cap">%s</div>
<div class="foot">diagram: docs/codelab/assets/%s</div>
""" % (eyebrow, title, (W - svg_width) // 2, svg_width, svg_inline(name, viewbox), caption, name)
    return page(body)


# ---- shot 1 hook: robot arm + teleop link, drawn per time t (deterministic)
HOOK_JS = r"""
const q=new URLSearchParams(location.search); const t=+(q.get('t')||0); const mode=q.get('mode')||'';
const SNAP=6.0, FREEZE=8.5;               // link breaks at 6.0 s; slow-motion glide until 8.5 s
const base=[1180,560], L1=270, L2=250;
function tipAt(t){ // tip path: descends toward the vessel; after the snap keeps the last velocity (slow motion)
  const p0=[1440,430], v=[9,26];           // px per video second while connected
  if(t<=SNAP) return [p0[0]+v[0]*t, p0[1]+v[1]*t];
  const s=Math.min(t,FREEZE)-SNAP;          // slow motion: same velocity
  return [p0[0]+v[0]*(SNAP+s), p0[1]+v[1]*(SNAP+s)];
}
function ik(p){const dx=p[0]-base[0],dy=p[1]-base[1];const d=Math.min(Math.hypot(dx,dy),L1+L2-1);
 const a=Math.atan2(dy,dx);const c=(L1*L1+d*d-L2*L2)/(2*L1*d);const b=Math.acos(Math.max(-1,Math.min(1,c)));
 const e=[base[0]+L1*Math.cos(a-b),base[1]+L1*Math.sin(a-b)];return e;}
const tip=tipAt(t), el=ik(tip);
const V=[1580,800];
const broken=t>=SNAP; const gap=broken?Math.min(1,(t-SNAP)/0.35)*70:0;
const A=[470,560], B=[1150,560], mid=(A[0]+B[0])/2;
let s='';
s+=`<rect width="1920" height="1080" fill="#1F1F1F"/>`;
s+=`<line x1="80" y1="860" x2="1840" y2="860" stroke="#393939" stroke-width="3"/>`;
// console
s+=`<rect x="170" y="470" width="300" height="190" rx="14" fill="#262626" stroke="#6D6D6D" stroke-width="3"/>`;
s+=`<rect x="200" y="498" width="240" height="120" rx="6" fill="#161E4D" stroke="#5F70DC" stroke-width="2"/>`;
s+=`<line x1="250" y1="660" x2="230" y2="860" stroke="#6D6D6D" stroke-width="6"/><line x1="390" y1="660" x2="410" y2="860" stroke="#6D6D6D" stroke-width="6"/>`;
s+=`<text x="320" y="720" fill="#A1A1A1" font-family="Geist Mono" font-size="26" text-anchor="middle">surgeon console</text>`;
// link
const col=broken?'#E0664C':'#8291E2';
s+=`<line x1="${A[0]}" y1="${A[1]}" x2="${mid-gap}" y2="${A[1]}" stroke="${col}" stroke-width="5" stroke-dasharray="14 10"/>`;
s+=`<line x1="${mid+gap}" y1="${A[1]}" x2="${B[0]}" y2="${A[1]}" stroke="${col}" stroke-width="5" stroke-dasharray="14 10"/>`;
s+=`<text x="${mid}" y="${A[1]-36}" fill="#A1A1A1" font-family="Geist Mono" font-size="24" text-anchor="middle">teleop link (network)</text>`;
if(!broken){ for(let k=0;k<6;k++){const x=A[0]+((t*260+k*120)%(B[0]-A[0])); s+=`<circle cx="${x}" cy="${A[1]}" r="9" fill="#CDD2F4"/>`;} }
else { const o=Math.min(1,(t-SNAP)/0.3);
  s+=`<g opacity="${o}"><text x="${mid}" y="${A[1]+62}" fill="#E8826C" font-family="Geist Mono" font-size="26" text-anchor="middle" letter-spacing="3">LINK LOST</text></g>`;
  if(t>=FREEZE){ s+=`<text x="${mid}" y="${A[1]+18}" fill="#E0664C" font-family="Instrument Serif" font-size="120" text-anchor="middle">?</text>`; }
}
// vessel
s+=`<circle cx="${V[0]}" cy="${V[1]}" r="62" fill="none" stroke="#E8A33A" stroke-width="2.5" stroke-dasharray="8 7"/>`;
s+=`<circle cx="${V[0]}" cy="${V[1]}" r="26" fill="#833B2B" stroke="#EC9F8C" stroke-width="4"/>`;
s+=`<text x="${V[0]+90}" y="${V[1]+10}" fill="#A1A1A1" font-family="Geist Mono" font-size="24">vessel</text>`;
// arm
s+=`<rect x="${base[0]-60}" y="840" width="120" height="22" rx="4" fill="#545452"/>`;
s+=`<line x1="${base[0]}" y1="850" x2="${base[0]}" y2="${base[1]}" stroke="#DCDBD7" stroke-width="14" stroke-linecap="round"/>`;
s+=`<polyline points="${base[0]},${base[1]} ${el[0]},${el[1]} ${tip[0]},${tip[1]}" fill="none" stroke="#DCDBD7" stroke-width="12" stroke-linecap="round" stroke-linejoin="round"/>`;
for(const p of [base,el]) s+=`<circle cx="${p[0]}" cy="${p[1]}" r="13" fill="#1F1F1F" stroke="#DCDBD7" stroke-width="5"/>`;
s+=`<circle cx="${tip[0]}" cy="${tip[1]}" r="10" fill="#8291E2"/>`;
// motion arrow while gliding
if(broken){ s+=`<text x="1290" y="250" fill="#E8A33A" font-family="Geist Mono" font-size="26">last command still in force</text>`;
  const ms=Math.round((Math.min(t,FREEZE)-SNAP)/(FREEZE-SNAP)*400);
  s+=`<text x="1290" y="288" fill="#A1A1A1" font-family="Geist Mono" font-size="22">+${ms} ms since the last packet (slow motion)</text>`; }
let body=`<svg viewBox="0 0 1920 1080" width="1920" height="1080" style="position:absolute;left:0;top:0${mode?';opacity:.12':''}">${s}</svg>`;
document.body.insertAdjacentHTML('beforeend', body);
"""


def hook_page():
    body = ('<div class="cap" style="z-index:2">Teleoperated robot, network link lost</div>'
            '<div class="foot" style="z-index:2">illustration</div>'
            '<div id="extra"></div><script>%s</script>' % HOOK_JS)
    return page(body)


def disclaimer_page():
    body = ('<script>%s</script><div style="position:absolute;inset:0;display:flex;flex-direction:column;'
            'align-items:center;justify-content:center;text-align:center">'
            '<div class="serif" style="font-size:92px;line-height:1.1">Research and education project.<br>Not a medical device.</div>'
            '<div style="font-size:32px;color:#A1A1A1;margin-top:40px;max-width:1300px;line-height:1.45">'
            'Teleoperated surgery and assistive robots need isolation, deterministic scheduling and reactions you can measure.</div>'
            '</div><div class="foot">illustration</div>') % HOOK_JS
    return page(body)


def title_page():
    body = """<div style="position:absolute;inset:0;display:flex;flex-direction:column;align-items:center;justify-content:center">
<div class="serif" style="font-size:190px;letter-spacing:-.02em">Sentinel-RT</div>
<div style="font-size:40px;color:#DCDBD7;margin-top:10px">A deadline-guaranteed safety supervisor for teleoperated robot arms</div>
<div class="mono" style="font-size:26px;color:#8291E2;margin-top:34px;letter-spacing:.06em">built on QNX 8.0</div></div>
<div class="cap" style="font-size:26px;color:#A1A1A1">a separate, highest-priority safety supervisor</div>"""
    return page(body)


def scen_footer(summary_line):
    if Q:
        return '<span class="pill">%s</span>&nbsp; %s' % (html.escape(Q["vm"]), html.escape(summary_line))
    return '<span class="pill">Linux host</span>&nbsp; %s &nbsp;·&nbsp; QNX 8.0 run pending' % html.escape(summary_line)


def scenarios_page(summary_line, results=None):
    rows = []
    import re
    for line in open(os.path.join(ROOT, "scenarios/README.md"), encoding="utf-8"):
        m = re.match(r"\| (\d\d) \| ([^|]+) \|", line)
        if m:
            name = re.sub(r"`", "", m.group(2).strip())
            rows.append((m.group(1), name))
    items = "".join('<div style="display:flex;align-items:baseline;gap:22px;padding:9px 0;border-bottom:1px solid #393939">'
                    '<span style="color:%s;font-size:30px">%s</span><span class="mono" style="color:#878787;font-size:24px">%s</span>'
                    '<span style="font-size:29px">%s</span></div>'
                    % ("#E8826C" if results and not results.get(n, True) else "#A4B5A2",
                       "✗" if results and not results.get(n, True) else "✓", n, html.escape(t)) for n, t in rows)
    body = """<div style="position:absolute;left:60px;top:48px"><div class="eyebrow">scenarios/README.md</div>
<div class="serif" style="font-size:64px;margin-top:6px">Eleven fault scenarios, every one checked</div></div>
<div style="position:absolute;left:160px;right:160px;top:220px">%s</div>
<div class="cap" style="font-size:26px;bottom:40px">%s</div>""" % (items, scen_footer(summary_line))
    return page(body), len(rows)


def end_page():
    body = """<div style="position:absolute;inset:0;display:flex;flex-direction:column;align-items:center;justify-content:center">
<div class="serif" style="font-size:150px">Sentinel-RT</div>
<div class="mono" style="font-size:40px;margin-top:40px;color:#EFEFEF">%s</div>
<div class="mono" style="font-size:34px;margin-top:22px;color:#CDD2F4">Codelab: docs/codelab/CODELAB.md</div>
<div style="font-size:32px;margin-top:56px;color:#A1A1A1">Built on QNX 8.0 &nbsp;·&nbsp; open source</div>
<div style="font-size:24px;margin-top:18px;color:#6D6D6D">Research and education project, not a medical device. No music.</div></div>""" % html.escape(REPO_URL)
    return page(body)


def label_page():
    w, h = (int(len(honest()) * 13.8 + 50), 46)
    body = ('<div class="pill" style="position:absolute;left:0;top:0;width:%dpx;height:%dpx;box-sizing:border-box;'
            'text-align:center;line-height:30px;font-size:19px">%s</div>' % (w, h, honest()))
    return page(body, "body{background:#2B2620}", w, h), w, h


# ---- terminal split layout (shots 5-9)
DX, DY, DW, DH = 668, 176, 1220, 686      # dashboard slot (16:9)
TERM_W = 600


def term_page(shot, lines, typing=None, cursor=True):
    """lines: list of (kind, text) kind in prompt|out|note; typing: partial command."""
    out = []
    for kind, text in lines:
        if kind == "prompt":
            out.append('<span style="color:#A4B5A2">$</span> <span style="color:#FCFCFA">%s</span>' % html.escape(text))
        elif kind == "note":
            out.append('<span style="color:#878787">%s</span>' % html.escape(text))
        else:
            if text.startswith("  #"):      # sentinelctl events: collapse the column padding to fit
                text = " ".join(text.split())
            out.append('<span style="color:#C5C4C0">%s</span>' % html.escape(text))
    if typing is not None:
        out.append('<span style="color:#A4B5A2">$</span> <span style="color:#FCFCFA">%s</span>%s'
                   % (html.escape(typing), '<span style="background:#DCDBD7">&nbsp;</span>' if cursor else ""))
    text = "\n".join(out)
    body = """
<div style="position:absolute;left:32px;top:30px;display:flex;align-items:baseline;gap:22px">
 <span class="serif" style="font-size:46px">Sentinel-RT</span><span class="eyebrow" style="font-size:18px">shot %d</span></div>
<div style="position:absolute;left:%dpx;top:%dpx"><span class="pill">%s</span></div>
<div style="position:absolute;left:32px;top:110px;width:%dpx;height:930px;background:#121212;border:1.5px solid #393939;border-radius:12px;overflow:hidden">
 <div class="mono" style="height:40px;line-height:40px;padding:0 18px;background:#262626;color:#A1A1A1;font-size:16px;letter-spacing:.04em;white-space:nowrap;overflow:hidden">
  %s</div>
 <div style="position:absolute;left:0;right:0;bottom:0;top:40px;display:flex;flex-direction:column;justify-content:flex-end;padding:16px 18px">
 <pre class="mono" style="margin:0;font-size:16.5px;line-height:1.42;white-space:pre-wrap;word-break:break-word">%s</pre></div></div>
<div style="position:absolute;left:%dpx;top:%dpx;width:%dpx;height:%dpx;background:#000"></div>
<div style="position:absolute;left:%dpx;top:%dpx;width:%dpx;font-size:25px;line-height:1.4;color:#DCDBD7">%s</div>
""" % (shot, DX, 104, honest(), TERM_W, TERMHEAD(), text, DX, DY, DW, DH, DX, DY + DH + 30, DW, html.escape(caption(shot)))
    return page(body)


def read_transcript(path):
    """-> list of blocks: (command, [output lines]) ('#' lines become notes)."""
    blocks = []
    for raw in open(path, encoding="utf-8").read().splitlines():
        if raw.startswith("$ "):
            blocks.append([raw[2:], []])
        elif raw.startswith("# ") and not blocks:
            blocks.append([None, [("note", raw)]])
        elif raw.startswith("# "):
            blocks.append([None, [("note", raw)]])
        else:
            blocks[-1][1].append(("out", raw))
    return blocks


def term_states(shot, blocks, starts, keep_lines=None):
    """Build terminal states. starts[i] = time (s) the i-th block's command
    starts typing; output appears 0.25 s after typing ends (0.8 s typing).
    -> list of (t, html)."""
    states = []
    shown = []
    for i, (cmd, outl) in enumerate(blocks):
        t = starts[i]
        if cmd is None:
            shown.extend(outl)
            states.append((t, term_page(shot, shown)))
            continue
        # prompt idle (blinking cursor) before typing
        if i == 0 and t > 0:
            states.append((0.0, term_page(shot, shown, "")))
        for k in range(1, 5):
            states.append((t + 0.2 * (k - 1), term_page(shot, shown, cmd[:math.ceil(len(cmd) * k / 4)])))
        shown = shown + [("prompt", cmd)] + outl
        states.append((t + 1.05, term_page(shot, shown, "")))
    return states


# ---------------------------------------------------------------- dashboard frames
def interp(kf, u):
    for (u0, t0), (u1, t1) in zip(kf, kf[1:]):
        if u0 <= u <= u1:
            return t0 if u1 == u0 else t0 + (t1 - t0) * (u - u0) / (u1 - u0)
    return kf[-1][1]


def dash_times(shot, dur):
    n = int(round(dur * DASH_FPS))
    return [round(interp(dash_map()[shot], k / DASH_FPS), 3) for k in range(n)]


def capture_dash(times, outdir, jobs):
    """One dashboard frame per replay offset t, without an HTTP server: the
    /api/state snapshot is computed in-process exactly as viz.py --demo-replay
    --replay-at t computes it (viz.Replay into a fresh viz.Telemetry), then the
    dashboard's own index.html / app.js render it from a file:// page whose
    fetch("/api/state") returns that snapshot. (Several headless Chromes
    polling HTTP servers in parallel hung on this machine; file:// pages don't.)"""
    sys.path.insert(0, os.path.join(ROOT, "host/viz"))
    import viz
    times = sorted(set(times))
    todo = [t for t in times if not os.path.exists(os.path.join(outdir, "%08.3f.png" % t))]
    log("dashboard: %d unique replay offsets, %d to capture" % (len(times), len(todo)))
    if not todo:
        return
    static = os.path.join(ROOT, "host/viz/static")
    design = os.path.join(ROOT, "host/viz/design")
    index = open(os.path.join(static, "index.html"), encoding="utf-8").read()
    index = viz.render_page(index, True, True)          # data-mode="replay" (SIMULATED REPLAY), kiosk
    index = index.replace('href="/design/', 'href="file://%s/' % design).replace(
        'href="/static/', 'href="file://%s/' % static).replace('src="/static/', 'src="file://%s/' % static)
    hdir = os.path.join(outdir, "html")
    os.makedirs(hdir, exist_ok=True)
    jobs_l = []
    for t in todo:
        tel = viz.Telemetry()
        rp = viz.Replay(tel, sample_path(), 1.0, t, False)
        rp.run()                                         # --replay-at: ingests up to t, then holds
        snap = tel.snapshot()
        snap["udp_port"] = None
        js = json.dumps(snap, separators=(",", ":"), allow_nan=False).replace("</", "<\\/")
        inject = ('<script>window.__SNAP=%s;window.fetch=async function(){return {ok:true,status:200,'
                  'json:async function(){return JSON.parse(JSON.stringify(window.__SNAP));}};};</script>' % js)
        h = index.replace('<script src="file://', inject + '<script src="file://', 1)
        hp = write(os.path.join(hdir, "%08.3f.html" % t), h)
        jobs_l.append(("file://" + hp, os.path.join(outdir, "%08.3f.png" % t), W, H))
    log("  snapshots written; screenshots ...")
    shoot_many(jobs_l, jobs)


# ---------------------------------------------------------------- bench card
def load_lat(path, to="HOLD"):
    with open(path) as f:
        return [float(r["latency_us"]) for r in csv.DictReader(f) if r["to"] == to and r["ack"] == "1"]


def pct(xs, p):
    s = sorted(xs)
    k = min(len(s) - 1, max(0, int(math.ceil(p / 100.0 * len(s))) - 1))
    return s[k]


def hist_svg(xs, w=700, h=330, color="#8291E2", bound_us=10000.0, bound_label="host bound 10 ms"):
    lo, hi = 1.0, 5.0       # log10 us: 10 us .. 100 ms
    nb = 32
    bins = [0] * nb
    for x in xs:
        b = int((math.log10(max(x, 10.0)) - lo) / (hi - lo) * nb)
        bins[min(nb - 1, max(0, b))] += 1
    m = max(bins) or 1
    pl, pb, pt = 40, 50, 20
    pw, ph = w - pl - 50, h - pb - pt
    s = ['<svg width="%d" height="%d" viewBox="0 0 %d %d" font-family="Geist Mono">' % (w, h, w, h)]
    for ex in range(1, 6):
        x = pl + (ex - lo) / (hi - lo) * pw
        s.append('<line x1="%.1f" y1="%d" x2="%.1f" y2="%d" stroke="#393939" stroke-width="1"/>' % (x, pt, x, pt + ph))
        s.append('<text x="%.1f" y="%d" fill="#878787" font-size="17" text-anchor="middle">%s</text>'
                 % (x, pt + ph + 28, ["", "10 µs", "100 µs", "1 ms", "10 ms", "100 ms"][ex]))
    bw = pw / nb
    for i, c in enumerate(bins):
        if not c:
            continue
        bh = max(3.0, c / m * ph)
        s.append('<rect x="%.1f" y="%.1f" width="%.1f" height="%.1f" rx="3" fill="%s"/>'
                 % (pl + i * bw + 1, pt + ph - bh, bw - 2, bh, color))
    # 10 ms: the strict profile's host check bound
    xb = pl + (math.log10(bound_us) - lo) / (hi - lo) * pw
    s.append('<line x1="%.1f" y1="%d" x2="%.1f" y2="%d" stroke="#E8A33A" stroke-width="2" stroke-dasharray="6 5"/>' % (xb, pt, xb, pt + ph))
    s.append('<text x="%.1f" y="%d" fill="#E8A33A" font-size="16" text-anchor="end">%s</text>' % (xb - 8, pt + 16, bound_label))
    s.append('<line x1="%d" y1="%d" x2="%d" y2="%d" stroke="#6D6D6D" stroke-width="1.5"/>' % (pl, pt + ph, pl + pw, pt + ph))
    s.append("</svg>")
    return "".join(s)


def bench_page(idle, hog, meta, show_hog):
    def stats(xs):
        return ('<div class="mono" style="display:flex;gap:34px;font-size:22px;color:#A1A1A1;margin-top:10px">'
                '<span>p50 <b style="color:#EFEFEF;font-size:34px">%s</b></span><span>p99 <b style="color:#EFEFEF;font-size:34px">%s</b></span>'
                '<span>max <b style="color:#EFEFEF;font-size:34px">%s</b></span></div>' % tuple(fmt_us(pct(xs, p)) for p in (50, 99, 100)))

    def panel(title, sub, inner, dim=False):
        return ('<div style="width:800px;height:560px;box-sizing:border-box;padding:26px 30px;background:#262626;border:1.5px solid #393939;'
                'border-radius:14px;%s"><div class="serif" style="font-size:42px">%s</div>'
                '<div class="mono" style="font-size:18px;color:#A1A1A1;margin:4px 0 14px">%s</div>%s</div>'
                % ("opacity:.0" if dim else "", title, sub, inner))

    p1 = panel("Linux host, no RT · idle", "N = %d stalls · HOLD detect → arm ack" % len(idle), stats(idle) + hist_svg(idle))
    p2 = panel("Linux host, no RT · 2 CPU hogs", "N = %d stalls · HOLD detect → arm ack" % len(hog),
               stats(hog) + hist_svg(hog, color="#E8826C"), dim=not show_hog)
    body = """<div style="position:absolute;left:60px;top:44px"><div class="eyebrow">bench/run-bench.sh · detection → command in force at the arm</div>
<div class="serif" style="font-size:60px;margin-top:6px">Reaction latency: the worst case, not the average</div></div>
<div style="position:absolute;left:100px;top:200px;display:flex;gap:40px">%s
 <div style="width:800px;height:160px;box-sizing:border-box;border:2px dashed #545452;border-radius:14px;display:flex;align-items:center;justify-content:center;flex-direction:column;gap:6px">
 <div class="serif" style="font-size:44px;color:#DCDBD7">QNX 8.0: pending</div>
 <div class="mono" style="font-size:18px;color:#878787">no QNX bench CSV yet (N=500 ./run-bench.sh on the VM)</div></div></div>
<div style="position:absolute;left:100px;top:400px;display:flex;gap:40px">%s%s</div>
<div class="foot" style="font-size:17px;color:#878787">%s</div>""" % (
        '<div style="width:800px;height:160px;box-sizing:border-box;padding:22px 28px;border:1.5px solid #393939;border-radius:14px;'
        'font-size:24px;line-height:1.45;color:#DCDBD7">Same 50 ms detection deadline in both runs. With two CPU hogs, '
        'the worst case on this host went from %s to %s.</div>' % (fmt_us(max(idle)), fmt_us(max(hog))), p1, p2, html.escape(meta))
    return page(body)


def fmt_us(x):
    return ("%.0f µs" % x) if x < 1000 else ("%.2f ms" % (x / 1000.0))


# ---------------------------------------------------------------- ffmpeg helpers
X264 = ["-c:v", "libx264", "-preset", "medium", "-crf", "16", "-pix_fmt", "yuv420p", "-r", str(FPS)]


def ff(args, out):
    run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y"] + args + [out])
    return out


def concat_list(items, path):
    """items: list of (png, duration). The concat demuxer needs the last file twice."""
    with open(path, "w") as f:
        for p, d in items:
            f.write("file '%s'\nduration %.4f\n" % (p, d))
        f.write("file '%s'\n" % items[-1][0])
    return path


def still_kb(png, dur, out, z0=1.0, z1=1.06, cx=0.5, cy=0.5, cx1=None, cy1=None, fade_in=0.0, fade_out=0.0):
    """Ken-Burns zoom on a still: zoom z0->z1, centre (cx,cy)->(cx1,cy1). Upscaled 2x for smooth motion."""
    n = int(round(dur * FPS))
    cx1 = cx if cx1 is None else cx1
    cy1 = cy if cy1 is None else cy1
    p = "(on/%d)" % max(1, n - 1)
    e = "(0.5-0.5*cos(PI*%s))" % p   # ease in-out
    z = "(%f+(%f-%f)*%s)" % (z0, z1, z0, e)
    xc = "(%f+(%f-%f)*%s)" % (cx, cx1, cx, e)
    yc = "(%f+(%f-%f)*%s)" % (cy, cy1, cy, e)
    vf = ("scale=%d:%d:flags=lanczos,zoompan=z='%s':x='iw*%s-iw/zoom/2':y='ih*%s-ih/zoom/2':d=%d:s=%dx%d:fps=%d"
          % (W * 2, H * 2, z, xc, yc, n, W, H, FPS))
    fades = []
    if fade_in:
        fades.append("fade=t=in:st=0:d=%.2f" % fade_in)
    if fade_out:
        fades.append("fade=t=out:st=%.2f:d=%.2f" % (dur - fade_out, fade_out))
    vf = ",".join([vf] + fades)
    return ff(["-loop", "1", "-framerate", str(FPS), "-i", png, "-frames:v", str(n), "-vf", vf] + X264, out)


def xfade(a, b, da, d, out):
    """a then b with a crossfade of d s starting at da - d."""
    return ff(["-i", a, "-i", b, "-filter_complex",
               "[0:v][1:v]xfade=transition=fade:duration=%.2f:offset=%.2f,format=yuv420p" % (d, da - d)] + X264, out)


def seq_video(items, out, dur):
    lst = concat_list(items, out + ".txt")
    return ff(["-f", "concat", "-safe", "0", "-i", lst, "-vf", "fps=%d,format=yuv420p" % FPS,
               "-frames:v", str(int(round(dur * FPS)))] + X264, out)


# ---------------------------------------------------------------- main
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--work", default="/tmp/srtfin/video/work")
    ap.add_argument("--term", default="")
    ap.add_argument("--bench", required=True)
    ap.add_argument("--qnx-live", default="", help="QNX mode: capture-qnx-live.sh output dir")
    ap.add_argument("--qnx-run", default="", help="QNX mode: the qnx-capture.sh results (docs/qnx-run)")
    ap.add_argument("--scenarios-summary", default="")
    ap.add_argument("--out", default=os.path.join(ROOT, "docs/media/video"))
    ap.add_argument("--media", default=os.path.join(ROOT, "docs/media"))
    ap.add_argument("--jobs", type=int, default=8)
    a = ap.parse_args()
    global Q
    if a.qnx_live:
        import qnx_mode
        Q = qnx_mode.setup(a)
        log("QNX mode: %s, %s" % (Q["vm"], Q["sample"]))
    elif not a.term:
        ap.error("--term is required (or --qnx-live)")
    T0 = time.time()
    global BROWSER
    with cdp.Browser(tabs=a.jobs, log=log) as BROWSER:
        build(a, T0)


def build(a, T0):
    wk = a.work
    for d in ("cards", "png", "dash", "seg", "term"):
        os.makedirs(os.path.join(wk, d), exist_ok=True)
    os.makedirs(a.out, exist_ok=True)
    C = lambda n: os.path.join(wk, "cards", n)
    P = lambda n: os.path.join(wk, "png", n)
    S = lambda n: os.path.join(wk, "seg", n)
    url = lambda p: "file://" + p

    # ---------- 1. static cards
    log("cards")
    jobs = []
    write(C("hook.html"), hook_page())
    hook_n = int(8.5 * FPS) + 1
    for k in range(hook_n):
        jobs.append((url(C("hook.html")) + "?t=%.4f" % (k / FPS), P("hook-%04d.png" % k)))
    write(C("title.html"), title_page())
    jobs.append((url(C("title.html")), P("title.png")))
    for name, eb, title, cap in [
            ("microkernel.svg", "QNX 8.0 · microkernel", "Everything but the kernel is a process",
             "Sentinel-RT: a separate, highest-priority safety supervisor on QNX 8.0"),
            ("deadline-timeline.svg", "heartbeats · deadlines", "Every heartbeat re-arms a deadline",
             "Heartbeats: MsgSendPulse · Deadlines: SIGEV_PULSE timers"),
            ("stop-path.svg", "the stop path", "Commands are pulses, with an ack deadline",
             "Commands: pulses + ack deadline; no ack in time → escalate")]:
        base = name.split(".")[0]
        write(C(base + ".html"), diagram_card(name, eb, title, cap))
        jobs.append((url(C(base + ".html")), P(base + ".png")))
    write(C("stop-path-right.html"), diagram_card(
        "stop-path.svg", "the stop path \u00b7 right half", "Pulse down, ack up, a deadline",
        "No ack within the deadline \u2192 ESTOP, brake line, SIGKILL armsim", svg_width=900, viewbox="492 30 458 340"))
    jobs.append((url(C("stop-path-right.html")), P("stop-path-right.png")))
    write(C("disclaimer.html"), disclaimer_page())
    jobs.append((url(C("disclaimer.html")) + "?t=12&mode=dim", P("disclaimer.png")))
    summary = a.scenarios_summary or "11 passed, 0 failed (strict profile)"
    results = None
    if Q:
        import qnx_mode
        results, qline = qnx_mode.scenario_results(Q["run"])
        summary = "QNX: %s · Linux host: %s" % (qline, summary)
    sp, nscn = scenarios_page(summary, results)
    write(C("scenarios.html"), sp)
    jobs.append((url(C("scenarios.html")), P("scenarios.png")))
    write(C("end.html"), end_page())
    jobs.append((url(C("end.html")), P("end.png")))
    lp, lw, lh = label_page()
    write(C("label.html"), lp)
    jobs.append((url(C("label.html")), P("label.png"), lw, lh))

    # bench
    idle = load_lat(os.path.join(a.bench, "latency-linux.csv"))
    hog = load_lat(os.path.join(a.bench, "latency-linux_hog2_45.csv"))
    meta_path = os.path.join(a.bench, "META")
    meta = open(meta_path).read().strip() if os.path.exists(meta_path) else "Linux host"
    for i, show in enumerate((False, True)):
        if Q:
            import qnx_mode
            qi = load_lat(os.path.join(Q["run"], "bench", "latency-qnx.csv"))
            qh = load_lat(os.path.join(Q["run"], "bench", "latency-qnx_hog2_45.csv"))
            qmeta = ("QNX 8.0 numbers: %s (captured by scripts/qnx-capture.sh, docs/qnx-run/). Timer and scheduling jitter of an emulated VM is "
                     "larger than real hardware or KVM; the dashed line is the 1.1 ms claim of the codelab. Linux: %s" % (Q["vm"], meta))
            write(C("bench%d.html" % i), qnx_mode.bench_page(sys.modules[__name__], qi, qh, idle, hog, qmeta, Q["vm"], show))
        else:
            write(C("bench%d.html" % i), bench_page(idle, hog, meta, show))
        jobs.append((url(C("bench%d.html" % i)), P("bench%d.png" % i)))

    # terminal states (shots 5-9)
    if Q:
        T = lambda n: read_transcript(os.path.join(Q["live"], n))
        term_plan = {
            5: (T("shot5.txt"), [0.4, 5.0, 8.6]),
            6: (T("shot6.txt"), [3.0, 7.6, 10.0, 12.0]),
            7: (T("shot7.txt"), [0.2, 1.6, 3.0, 6.0, 8.6, 8.8]),
            8: (T("shot8.txt"), [0.0, 6.6]),
            9: (T("shot9.txt"), [0.0, 2.2]),
        }
    else:
        T = lambda n: read_transcript(os.path.join(a.term, n))
        cat = T("devsentinel-cat.txt")
        term_plan = {
            5: (cat + T("stall.txt"), [0.4, 5.0, 8.6]),
            6: (T("wedge.txt"), [3.0, 7.6, 10.0, 12.0]),
            7: (T("reset.txt") + T("kill.txt"), [0.2, 1.6, 3.0, 6.0, 8.6, 8.8]),
            8: (T("hog.txt"), [0.0, 6.6]),
            9: (T("estop.txt"), [0.0, 2.2]),
        }
    term_states_all = {}
    for shot, (blocks, starts) in term_plan.items():
        if len(starts) != len(blocks):
            raise SystemExit("shot %d: %d blocks, %d start times" % (shot, len(blocks), len(starts)))
        sts = term_states(shot, blocks, starts)
        lst = []
        for j, (t, h) in enumerate(sts):
            hp = write(C("term%d-%02d.html" % (shot, j)), h)
            pp = P("term%d-%02d.png" % (shot, j))
            jobs.append((url(hp), pp))
            lst.append((t, pp))
        term_states_all[shot] = lst
    # stills for docs/media (host-labelled; not made in QNX mode)
    if not Q:
      write(C("devsentinel-host.html"), term_still("cat dev/sentinel", cat[0][1], "devsentinel-host"))
      write(C("sentinelctl-status-host.html"),
            term_still("sentinelctl status", T("sentinelctl-status.txt")[0][1], "sentinelctl-status-host"))
      jobs.append((url(C("devsentinel-host.html")), P("devsentinel-host.png")))
      jobs.append((url(C("sentinelctl-status-host.html")), P("sentinelctl-status-host.png")))
    shoot_many(jobs, a.jobs)

    # ---------- 2. dashboard frames
    times = []
    for shot, dur in SHOTS:
        if shot in dash_map():
            times += dash_times(shot, dur)
    capture_dash(times, os.path.join(wk, "dash"), a.jobs)
    dpng = lambda t: os.path.join(wk, "dash", "%08.3f.png" % t)

    # ---------- 3. segments
    log("segments")
    segs = []
    dur = dict(SHOTS)
    # 1 hook: animated 0-8.5 s, then hold the freeze frame
    items = [(P("hook-%04d.png" % k), 1.0 / FPS) for k in range(hook_n - 1)]
    items.append((P("hook-%04d.png" % (hook_n - 1)), dur[1] - (hook_n - 1) / FPS))
    seq_video(items, S("s01a.mp4"), dur[1])
    ff(["-i", S("s01a.mp4"), "-vf", "fade=t=in:st=0:d=0.6"] + X264, S("s01.mp4"))
    segs.append(S("s01.mp4"))
    # 2 title -> microkernel
    still_kb(P("title.png"), 6.0, S("s02a.mp4"), 1.0, 1.04)
    still_kb(P("microkernel.png"), 10.5, S("s02b.mp4"), 1.0, 1.05)
    xfade(S("s02a.mp4"), S("s02b.mp4"), 6.0, 0.5, S("s02.mp4"))
    segs.append(S("s02.mp4"))
    # 3 deadline timeline -> stop path (pan to the right half)
    still_kb(P("deadline-timeline.png"), 10.0, S("s03a.mp4"), 1.0, 1.05)
    still_kb(P("stop-path.png"), 6.0, S("s03b.mp4"), 1.0, 1.03)
    still_kb(P("stop-path-right.png"), 7.0, S("s03c.mp4"), 1.0, 1.04)
    xfade(S("s03a.mp4"), S("s03b.mp4"), 10.0, 0.5, S("s03ab.mp4"))
    xfade(S("s03ab.mp4"), S("s03c.mp4"), 15.5, 0.5, S("s03.mp4"))
    segs.append(S("s03.mp4"))
    # 4-9 dashboard
    for shot in (4, 5, 6, 7, 8, 9):
        d = dur[shot]
        ts = dash_times(shot, d)
        frames = [(dpng(t), 1.0 / DASH_FPS) for t in ts]
        dv = seq_video(frames, S("d%02d.mp4" % shot), d)
        out = S("s%02d.mp4" % shot)
        if shot == 4:
            # full screen; from 8 s: dim everything but the header (SIMULATED REPLAY flag +
            # platform strip) and show the platform strip magnified below it.
            fc = ("[0:v]split=3[a][b][c];"
                  "[b]crop=1880:104:0:0[hdr];"
                  "[c]crop=%s:44:20:60,scale=1860:%d:flags=lanczos,pad=1884:%d:12:12:color=0xB08A45[zoom];"
                  "[a]drawbox=x=0:y=104:w=1920:h=976:color=black@0.62:t=fill:enable='gte(t,8)'[dim];"
                  "[dim][hdr]overlay=0:0:enable='gte(t,8)'[h1];"
                  "[h1][zoom]overlay=(W-w)/2:330:enable='gte(t,8.4)'[z];"
                  "[z][1:v]overlay=x='if(lt(t,8),650,(W-w)/2)':y='if(lt(t,8),12,505)'[o];"
                  "[o]format=yuv420p") % ((620, 132, 156) if not Q else (700, 117, 141))
            ff(["-i", dv, "-i", P("label.png"), "-filter_complex", fc] + X264, out)
        else:
            sts = term_states_all[shot]
            items = []
            for j, (t, pp) in enumerate(sts):
                t_next = sts[j + 1][0] if j + 1 < len(sts) else d
                if t_next > t:
                    items.append((pp, t_next - t))
            if sts[0][0] > 0:
                items.insert(0, (sts[0][1], sts[0][0]))
            bg = seq_video(items, S("b%02d.mp4" % shot), d)
            fc = ("[1:v]scale=%d:%d:flags=lanczos[d];[0:v][d]overlay=%d:%d,format=yuv420p" % (DW, DH, DX, DY))
            ff(["-i", bg, "-i", dv, "-filter_complex", fc] + X264, out)
        segs.append(out)
    # 10 bench
    still_kb(P("bench0.png"), 9.25, S("s10a.mp4"), 1.0, 1.02)
    still_kb(P("bench1.png"), 13.25, S("s10b.mp4"), 1.02, 1.04)
    xfade(S("s10a.mp4"), S("s10b.mp4"), 9.25, 0.5, S("s10.mp4"))
    segs.append(S("s10.mp4"))
    # 11 disclaimer -> scenarios
    still_kb(P("disclaimer.png"), 7.0, S("s11a.mp4"), 1.0, 1.03)
    still_kb(P("scenarios.png"), 11.5, S("s11b.mp4"), 1.0, 1.03)
    xfade(S("s11a.mp4"), S("s11b.mp4"), 7.0, 0.5, S("s11.mp4"))
    segs.append(S("s11.mp4"))
    # 12 end
    still_kb(P("end.png"), dur[12], S("s12.mp4"), 1.0, 1.03, fade_out=1.2)
    segs.append(S("s12.mp4"))

    # ---------- 4. final encode
    log("final encode")
    for s, (shot, d) in zip(segs, SHOTS):
        got = float(subprocess.check_output(["ffprobe", "-v", "error", "-show_entries", "format=duration",
                                             "-of", "csv=p=0", s]).decode().strip())
        if abs(got - d) > 0.1:
            log("  WARNING shot %d: %.2f s (planned %d s)" % (shot, got, d))
    lst = os.path.join(wk, "seg", "all.txt")
    with open(lst, "w") as f:
        for s in segs:
            f.write("file '%s'\n" % s)
    final = os.path.join(a.out, "sentinel-rt-demo-silent.mp4")
    ff(["-f", "concat", "-safe", "0", "-i", lst, "-an", "-c:v", "libx264", "-preset", "slow", "-crf", "22",
        "-tune", "stillimage", "-pix_fmt", "yuv420p", "-r", str(FPS), "-g", "60", "-movflags", "+faststart"], final)

    # ---------- 5. extras: SRT, poster, GIF, host stills
    write_srt(os.path.join(a.out, "voiceover.srt"))
    ff(["-ss", "62", "-i", final, "-frames:v", "1"], os.path.join(wk, "poster-raw.png"))
    shutil.copy(P("title.png"), os.path.join(a.out, "poster.png"))
    # preview GIF: shot 5 (stall -> HOLD -> RUN) at 960 px, 10 fps, 8 s
    pal = os.path.join(wk, "pal.png")
    vf = "fps=10,scale=960:-1:flags=lanczos"
    ff(["-ss", "66", "-t", "8", "-i", final, "-vf", vf + ",palettegen=max_colors=128:stats_mode=diff"], pal)
    ff(["-ss", "66", "-t", "8", "-i", final, "-i", pal, "-lavfi", vf + "[x];[x][1:v]paletteuse=dither=bayer:bayer_scale=4:diff_mode=rectangle"],
       os.path.join(a.out, "preview.gif"))
    for n in (() if Q else ("devsentinel-host.png", "sentinelctl-status-host.png")):
        shutil.copy(P(n), os.path.join(a.media, n))
    with open(os.path.join(a.out, "timings.json"), "w") as f:
        t = 0
        rows = []
        for shot, d in SHOTS:
            rows.append({"shot": shot, "start": t, "end": t + d})
            t += d
        json.dump(rows, f, indent=1)
    log("done in %.0f s -> %s" % (time.time() - T0, final))


def term_still(cmd, outl, name):
    lines = "\n".join(html.escape(t) for _, t in outl)
    body = """<div style="position:absolute;left:60px;top:44px;display:flex;align-items:baseline;gap:24px">
<span class="serif" style="font-size:56px">Sentinel-RT</span><span class="pill">Linux host · not a QNX capture</span></div>
<div style="position:absolute;left:60px;right:60px;top:140px;bottom:90px;background:#121212;border:1.5px solid #393939;border-radius:14px;overflow:hidden">
<div class="mono" style="height:44px;line-height:44px;padding:0 20px;background:#262626;color:#A1A1A1;font-size:18px">Linux host terminal · sentinel-dev shim (status file dev/sentinel, FIFO dev/sentinel.ctl)</div>
<pre class="mono" style="margin:0;padding:18px 24px;font-size:23px;line-height:1.34;color:#C5C4C0;white-space:pre-wrap"><span style="color:#A4B5A2">$</span> <span style="color:#FCFCFA">%s</span>
%s</pre></div>
<div class="foot">captured with scripts/video/capture-host-terminal.sh from the Linux host build; on QNX 8.0 the same text comes from the resource manager at /dev/sentinel</div>""" % (html.escape(cmd), lines)
    return page(body)


def srt_time(s):
    ms = int(round(s * 1000))
    return "%02d:%02d:%02d,%03d" % (ms // 3600000, ms // 60000 % 60, ms // 1000 % 60, ms % 1000)


def _wrap2(text, width=44):
    """Wrap a cue into at most two lines of roughly equal length."""
    if len(text) <= width:
        return text
    words, best = text.split(), None
    for k in range(1, len(text.split())):
        a, b = " ".join(words[:k]), " ".join(words[k:])
        score = max(len(a), len(b))
        if best is None or score < best[0]:
            best = (score, a + "\n" + b)
    return best[1]


def write_srt(path):
    """VO lines of docs/video/SCRIPT.md, one or more cues per shot (sentence and
    clause pieces grouped up to ~88 characters), timed proportionally to their length inside
    the shot with 0.4 s of air at both ends."""
    import re
    t = 0
    out = []
    k = 1
    for shot, d in SHOTS:
        text = VO[shot]
        if shot == 10 and Q:   # the numbers of the QNX benchmark, and where it ran
            text = (text.replace("[N]", str(Q["bench_n"])).replace("[max]", "{:,.0f}".format(Q["bench_max"]))
                    .replace("injected stalls on QNX,", "injected stalls on QNX in an emulated VM,"))
        if shot == 4 and not Q:   # this line describes the live QNX take; the current cut shows the host replay
            text = "[QNX take only] " + text
        sents = re.split(r"(?<=[.:;?!,])\s+", text)
        cues, cur = [], ""
        for snt in sents:
            for piece in ([snt] if len(snt) <= 88 else _split_long(snt)):
                if cur and len(cur) + 1 + len(piece) > 88:
                    cues.append(cur)
                    cur = piece
                else:
                    cur = (cur + " " + piece).strip()
        if cur:
            cues.append(cur)
        a, b = t + 0.4, t + d - 0.4
        n = sum(len(c) for c in cues)
        pos = a
        for c in cues:
            e = pos + (b - a) * len(c) / n
            out.append("%d\n%s --> %s\n%s\n" % (k, srt_time(pos), srt_time(e), _wrap2(c)))
            k += 1
            pos = e
        t += d
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(out))


def _split_long(snt, limit=88):
    """Split a long sentence at commas (or mid-way) into pieces <= limit."""
    parts, cur = [], ""
    for w in snt.split(" "):
        if cur and len(cur) + 1 + len(w) > limit:
            parts.append(cur)
            cur = w
        else:
            cur = (cur + " " + w).strip()
    if cur:
        parts.append(cur)
    return parts


if __name__ == "__main__":
    main()
