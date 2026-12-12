"""QNX mode of build_video.py: shots 4-9 from a live run on the QNX 8.0 target.

Inputs (scripts/video/capture-qnx-live.sh): shot5.txt..shot9.txt (real terminal output),
marks.txt (the target's clock when each command was issued), meta.txt, and
*.jsonl.gz (the telemetry the dashboard received during the whole run). Everything
here only SELECTS and RETIMES parts of that recording (and slows the fast moments
down so they can be seen); it creates no data.
"""
import csv
import glob
import gzip
import json
import math
import os
import sys


def read_kv(path):
    d = {}
    for line in open(path, encoding="utf-8"):
        if "=" in line:
            k, v = line.rstrip("\n").split("=", 1)
            d[k.strip()] = v.strip()
    return d


def read_marks(path):
    """{(shot, index): (target_seconds, command)}"""
    out = {}
    for line in open(path, encoding="utf-8"):
        p = line.rstrip("\n").split(" ", 3)
        if len(p) == 4:
            out[(int(p[0]), int(p[1]))] = (float(p[2]), p[3])
    return out


class Run:
    """The recorded telemetry as the dashboard replays it: offsets are seconds into the recording."""

    def __init__(self, root, sample):
        sys.path.insert(0, os.path.join(root, "host/viz"))
        import viz
        self.lines, _bad = viz.load_recording(sample)
        self.t0 = self.lines[0][0]
        self.dur = self.lines[-1][0] - self.t0
        self.tr = []     # (offset, state, cause) at every change of what the dashboard shows
        prev = None
        for pt, raw in self.lines:
            m = json.loads(raw.decode("utf-8", "replace"))
            if m.get("type") == "state":
                k = (m.get("state"), m.get("cause"))
                if k != prev:
                    self.tr.append((pt - self.t0, k[0], k[1]))
                    prev = k

    def rel(self, target_seconds):
        return target_seconds - self.t0

    def first_after(self, t, pred):
        for o, s, c in self.tr:
            if o >= t and pred(s, c):
                return o
        raise SystemExit("qnx mode: no matching state change after %.2f s in the recording" % t)

    def run_after(self, t):
        return self.first_after(t, lambda s, c: s == "RUN")


def keyframes(run, marks):
    """shot -> [(shot_seconds, recording_offset)], from where the commands really happened."""
    rel = lambda shot, i: run.rel(marks[(shot, i)][0])
    nonrun = lambda s, c: s != "RUN"
    kf = {}
    # 4: the system running, 1:1, from just after start-up
    r0 = run.run_after(0.0) + 0.5
    if run.first_after(r0, nonrun) < r0 + 12.0:
        raise SystemExit("qnx mode: the first 12 s of the recording are not quiet RUN")
    kf[4] = [(0, r0), (12, r0 + 12.0)]
    # 5: stall 300: lead-in 1:1, then DEGRADED -> HOLD -> RUN slowed down
    d0 = run.first_after(rel(5, 1), nonrun)
    e = run.run_after(d0)
    kf[5] = [(0, d0 - 6.1), (6.0, d0 - 0.1), (13.0, e + 0.6)]
    # 6: wedge -> ESTOP arm_no_ack, then hold
    a = run.first_after(rel(6, 0), nonrun)
    kf[6] = [(0, a - 4.0), (4.0, a - 0.1), (8.0, a + 1.2), (14.0, a + 1.2)]
    # 7: operator reset (HOLD -> RUN), then the controller kill (SAFE_STOP), jump cut between
    r1 = run.first_after(rel(7, 0), lambda s, c: s == "HOLD")
    r2 = run.run_after(r1)
    k0 = run.first_after(rel(7, 2), nonrun)
    kf[7] = [(0, r1 - 0.6), (3.0, r2 + 0.4), (3.0001, k0 - 1.2), (4.0, k0 - 0.1), (8.0, k0 + 0.8), (12.0, k0 + 2.2)]
    # 8: hog: the dashboard (priority 10) freezes while the hog runs; ESTOP shows when it ends
    c = rel(8, 0)
    x = run.first_after(c, lambda s, cs: s == "ESTOP")
    kf[8] = [(0, c - 0.8), (2.0, c), (5.0, x - 0.05), (9.0, x + 1.6)]
    # 9: operator E-stop
    z = run.first_after(rel(9, 0), lambda s, cs: s == "ESTOP")
    kf[9] = [(0, z - 1.2), (1.0, z - 0.2), (3.5, z + 0.8), (5.0, z + 1.0)]
    for shot, k in kf.items():
        for _, off in k:
            if off < 0 or off > run.dur:
                raise SystemExit("qnx mode: shot %d keyframe %.2f outside the recording (0..%.1f)" % (shot, off, run.dur))
    return kf


