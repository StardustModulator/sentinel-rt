#!/usr/bin/env python3
"""Fill the docs' TODO-QNX markers from a QNX capture directory.

    python3 scripts/qnx-fill-docs.py CAPTURE_DIR      fill what the capture can answer
    python3 scripts/qnx-fill-docs.py --check          list open markers (exit 1 if any)
    options: --dry-run (show, write nothing)  --root DIR (repo root; tests use a copy)

CAPTURE_DIR is what scripts/qnx-capture.sh wrote on the target, plus the host-side
files scripts/qnx-deploy.sh adds (build-qnx.log, file-sentinel.txt, getip.txt,
qcc-version.txt, dashboard-qnx-live.png). Optional hand-written notes, pasted as is
next to the facts the capture gives: notes/portability.md, notes/snags.md.

Markers look like this in docs/codelab/CODELAB.md, docs/devpost/SUBMISSION.md and
docs/video/SCRIPT.md:

    <!-- TODO-QNX[codelab-test-ipc]: what is needed -->
    ...draft text / "Draft: host data" banner that the QNX output replaces...
    <!-- END-QNX[codelab-test-ipc] -->

Filling replaces everything from the opening marker to its END marker (both
included) with the QNX output. Markers whose input is missing stay as they are
and are printed. The raw capture is copied to docs/qnx-run/ so every pasted
output links to its file.

Honesty guards: nothing is filled unless meta.txt says uname_s=QNX; a capture
marked as a test fixture is refused unless --root points outside this repo.
"""
import argparse
import html
import os
import re
import shutil
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DOCS = ["docs/codelab/CODELAB.md", "docs/devpost/SUBMISSION.md", "docs/video/SCRIPT.md"]
SRT = "docs/media/video/voiceover.srt"
RUN_DIR = "docs/qnx-run"
FAKE_TAG = "FAKE-TEST-CAPTURE"
MARKER = re.compile(r"<!-- TODO-QNX\[([a-z0-9-]+)\]:?(.*?)-->(.*?)<!-- END-QNX\[\1\] -->", re.S)
OPEN = re.compile(r"<!-- TODO-QNX\[([a-z0-9-]+)\]")
ANSI = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")
TESTS = ["test_core", "test_ipc", "test_kin", "test_arm", "test_tel", "test_integration"]
# "about one control period (1 ms) plus microseconds of timer lateness" (codelab step 8)
CLAIM_BOUND_US = 1100.0


class Capture:
    def __init__(self, path):
        self.path = path
        self.meta = {}
        for line in self.text("meta.txt").splitlines():
            if "=" in line:
                k, v = line.split("=", 1)
                self.meta[k.strip()] = v.strip()
        self.rc = {}
        for line in self.text("MANIFEST").splitlines():
            parts = line.split()
            if len(parts) == 2 and parts[1].lstrip("-").isdigit():
                # a file that ran several commands keeps its worst exit code
                self.rc[parts[0]] = max(self.rc.get(parts[0], 0), int(parts[1]))

    def has(self, name):
        return os.path.isfile(os.path.join(self.path, name))

    def text(self, name):
        p = os.path.join(self.path, name)
        if not os.path.isfile(p):
            return ""
        with open(p, encoding="utf-8", errors="replace") as f:
            t = f.read()
        t = ANSI.sub("", t).replace("\r", "")
        return "\n".join(l.rstrip() for l in t.splitlines()).strip("\n")

    @property
    def date(self):
        s = self.meta.get("captured_utc", "")
        m = re.match(r"(\d{4})(\d\d)(\d\d)T(\d\d)(\d\d)", s)
        return "%s-%s-%s %s:%s UTC" % m.groups() if m else (s or "unknown date")

    @property
    def platform(self):
        p = "QNX %s %s" % (self.meta.get("uname_r", "?"), self.meta.get("uname_m", "?"))
        vm = self.meta.get("vm", "")
        return "%s, %s" % (p, vm) if vm else p

    @property
    def where(self):
        """platform plus where it ran: the VM label if the capture has one"""
        return self.platform if self.meta.get("vm") else self.platform + " in QEMU"

    @property
    def profile(self):
        return self.meta.get("profile") or "strict"

    def bench(self, name):
        """{'HOLD': (n, p50, p99, max, mean), 'DEGRADED': ...} from latbench's table"""
        rows = {}
        for m in re.finditer(r"^\s*(HOLD|DEGRADED): detect -> arm ack\s+(\d+)\s+([\d.]+)\s+([\d.]+)"
                             r"\s+([\d.]+)\s+([\d.]+)", self.text(name), re.M):
            rows[m.group(1)] = (int(m.group(2)),) + tuple(float(x) for x in m.groups()[2:])
        return rows

    def bench_table(self, name):
        lines = self.text(name).splitlines()
        out, on = [], False
        for l in lines:
            if l.startswith("Sentinel-RT reaction latency"):
                on = True
            if on and not l.strip() and len(out) > 2:
                break
            if on:
                out.append(l)
        return "\n".join(out)

    def scenarios(self, name="scenarios-summary.txt"):
        m = re.search(r"== Summary: (\d+) passed, (\d+) failed", self.text(name))
        return (int(m.group(1)), int(m.group(1)) + int(m.group(2))) if m else None


def rel(doc, target):
    return os.path.relpath(target, os.path.dirname(doc)).replace(os.sep, "/")


def fence(body, lang=""):
    return "```%s\n%s\n```" % (lang, body)


class Filler:
    def __init__(self, cap, root):
        self.c = cap
        self.root = root
        self.filled = set()

    def head(self, doc, files):
        links = ", ".join("[`%s`](%s)" % (f, rel(doc, "%s/%s" % (RUN_DIR, f))) for f in files)
        return ("**QNX 8.0 target** (%s, captured %s by `scripts/qnx-capture.sh`; raw: %s):"
                % (self.c.platform, self.c.date, links))

    def paste(self, doc, name, note=""):
        if not self.c.has(name):
            return None
        out = self.head(doc, [name]) + "\n\n" + fence(self.c.text(name))
        return out + ("\n\n" + note if note else "")

    def note(self, name):
        t = self.c.text("notes/" + name)
        return t or None

    def run_facts(self):
        """build result + any step that failed on the target, from the capture alone"""
        c = self.c
        if not c.has("build-qnx.log"):
            return None
        log = c.text("build-qnx.log")
        m = re.search(r"exit status: (\d+)", log)
        warnings = len(re.findall(r"warning:", log))
        build = ("`make TARGET=qnx` (`-Werror`) %s, %d compiler warning(s)"
                 % ("succeeded" if m and m.group(1) == "0" else "exited %s" % (m.group(1) if m else "?"),
                    warnings))
        failed = []
        for name, rc in sorted(c.rc.items()):
            if rc == 0 or name == "pidin-info":
                continue
            first = next((l for l in c.text(name + ".txt").splitlines()[1:] if l.strip()), "")
            failed.append("`%s` (exit %d%s)" % (name, rc, ": " + first.strip()[:100] if first else ""))
        return (build + "; " + ("steps that failed on the target: " + ", ".join(failed)
                                if failed else "every captured step on the target succeeded")
                + " (`docs/qnx-run/MANIFEST`).")

    def bench_summary(self):
        q, h, sc = self.c.bench("bench.txt"), self.c.bench("bench-hog.txt"), self.c.scenarios()
        if "HOLD" not in q or "HOLD" not in h or not sc:
            return None
        return q["HOLD"], h["HOLD"], sc

    # ---- renderers: id -> text or None (None = input missing, marker stays) ----
    def render(self, mid, doc):
        c = self.c
        if mid == "codelab-uname":
            if not c.has("uname.txt"):
                return None
            files = ["getip.txt", "uname.txt"] if c.has("getip.txt") else ["uname.txt"]
            body = "\n".join(c.text(f) for f in files)
            return self.head(doc, files) + "\n\n" + fence(body)
        simple = {"codelab-minimal": "minimal.txt", "codelab-test-core": "test_core.txt",
                  "codelab-test-ipc": "test_ipc.txt", "codelab-status": "status.txt",
                  "codelab-stall": "stall.txt", "codelab-hog": "hog.txt",
                  "codelab-wedge": "wedge.txt", "codelab-devsentinel": "devsentinel.txt"}
        if mid in simple:
            return self.paste(doc, simple[mid])
        if mid == "codelab-bench":
            bs = self.bench_summary()
            if not bs:
                return None
            (qn, _, _, qmax, _), (hn, _, _, hmax, _), (ok, tot) = bs
            holds = qmax <= CLAIM_BOUND_US and hmax <= CLAIM_BOUND_US
            verdict = ("**holds**" if holds else "**does not hold** (the numbers above are what the "
                       "target measured; this page reports them as they are)")
            svg = "assets/latency-qnx.svg"
            parts = [self.head(doc, ["scenarios-summary.txt", "bench.txt", "bench-hog.txt"]),
                     "Scenarios, %s profile:" % c.profile, fence(c.text("scenarios-summary.txt")),
                     "Benchmark, %d stalls, quiet:" % qn, fence(c.bench_table("bench.txt")),
                     "With two CPU hogs (`HOG_THREADS=2 HOG_PRIO=45`), %d stalls:" % hn,
                     fence(c.bench_table("bench-hog.txt")),
                     "The claim, checked by `scripts/qnx-fill-docs.py`: the worst HOLD detect -> ack "
                     "on QNX stays within about one control period plus timer lateness "
                     "(%.0f us): max %.1f us quiet, %.1f us with the hogs. The claim %s. "
                     "Scenarios on QNX (%s profile): %d/%d passed." % (CLAIM_BOUND_US, qmax, hmax, verdict,
                                                                      c.profile, ok, tot)]
            st = c.scenarios("scenarios-strict-summary.txt")
            if st:
                parts.append("The same scenarios in the strict profile on this target: %d/%d passed "
                             "([`scenarios-strict.txt`](%s))." % (st + (rel(doc, RUN_DIR + "/scenarios-strict.txt"),)))
            if os.path.isfile(os.path.join(self.root, "docs/codelab", svg)):
                parts.append("![HOLD detect -> ack latency on QNX 8.0, quiet and with CPU hogs](%s)" % svg)
            return "\n\n".join(parts)
        if mid == "codelab-dashboard":
            if not c.has("dashboard-qnx-live.png"):
                return None
            img = rel(doc, RUN_DIR + "/dashboard-qnx-live.png")
            return ("![Dashboard fed live by the QNX 8.0 target](%s)\n\n*The dashboard fed live by the "
                    "QNX target's telemetry (%s, captured %s by `scripts/qnx-deploy.sh`).*"
                    % (img, c.platform, c.date))
        if mid == "codelab-snags":
            facts = self.run_facts()
            if facts is None:
                return None
            n = self.note("snags.md")
            return ("From the first QNX run (%s): %s" % (c.date, facts)
                    + ("\n\nNoted during that run:\n\n" + n if n else ""))
        if mid == "codelab-scene8":
            if not self.bench_summary():
                return None
            return ("The QNX CSVs for this scene are in [`%s/bench/`](%s) (captured %s)."
                    % (RUN_DIR, rel(doc, RUN_DIR + "/bench"), c.date))
        if mid == "submission-numbers":
            bs = self.bench_summary()
            if not bs:
                return None
            (qn, q50, q99, qmax, _), (hn, h50, h99, hmax, _), (ok, tot) = bs
            return ("On **QNX 8.0** (%s, captured %s): %d/%d scenarios pass in the %s "
                    "profile; over %d injected stalls the detect → arm-ack latency was p50 %.0f µs, "
                    "p99 %.0f µs, max %.0f µs; with two CPU hogs (%d stalls), p50 %.0f µs, p99 %.0f µs, "
                    "max %.0f µs. Raw outputs: `docs/qnx-run/`."
                    % (c.where, c.date, ok, tot, c.profile, qn, q50, q99, qmax, hn, h50, h99, hmax))
        if mid == "submission-accomplish":
            sc = c.scenarios()
            return sc and "; on QNX 8.0 in QEMU (%s), %d/%d (%s profile)" % (
                c.meta.get("vm") or "x86_64", sc[0], sc[1], c.profile)
        if mid == "submission-portability":
            facts = self.run_facts()
            if facts is None:
                return None
            n = self.note("portability.md")
            return "- **First QNX build and run.** " + (n + " " if n else "") + facts
        if mid == "submission-evidence":
            need = ["build-qnx.log", "file-sentinel.txt", "uname.txt"]
            if not all(c.has(f) for f in need):
                return None
            log_tail = "\n".join(c.text("build-qnx.log").splitlines()[-8:])
            files = [f for f in ["build-qnx.log", "qcc-version.txt", "file-sentinel.txt", "uname.txt",
                                 "test_core.txt", "test_ipc.txt", "test_integration.txt",
                                 "scenarios.txt", "bench.txt", "bench-hog.txt"] if c.has(f)]
            out = [self.head(doc, files), "",
                   fence("$ make TARGET=qnx   # last lines\n" + log_tail + "\n" +
                         c.text("file-sentinel.txt") + "\n" + c.text("uname.txt"))]
            if c.has("dashboard-qnx-live.png"):
                out += ["", "Dashboard fed live by the target: `%s/dashboard-qnx-live.png`." % RUN_DIR]
            return "\n".join(out)
        if mid == "submission-status":
            if not c.has("uname.txt"):
                return None
            passed = sum(1 for t in TESTS if c.rc.get(t) == 0)
            sc = c.scenarios()
            return ("- **QNX status:** built with `qcc` (QNX SDP 8.0) and run on %s on %s: "
                    "%d/%d test programs passed%s. Raw outputs in `docs/qnx-run/`."
                    % (c.where, c.date, passed, len(TESTS),
                       ", %d/%d scenarios passed (%s profile)" % (sc + (c.profile,)) if sc else ""))
        if mid == "submission-tick-run":
            sc = c.scenarios()
            if not (c.has("build-qnx.log") and sc):
                return None
            good = all(c.rc.get(t) == 0 for t in TESTS) and sc[0] == sc[1]
            return "☑ (%s)" % c.date[:10] if good else "☐ (QNX run %s: see docs/qnx-run/)" % c.date[:10]
        if mid == "submission-tick-proof":
            return "☑ (`docs/qnx-run/`)" if c.has("build-qnx.log") and c.has("uname.txt") else None
        if mid == "script-bench-n":
            b = c.bench("bench.txt")
            return b.get("HOLD") and str(b["HOLD"][0])
        if mid == "script-bench-max":
            b = c.bench("bench.txt")
            return b.get("HOLD") and "{:,.0f}".format(b["HOLD"][3])
        # banners: filled once the step outputs of that page are in (see fill())
        return None

    def banner(self, mid):
        c = self.c
        if mid == "codelab-banner":
            return ("> **QNX 8.0 run included.** Outputs labelled **QNX 8.0 target** were captured on "
                    "%s on a QEMU x86_64 VM (%s) by `scripts/qnx-capture.sh`; the raw files are in "
                    "[`docs/qnx-run/`](../qnx-run/). Outputs labelled **host** come from the Linux "
                    "host build (2026-12-03) and are kept for comparison." % (c.date, c.platform))
        if mid == "submission-banner":
            return ("> Kept in the repository; **nothing has been posted or submitted** from it. QNX 8.0 "
                    "numbers come from the run captured %s (`docs/qnx-run/`); host numbers are the "
                    "labelled Linux baseline." % c.date)
        return None

    BANNER_NEEDS = {
        "codelab-banner": ["codelab-uname", "codelab-test-core", "codelab-test-ipc", "codelab-status",
                           "codelab-stall", "codelab-hog", "codelab-wedge", "codelab-devsentinel",
                           "codelab-bench"],
        "submission-banner": ["submission-numbers", "submission-accomplish", "submission-status"],
    }

    def fill_text(self, doc, text):
        def sub(m):
            mid = m.group(1)
            out = self.render(mid, doc)
            if out is None:
                return m.group(0)
            self.filled.add(mid)
            return out
        text = MARKER.sub(sub, text)

        def sub_banner(m):
            mid = m.group(1)
            if mid not in self.BANNER_NEEDS or not all(x in self.filled for x in self.BANNER_NEEDS[mid]):
                return m.group(0)
            self.filled.add(mid)
            return self.banner(mid)
        return MARKER.sub(sub_banner, text)