def setup(a):
    live = os.path.abspath(a.qnx_live)
    root = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
    sample = sorted(glob.glob(os.path.join(live, "*.jsonl.gz")))[0]
    meta = read_kv(os.path.join(live, "meta.txt"))
    vm = meta.get("vm", "")
    if not vm:
        raise SystemExit("qnx mode: meta.txt has no vm= label (the capture must say how the target was hosted)")
    run = Run(root, sample)
    marks = read_marks(os.path.join(live, "marks.txt"))
    run_dir = os.path.abspath(a.qnx_run) if a.qnx_run else os.path.join(root, "docs/qnx-run")
    with open(os.path.join(run_dir, "bench", "latency-qnx.csv")) as f:
        lat = [float(r["latency_us"]) for r in csv.DictReader(f) if r["to"] == "HOLD" and r["ack"] == "1"]
    vo10 = "{N}|{MAX}|{VM}"
    return {"live": live, "sample": sample, "vm": vm, "meta": meta,
            "bench_n": len(lat), "bench_max": max(lat),
            "pill": "QNX 8.0 \u00b7 %s" % vm,
            "dash": keyframes(run, marks),
            "run": os.path.abspath(a.qnx_run) if a.qnx_run else os.path.join(root, "docs/qnx-run")}


def scenario_results(runroot):
    """{'01': True/False} from the QNX capture's scenarios-summary.txt, plus its header line."""
    import re
    txt = open(os.path.join(runroot, "scenarios-summary.txt"), encoding="utf-8").read()
    res = {}
    for m in re.finditer(r"^\s+(\d\d)-\S+\s+(PASS|FAIL)", txt, re.M):
        res[m.group(1)] = m.group(2) == "PASS"
    head = re.search(r"== Summary: (\d+) passed, (\d+) failed.*\(profile (\w+)\)", txt)
    strict = ""
    sp = os.path.join(runroot, "scenarios-strict-summary.txt")
    if os.path.exists(sp):
        m = re.search(r"== Summary: (\d+) passed, (\d+) failed", open(sp, encoding="utf-8").read())
        if m:
            strict = "; strict profile %s/%d" % (m.group(1), int(m.group(1)) + int(m.group(2)))
    line = "%s/%d pass (%s profile%s)" % (head.group(1), int(head.group(1)) + int(head.group(2)), head.group(3), strict)
    return res, line


def bench_page(bv, qi, qh, li, lh, meta, vm, show_hog):
    """Shot 10: QNX (left column) and Linux host (right column), idle on top, with two CPU hogs below."""
    def stats(xs):
        return ('<div class="mono" style="display:flex;gap:34px;font-size:21px;color:#A1A1A1;margin-top:6px">'
                '<span>p50 <b style="color:#EFEFEF;font-size:32px">%s</b></span><span>p99 <b style="color:#EFEFEF;font-size:32px">%s</b></span>'
                '<span>max <b style="color:#EFEFEF;font-size:32px">%s</b></span></div>'
                % tuple(bv.fmt_us(bv.pct(xs, p)) for p in (50, 99, 100)))

    def panel(title, sub, xs, color, bound, dim=False):
        return ('<div style="width:800px;height:392px;box-sizing:border-box;padding:18px 28px;background:#262626;border:1.5px solid #393939;'
                'border-radius:14px;%s"><div class="serif" style="font-size:38px">%s</div>'
                '<div class="mono" style="font-size:16px;color:#A1A1A1;margin:2px 0 8px">%s</div>%s%s</div>'
                % ("opacity:0" if dim else "", title, sub, stats(xs), bv.hist_svg(xs, w=744, h=200, color=color, **bound)))
    qb = {"bound_us": 1100.0, "bound_label": "1.1 ms claim"}
    lb = {}
    n = lambda xs: "N = %d stalls \u00b7 HOLD detect \u2192 arm ack" % len(xs)
    qn = "QNX 8.0 \u00b7 emulated QEMU, no KVM"
    cells = [panel(qn + " \u00b7 idle", n(qi), qi, "#8291E2", qb),
             panel("Linux host, no RT \u00b7 idle", n(li), li, "#8291E2", lb),
             panel(qn + " \u00b7 2 CPU hogs", n(qh), qh, "#E8826C", qb, dim=not show_hog),
             panel("Linux host, no RT \u00b7 2 CPU hogs", n(lh), lh, "#E8826C", lb, dim=not show_hog)]
    body = ('<div style="position:absolute;left:60px;top:36px"><div class="eyebrow">bench/run-bench.sh \u00b7 detection \u2192 command in force at the arm</div>'
            '<div class="serif" style="font-size:56px;margin-top:4px">Reaction latency: the worst case, not the average</div></div>'
            '<div style="position:absolute;left:100px;top:172px;display:grid;grid-template-columns:800px 800px;gap:14px 40px">%s</div>'
            '<div class="foot" style="font-size:16px;color:#A1A1A1;left:100px;right:100px;bottom:20px;line-height:1.35">%s</div>'
            % ("".join(cells), meta))
    return bv.page(body)