def latency_svg(cap):
    """Two-row histogram (quiet / hogs) of HOLD detect -> ack from the QNX CSVs, log2 bins."""
    import csv
    import glob
    rows = []
    for path in sorted(glob.glob(os.path.join(cap.path, "bench", "*.csv"))):
        with open(path) as f:
            vals = [float(r["latency_us"]) for r in csv.DictReader(f)
                    if r.get("to") == "HOLD" and r.get("ack") == "1"]
        if vals:
            label = os.path.basename(path)[len("latency-"):-len(".csv")].replace("_", " ")
            rows.append((label, vals))
    if not rows:
        return None
    lo = 4
    hi = 2 ** max(4, int(max(max(v) for _, v in rows)).bit_length())
    bins = []
    b = lo
    while b < hi:
        bins.append(b)
        b *= 2
    W, RH, L, T = 820, 150, 170, 40
    H = T + RH * len(rows) + 50
    bw = (W - L - 20) / len(bins)
    s = ['<svg xmlns="http://www.w3.org/2000/svg" width="%d" height="%d" viewBox="0 0 %d %d" '
         'font-family="sans-serif" font-size="13">' % (W, H, W, H),
         '<rect width="100%" height="100%" fill="#1F1F1F"/>',
         '<text x="20" y="24" fill="#EDEDED" font-size="15">HOLD detect -&gt; arm ack, QNX 8.0 target '
         '(%s, %s)</text>' % (html.escape(cap.platform), html.escape(cap.date))]
    for i, (label, vals) in enumerate(rows):
        y0 = T + RH * i
        counts = [sum(1 for v in vals if bb <= v < bb * 2) for bb in bins]
        counts[0] += sum(1 for v in vals if v < lo)
        top = max(counts) or 1
        s.append('<text x="20" y="%d" fill="#EDEDED">%s</text>' % (y0 + 60, html.escape(label)))
        s.append('<text x="20" y="%d" fill="#A0A0A0">n=%d, max %.0f us</text>'
                 % (y0 + 80, len(vals), max(vals)))
        for j, n in enumerate(counts):
            h = (RH - 30) * n / top
            s.append('<rect x="%.1f" y="%.1f" width="%.1f" height="%.1f" fill="#4C9AFF"/>'
                     % (L + j * bw + 1, y0 + RH - 20 - h, bw - 2, h))
            if n:
                s.append('<text x="%.1f" y="%.1f" fill="#EDEDED" font-size="11" text-anchor="middle">'
                         '%d</text>' % (L + j * bw + bw / 2, y0 + RH - 24 - h, n))
    yb = T + RH * len(rows)
    for j, bb in enumerate(bins):
        s.append('<text x="%.1f" y="%d" fill="#A0A0A0" font-size="11" text-anchor="middle">%d</text>'
                 % (L + j * bw, yb, bb))
    s.append('<text x="%d" y="%d" fill="#A0A0A0">microseconds (log2 bins)</text>' % (L, yb + 22))
    s.append("</svg>")
    return "\n".join(s) + "\n"


def open_markers(root):
    res = []
    for d in DOCS:
        p = os.path.join(root, d)
        if os.path.isfile(p):
            with open(p, encoding="utf-8") as f:
                for i, line in enumerate(f, 1):
                    for m in OPEN.finditer(line):
                        res.append((d, i, m.group(1)))
    return res


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("capture", nargs="?")
    ap.add_argument("--root", default=REPO)
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--dry-run", action="store_true")
    a = ap.parse_args()
    root = os.path.abspath(a.root)

    if a.check or not a.capture:
        left = open_markers(root)
        for d, i, mid in left:
            print("open: %s:%d  %s" % (d, i, mid))
        print("%d open TODO-QNX marker(s)" % len(left))
        return 1 if left else 0

    cap = Capture(os.path.abspath(a.capture))
    if cap.meta.get("uname_s") != "QNX":
        sys.exit("qnx-fill-docs: %s/meta.txt says uname_s=%r, not QNX; refusing to fill the docs "
                 "with non-QNX output" % (a.capture, cap.meta.get("uname_s")))
    if FAKE_TAG in cap.text("meta.txt") and os.path.realpath(root) == os.path.realpath(REPO):
        sys.exit("qnx-fill-docs: this is a test fixture capture; it may only fill a copy (--root)")

    f = Filler(cap, root)
    if not a.dry_run:
        dst = os.path.join(root, RUN_DIR)
        if os.path.isdir(dst):
            shutil.rmtree(dst)
        shutil.copytree(cap.path, dst, ignore=shutil.ignore_patterns("*.jsonl*", "*.tar*", ".*"))
        svg = latency_svg(cap)
        if svg:
            with open(os.path.join(root, "docs/codelab/assets/latency-qnx.svg"), "w") as fh:
                fh.write(svg)
    for d in DOCS:
        p = os.path.join(root, d)
        with open(p, encoding="utf-8") as fh:
            old = fh.read()
        new = f.fill_text(d, old)
        if new != old and not a.dry_run:
            with open(p, "w", encoding="utf-8") as fh:
                fh.write(new)
    # the voiceover subtitles carry the same two numbers as plain text
    srt = os.path.join(root, SRT)
    b = cap.bench("bench.txt").get("HOLD")
    if b and os.path.isfile(srt) and not a.dry_run:
        with open(srt, encoding="utf-8") as fh:
            t = fh.read()
        t2 = t.replace("[N]", str(b[0])).replace("[max]", "{:,.0f}".format(b[3]))
        if "emulated" in cap.meta.get("vm", ""):
            t2 = t2.replace("injected stalls on QNX,", "injected stalls on QNX in an emulated VM,")
        if t2 != t:
            with open(srt, "w", encoding="utf-8") as fh:
                fh.write(t2)

    # spoken numbers from an emulated VM say so (the subtitles above, the script here)
    scr = os.path.join(root, "docs/video/SCRIPT.md")
    if "emulated" in cap.meta.get("vm", "") and os.path.isfile(scr) and not a.dry_run:
        with open(scr, encoding="utf-8") as fh:
            t = fh.read()
        t2 = re.sub(r"(Over [0-9,]+ injected stalls on QNX),", r"\1 in an emulated VM,", t)
        if t2 != t:
            with open(scr, "w", encoding="utf-8") as fh:
                fh.write(t2)

    print("filled %d marker(s)%s: %s" % (len(f.filled), " (dry run)" if a.dry_run else "",
                                         " ".join(sorted(f.filled)) or "-"))
    left = [m for m in open_markers(root) if a.dry_run is False or m[2] not in f.filled]
    for d, i, mid in left:
        print("still open: %s:%d  %s" % (d, i, mid))
    print("%d marker(s) left: they need a person at the target (e.g. re-recording the live video "
          "shots, SHIVA-STEPS.md step f)" % len(left)
          if left else "no TODO-QNX marker left")
    return 0


if __name__ == "__main__":
    sys.exit(main())
