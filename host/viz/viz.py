#!/usr/bin/env python3
"""Sentinel-RT host dashboard.

Receives the supervisor's UDP telemetry (newline-delimited JSON) and serves a
live dashboard over HTTP: safety state and its timeline, arm top/side views
with the vessel no-fly sphere, deadline gauges, reaction-latency histogram,
command-path health and the event log.  Python 3.8+ standard library only.

The page lives in static/ (index.html, app.css, app.js); the design tokens
and the self-hosted fonts in design/ (see design/NOTICE.md). Nothing is
loaded from a CDN; only files under those two directories are served.

In replay mode /timeline shows the recording's faults and state transitions,
including where telemetry was stale or the state unknown (fault_report()).
That page is read-only and rendered with OpenUI; its source is in ui/, its
committed bundle is static/timeline.js (`npm ci && npm run build` in ui/).

    python3 host/viz/viz.py [--udp-port 47000] [--http-port 8080] [--bind 127.0.0.1]
                            [--record FILE.jsonl]
    python3 host/viz/viz.py --demo-replay host/viz/samples/host-scenarios.jsonl.gz
                            [--replay-speed 1] [--replay-at SECONDS] [--no-loop]
    python3 host/viz/viz.py --replay-list FILE
    python3 host/viz/viz.py --selftest

Replay mode plays recorded telemetry (the raw JSON lines, paced by their
sentinel timestamps) instead of listening for UDP. The page is then always
labelled SIMULATED REPLAY, and the UDP port is never opened, so recorded and
live data can't mix. ?kiosk=1 hides the page chrome for screen recording.
"""

import argparse
import bisect
import collections
import gzip
import json
import re
import math
import os
import signal
import socket
import sys
import tempfile
import threading
import time
import urllib.parse
import urllib.request
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

STALE_S = 1.0           # "no telemetry" after this many seconds without a packet
MAX_EVENTS = 200
MAX_SAMPLES = 5000
TRAIL_LEN = 150         # tip positions (~3 s at the sentinel's 50 Hz state rate)
TIMELINE_S = 300.0      # state history kept for the timeline
MAX_MARKS = 200         # scenario / step / fault annotations kept
POSE_KEEP = 100         # recent arm poses (~2 s), to find the pose at a stop command
STOPLIKE = ("HOLD", "SAFE_STOP", "ESTOP")
MOVING = ("RUN", "DEGRADED")
REPLAY_LOOP_GAP_S = 3.0 # pause before a looping replay starts again

HERE = os.path.dirname(os.path.abspath(__file__))
STATIC_DIR = os.path.join(HERE, "static")
DESIGN_DIR = os.path.join(HERE, "design")
MIME = {".html": "text/html; charset=utf-8", ".css": "text/css; charset=utf-8",
        ".js": "text/javascript; charset=utf-8", ".woff2": "font/woff2", ".ttf": "font/ttf",
        ".txt": "text/plain; charset=utf-8", ".md": "text/markdown; charset=utf-8"}

# Log-spaced histogram bins: 1 us .. 100 ms, 5 bins per decade.  Values below
# the first edge land in the first bin, values above the last in the last bin.
BINS_PER_DECADE = 5
HIST_LO_US, HIST_HI_US = 1.0, 100000.0
_N_BINS = int(round(math.log10(HIST_HI_US / HIST_LO_US) * BINS_PER_DECADE))
HIST_EDGES = [HIST_LO_US * 10 ** (i / BINS_PER_DECADE) for i in range(_N_BINS + 1)]


# --------------------------------------------------------------------------
# Telemetry store
# --------------------------------------------------------------------------

def _clean(v):
    """Make a parsed JSON value safe to re-serialise for a browser (no NaN/Inf)."""
    if isinstance(v, float):
        return v if math.isfinite(v) else None
    if isinstance(v, dict):
        return {str(k): _clean(x) for k, x in v.items()}
    if isinstance(v, list):
        return [_clean(x) for x in v]
    return v


def _num(v):
    if isinstance(v, bool) or not isinstance(v, (int, float)):
        return None
    return float(v) if math.isfinite(v) else None


def _vec3(v):
    if isinstance(v, list) and len(v) >= 3:
        out = [_num(x) for x in v[:3]]
        if all(x is not None for x in out):
            return out
    return None


def _stats(samples, bound=None):
    """Percentiles (nearest-rank) + log histogram of a list of non-negative floats,
    and how many exceed bound (None: no bound known)."""
    counts = [0] * _N_BINS
    for s in samples:
        i = bisect.bisect_right(HIST_EDGES, s) - 1
        counts[min(max(i, 0), _N_BINS - 1)] += 1
    out = {"n": len(samples), "edges": HIST_EDGES, "counts": counts,
           "p50": None, "p90": None, "p99": None, "max": None, "min": None, "mean": None,
           "bound_us": bound, "over": None if bound is None else sum(1 for x in samples if x > bound)}
    if samples:
        srt = sorted(samples)
        n = len(srt)

        def pct(p):
            return srt[min(n - 1, max(0, int(math.ceil(p / 100.0 * n)) - 1))]

        out.update(p50=pct(50), p90=pct(90), p99=pct(99), max=srt[-1], min=srt[0],
                   mean=sum(srt) / n)
    return out


class Telemetry(object):
    def __init__(self):
        self.lock = threading.Lock()
        self.replay = None           # dict describing the replay, None when live
        self._reset()

    def _reset(self):
        self.state = None
        self.events = collections.deque(maxlen=MAX_EVENTS)
        self.marks = collections.deque(maxlen=MAX_MARKS)
        self.latency = collections.deque(maxlen=MAX_SAMPLES)
        self.timer_late = collections.deque(maxlen=MAX_SAMPLES)
        self.trail = collections.deque(maxlen=TRAIL_LEN)
        self.poses = collections.deque(maxlen=POSE_KEEP)
        self.ghost = None            # arm pose when the last stop-like command was sent
        self.arm_ticks = None        # armsim's tick counter: goes back when it restarts
        self.timeline = []           # [[t, state], ...] on the sentinel's clock
        self.t_first = None
        self.datagrams = 0
        self.lines_ok = 0
        self.lines_bad = 0
        self.n_state = 0
        self.n_event = 0
        self.n_mark = 0
        self.seq_gaps = 0
        self.last_seq = None
        self.last_rx = None          # time.monotonic() of last datagram
        self.source = None

    def reset(self):
        """Forget everything received (a looping replay starts again)."""
        with self.lock:
            self._reset()

    def ingest_datagram(self, data, addr=None):
        with self.lock:
            self.datagrams += 1
            self.last_rx = time.monotonic()
            if addr:
                self.source = "%s:%s" % (addr[0], addr[1])
        for raw in data.split(b"\n"):
            raw = raw.strip()
            if raw:
                self.ingest_line(raw)

    def ingest_line(self, raw):
        try:
            msg = json.loads(raw.decode("utf-8", "replace"))
            if not isinstance(msg, dict):
                raise ValueError("not an object")
        except ValueError:
            with self.lock:
                self.lines_bad += 1
            return
        msg = _clean(msg)
        kind = msg.get("type")
        with self.lock:
            if kind == "state":
                self.lines_ok += 1
                self.n_state += 1
                seq = msg.get("seq")
                if isinstance(seq, int) and not isinstance(seq, bool):
                    if self.last_seq is not None and seq > self.last_seq + 1:
                        self.seq_gaps += seq - self.last_seq - 1
                    self.last_seq = seq
                self.state = msg
                t = _num(msg.get("t"))
                name = msg.get("state")
                if t is not None and isinstance(name, str):
                    if self.t_first is None or (self.timeline and t < self.timeline[-1][0]):
                        self.t_first, self.timeline = t, []   # (re)started sentinel
                        self.poses.clear()
                        self.ghost = None
                    if not self.timeline or self.timeline[-1][1] != name:
                        self.timeline.append([t, name])
                    while len(self.timeline) > 1 and self.timeline[1][0] < t - TIMELINE_S:
                        self.timeline.pop(0)
                tip = _vec3(msg.get("tip"))
                if tip is not None:
                    self.trail.append(tip)
                pose = self._pose(msg)
                if t is not None and pose is not None:
                    self.poses.append((t, pose))
                if (self.ghost is not None and name in MOVING and t is not None
                        and t > self.ghost["event_t"]):
                    self.ghost = None                       # moving again
                arm = msg.get("arm")
                ticks = _num(arm.get("ticks")) if isinstance(arm, dict) else None
                if ticks is not None:
                    if self.arm_ticks is not None and ticks < self.arm_ticks:
                        # a restarted controller reports its home pose: the
                        # distance from the ghost would not be motion
                        self.ghost = None
                        self.poses.clear()
                    self.arm_ticks = ticks
            elif kind == "event":
                self.lines_ok += 1
                self.n_event += 1
                msg["rx_wall"] = time.time()
                self.events.append(msg)
                lat = _num(msg.get("latency_us"))
                if lat is not None and lat >= 0:
                    self.latency.append(lat)
                late = _num(msg.get("timer_late_us"))
                if late is not None and late >= 0:
                    self.timer_late.append(late)
                self._maybe_ghost(msg)
            elif kind == "mark" and _num(msg.get("t")) is not None:
                self.lines_ok += 1
                self.n_mark += 1
                self.marks.append({"id": msg.get("id"), "t": _num(msg.get("t")),
                                   "kind": str(msg.get("kind", "note")),
                                   "text": str(msg.get("text", ""))[:300]})
            else:
                self.lines_bad += 1

    @staticmethod
    def _pose(msg):
        pts = [_vec3(msg.get(k)) for k in ("shoulder", "elbow", "tip")]
        if any(p is None for p in pts):
            return None
        return {"base": _vec3(msg.get("base")) or [0.0, 0.0, 0.0],
                "shoulder": pts[0], "elbow": pts[1], "tip": pts[2]}

    def _maybe_ghost(self, ev):
        """On the first stop-like command (RUN/DEGRADED -> HOLD/SAFE_STOP/ESTOP),
        remember the last pose reported at or before the detection: the arm
        view shows it as a ghost, so how far the arm moved after the command
        is visible. Cleared when the arm is allowed to move again."""
        t = _num(ev.get("t"))
        if t is None or ev.get("to") not in STOPLIKE or ev.get("from") not in MOVING:
            return
        best = None
        for pt, pose in self.poses:
            if pt <= t + 1e-9:
                best = (pt, pose)
        if best is None and self.poses:
            best = self.poses[0]
        if best is not None:
            g = dict(best[1])
            g.update(t=best[0], event_t=t, to=ev.get("to"), cause=ev.get("cause"))
            self.ghost = g

    def snapshot(self):
        with self.lock:
            now = time.monotonic()
            age = None if self.last_rx is None else now - self.last_rx
            replay = dict(self.replay) if self.replay is not None else None
            prof = (self.state or {}).get("profile")
            bound = _num(prof.get("ack_bound_us")) if isinstance(prof, dict) else None
            snap = {
                "server_time": time.time(),
                "mode": "replay" if replay is not None else "live",
                "replay": replay,
                "age_s": age,
                # a replay is its own source: paused or not, it is never "stale"
                "connected": replay is not None and self.last_rx is not None
                             or (age is not None and age <= STALE_S),
                "stale_after_s": STALE_S,
                "counters": {
                    "datagrams": self.datagrams, "lines_ok": self.lines_ok,
                    "lines_bad": self.lines_bad, "state_msgs": self.n_state,
                    "event_msgs": self.n_event, "mark_msgs": self.n_mark,
                    "seq_gaps": self.seq_gaps,
                    "source": self.source,
                },
                "state": self.state,
                "trail": list(self.trail),
                "timeline": [list(x) for x in self.timeline],
                "t_first": self.t_first,
                "events": list(reversed(self.events)),
                "marks": list(self.marks),
                "ghost": self.ghost,
                "latency": list(self.latency),
                "timer_late": list(self.timer_late),
            }
        snap["latency"] = _stats(snap["latency"], bound if bound and bound > 0 else None)
        snap["timer_late"] = _stats(snap["timer_late"])
        return snap


# --------------------------------------------------------------------------
# UDP listener
# --------------------------------------------------------------------------

class UdpListener(threading.Thread):
    def __init__(self, telemetry, bind, port, record=None):
        threading.Thread.__init__(self, name="viz-udp", daemon=True)
        self.telemetry = telemetry
        self.record = record         # open binary file: every datagram, as received
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind((bind, port))
        self.sock.settimeout(0.2)
        self.port = self.sock.getsockname()[1]
        self._stop_evt = threading.Event()

    def run(self):
        while not self._stop_evt.is_set():
            try:
                data, addr = self.sock.recvfrom(65535)
            except socket.timeout:
                continue
            except OSError:
                break
            self.telemetry.ingest_datagram(data, addr)
            if self.record is not None:
                self.record.write(data if data.endswith(b"\n") else data + b"\n")
                self.record.flush()

    def stop(self):
        self._stop_evt.set()
        if self.is_alive():
            self.join(1.0)
        self.sock.close()
        if self.record is not None:
            self.record.close()


# --------------------------------------------------------------------------
# Replay of recorded telemetry (always labelled as such on the page)
# --------------------------------------------------------------------------

def load_recording(path):
    """Read a telemetry recording: the sentinel's JSON lines as received
    (`viz.py --record`), optionally gzipped. Returns (lines, bad) where lines
    is [(pace_t, raw_bytes)] in file order. pace_t is the line's own "t" made
    non-decreasing (events and marks carry their detection time, slightly
    before the state line sent with them); a sentinel restart inside the file
    (its clock jumps back) continues from where the previous run ended."""
    opener = gzip.open if path.endswith(".gz") else open
    out, bad = [], 0
    prev, offset = None, 0.0
    with opener(path, "rb") as f:
        for raw in f:
            raw = raw.strip()
            if not raw:
                continue
            try:
                msg = json.loads(raw.decode("utf-8", "replace"))
                t = _num(msg.get("t")) if isinstance(msg, dict) else None
            except ValueError:
                t = None
            if t is None:
                bad += 1
                continue
            pt = t + offset
            if prev is not None and pt < prev - 1.0:     # restarted sentinel
                offset += prev - t
                pt = prev
            prev = pt if prev is None else max(prev, pt)
            out.append((prev, raw))
    return out, bad


def recording_marks(lines):
    """[(offset_s, kind, text)] of the scenario/step/fault marks in a recording."""
    if not lines:
        return []
    t0 = lines[0][0]
    out = []
    for pt, raw in lines:
        if b'"mark"' not in raw:
            continue
        msg = json.loads(raw.decode("utf-8", "replace"))
        if msg.get("type") == "mark":
            out.append((pt - t0, str(msg.get("kind")), str(msg.get("text", ""))))
    return out


STATES = ("RUN", "DEGRADED", "HOLD", "SAFE_STOP", "ESTOP")
MATCH_TOL_S = 0.05      # event detection time vs the state samples around the change


def _txt(v, n=80):
    return v[:n] if isinstance(v, str) and v else None


def _state_name(v):
    return v if isinstance(v, str) and v in STATES else "UNKNOWN"


def fault_report(lines, name="", skipped=0):
    """The whole recording as a fault timeline (/api/fault-timeline, shown by
    /timeline). Read-only: computed once from load_recording()'s lines.

    Only what was recorded is reported, and what is missing is said:
      transition  an event line from the supervisor (cause, value, ack latency)
      inferred    the sampled state changed but no event line explains it
      stale       no state sample for more than STALE_S: the state is not known
      unknown     a state sample with a missing or unrecognised state name
      restart     the sentinel's clock or sequence number went back
    Times are seconds from the first line; an event is placed at its detection
    time, although its line is sent only once its command's outcome is known."""
    samples, events, marks = [], [], []
    plat = prof = last_seq = None
    off, t_prev, epoch, restart = 0.0, None, 0, False
    lost = other = 0
    for _, raw in lines:
        msg = _clean(json.loads(raw.decode("utf-8", "replace")))
        raw_t = _num(msg.get("t"))
        if t_prev is None:
            off, t_prev = -raw_t, 0.0
        t = raw_t + off
        if t < t_prev - 1.0:                    # clock went back: a new sentinel
            off, t = t_prev - raw_t, t_prev
            last_seq, restart, epoch = None, True, epoch + 1
        t = max(0.0, t)
        t_prev = max(t_prev, t)
        kind = msg.get("type")
        if kind == "state":
            seq = msg.get("seq")
            seq = seq if isinstance(seq, int) and not isinstance(seq, bool) else None
            if samples and not restart and (t < samples[-1]["t"] or
                                            (t == samples[-1]["t"] and seq == last_seq)):
                continue                        # reordered or repeated datagram
            if seq is not None:
                if last_seq is not None and seq <= last_seq:
                    restart, epoch = True, epoch + 1
                elif last_seq is not None:
                    lost += seq - last_seq - 1
                last_seq = seq
            samples.append({"t": t, "state": _state_name(msg.get("state")),
                            "raw": _txt(msg.get("state"), 40), "restart": restart and bool(samples)})
            restart = False
            if isinstance(msg.get("platform"), dict):
                plat = msg["platform"]
            if isinstance(msg.get("profile"), dict):
                prof = msg["profile"]
        elif kind == "event":
            lat = _num(msg.get("latency_us"))
            ack = _txt(msg.get("ack_state"), 20)
            if ack is None and isinstance(msg.get("ack"), bool):
                ack = "ok" if msg["ack"] else None
            events.append({
                "t": t, "kind": "transition", "id": msg.get("id"), "epoch": epoch,
                "from": _state_name(msg.get("from")), "to": _state_name(msg.get("to")),
                "cause": _txt(msg.get("cause")), "value": _num(msg.get("value")),
                "unit": _txt(msg.get("unit"), 12), "ack": ack,
                "latency_us": lat if lat is not None and lat >= 0 else None,
                "bound_us": _num((prof or {}).get("ack_bound_us")) or None})
        elif kind == "mark":
            marks.append({"t": t, "kind": str(msg.get("kind", "note")),
                          "text": str(msg.get("text") or "")[:300]})
        else:
            other += 1
    duration = t_prev or 0.0

    # state over time, gaps included
    segs, rows = [], []

    def seg(a, b, state):
        if b <= a:
            return
        if segs and segs[-1]["state"] == state and segs[-1]["t1"] == a:
            segs[-1]["t1"] = b
        else:
            segs.append({"t0": a, "t1": b, "state": state})

    def stale(a, b, state):
        seg(a, b, "STALE")
        rows.append({"t": a, "kind": "stale", "from": state, "gap_s": b - a})

    if not samples:
        seg(0.0, duration, "UNKNOWN")
    for i, s in enumerate(samples):
        p = samples[i - 1] if i else None
        if p is None:
            seg(0.0, s["t"], "UNKNOWN")
        elif s["restart"]:
            seg(p["t"], s["t"], "UNKNOWN")
            rows.append({"t": s["t"], "kind": "restart", "from": p["state"], "to": s["state"]})
        elif s["t"] - p["t"] > STALE_S:
            stale(p["t"], s["t"], p["state"])
        else:
            seg(p["t"], s["t"], p["state"])
        if s["state"] == "UNKNOWN" and (p is None or p["state"] != "UNKNOWN" or p["raw"] != s["raw"]):
            rows.append({"t": s["t"], "kind": "unknown", "raw": s["raw"]})
        elif p is not None and not s["restart"] and s["state"] != p["state"] and not any(
                e["to"] == s["state"] and p["t"] - MATCH_TOL_S <= e["t"] <= s["t"] + MATCH_TOL_S
                for e in events):
            rows.append({"t": s["t"], "kind": "inferred", "from": p["state"], "to": s["state"]})
    if samples:
        z = samples[-1]
        if duration - z["t"] > STALE_S:
            stale(z["t"], duration, z["state"])
        else:
            seg(z["t"], duration, z["state"])

    # scenarios: [start mark, end mark or next start); everything else is outside
    marks.sort(key=lambda m: m["t"])
    cases, cur = [], None
    scripted = any(m["kind"] == "scenario" for m in marks)
    for m in marks:
        if m["kind"] != "scenario":
            continue
        if cur is not None:
            cur["t1"] = m["t"]
        cur = None
        if m["text"]:
            cur = {"title": m["text"], "t0": m["t"], "t1": duration, "scenario": True, "rows": []}
            cases.append(cur)
    rest = {"title": "Outside scenarios" if scripted else "Whole recording",
            "t0": 0.0, "t1": duration, "scenario": False, "rows": []}

    def case_at(t):
        for c in cases:
            if c["t0"] <= t < c["t1"] or (t == c["t1"] == duration):
                return c
        return rest

    events.sort(key=lambda e: e["t"])           # stable: the file order breaks ties
    faults = [m for m in marks if m["kind"] == "fault"]
    for i, m in enumerate(faults):
        case = case_at(m["t"])
        row = {"t": m["t"], "text": m["text"],
               # as on the dashboard: the runner's own kills between scenarios are not faults
               "kind": "fault" if case["scenario"] or not scripted else "housekeeping"}
        if row["kind"] == "fault":
            end = min([case["t1"]] + [n["t"] for n in faults[i + 1:i + 2]])
            nxt = next((e for e in events if m["t"] <= e["t"] <= end), None)
            upto = nxt["t"] if nxt else end
            # An inferred change may predate the first logged event. Never
            # present that later event as a measured reaction in this case.
            uncertain = any(r["kind"] in ("inferred", "restart") and m["t"] <= r["t"] <= upto
                            for r in rows)
            if uncertain:
                nxt = None
            row["next"] = nxt and {"to": nxt["to"], "cause": nxt["cause"],
                                   "after_ms": (nxt["t"] - m["t"]) * 1e3}
            row["gap"] = uncertain or any(g["state"] in ("STALE", "UNKNOWN") and g["t0"] < upto and g["t1"] > m["t"]
                             for g in segs)
        rows.append(row)
    rows += events
    order = {"fault": 0, "housekeeping": 0}
    rows.sort(key=lambda r: (r["t"], order.get(r["kind"], 1)))
    for r in rows:
        case_at(r["t"])["rows"].append(r)

    ids = collections.defaultdict(set)
    for e in events:
        if isinstance(e["id"], int) and not isinstance(e["id"], bool):
            ids[e.pop("epoch")].add(e["id"])
    n = collections.Counter(r["kind"] for r in rows)
    return {
        "available": True, "file": name, "duration_s": duration, "stale_after_s": STALE_S,
        "platform": plat, "profile": prof, "segments": segs,
        "cases": cases + ([rest] if rest["rows"] or not cases else []),
        "counts": {"faults": n["fault"], "transitions": n["transition"], "inferred": n["inferred"],
                   "stale": n["stale"], "unknown": n["unknown"], "restarts": n["restart"],
                   "state_samples": len(samples), "lost_samples": lost,
                   "missing_events": sum(max(s) - min(s) + 1 - len(s) for s in ids.values()),
                   "unread_lines": skipped + other}}


class Replay(threading.Thread):
    """Feeds a recording into a Telemetry at its recorded pace (times speed).
    at: stop at this many seconds into the recording and hold that frame
    (deterministic screenshots). loop: start again at the end."""

    def __init__(self, telemetry, path, speed=1.0, at=None, loop=True):
        threading.Thread.__init__(self, name="viz-replay", daemon=True)
        self.telemetry = telemetry
        self.lines, self.bad = load_recording(path)
        if not self.lines:
            raise ValueError("%s: no telemetry lines with a timestamp" % path)
        self.speed = max(0.01, float(speed))
        self.at = at
        self.loop = loop and at is None
        self.name_ = os.path.basename(path)
        self.t0 = self.lines[0][0]
        self.duration = self.lines[-1][0] - self.t0
        self._stop_evt = threading.Event()
        self.pos = 0.0
        self.loops = 0
        self._publish(False)

    def _publish(self, frozen):
        with self.telemetry.lock:
            self.telemetry.replay = {
                "file": self.name_, "duration_s": round(self.duration, 3),
                "pos_s": round(self.pos, 3), "speed": self.speed, "frozen": frozen,
                "loops": self.loops, "skipped_lines": self.bad}
            self.telemetry.source = "replay: " + self.name_

    def run(self):
        while not self._stop_evt.is_set():
            start = time.monotonic()
            last_pub = 0.0
            for pt, raw in self.lines:
                rel = pt - self.t0
                if self.at is not None and rel > self.at:
                    break
                if self.at is None:
                    wait = start + rel / self.speed - time.monotonic()
                    if wait > 0 and self._stop_evt.wait(wait):
                        return
                elif self._stop_evt.is_set():
                    return
                self.telemetry.ingest_datagram(raw)
                self.pos = rel
                if rel - last_pub >= 0.1:
                    last_pub = rel
                    self._publish(False)
            if self.at is not None:
                self.pos = min(self.at, self.duration)
                self._publish(True)
                return
            if not self.loop:
                self._publish(True)
                return
            if self._stop_evt.wait(REPLAY_LOOP_GAP_S):
                return
            self.loops += 1
            self.telemetry.reset()
            self.pos = 0.0
            self._publish(False)

    def stop(self):
        self._stop_evt.set()
        if self.is_alive():
            self.join(1.0)


# --------------------------------------------------------------------------
# HTTP
# --------------------------------------------------------------------------

class VizServer(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True

    def __init__(self, addr, telemetry, udp_port=None, replay=False, report=None):
        # the fault timeline covers a recording; live there is none, and the page says so
        self.report = json.dumps(report or {"available": False}, separators=(",", ":"),
                                 allow_nan=False).encode()
        self.telemetry = telemetry
        self.udp_port = udp_port
        self.replay = replay
        ThreadingHTTPServer.__init__(self, addr, Handler)


def render_page(html, replay, kiosk):
    """index.html with the server-side flags set on <html>: data-mode="replay"
    makes the SIMULATED REPLAY label visible before any script runs (and the
    script cannot turn it off); data-kiosk="1" is the recording layout."""
    if replay:
        html = html.replace('data-mode="live"', 'data-mode="replay"', 1)
    if kiosk:
        html = html.replace('data-kiosk="0"', 'data-kiosk="1"', 1)
    return html


def _flag(query, name):
    v = urllib.parse.parse_qs(query).get(name, [""])[-1].lower()
    return v in ("1", "true", "yes", "on")


def resolve_asset(path):
    """URL path -> file on disk, or None. Only files below static/ and design/
    with a known extension; no dot-files, no escaping via .. or symlinks."""
    if path in ("/", "/index.html"):
        return os.path.join(STATIC_DIR, "index.html")
    if path == "/timeline":
        return os.path.join(STATIC_DIR, "timeline.html")
    for prefix, root in (("/static/", STATIC_DIR), ("/design/", DESIGN_DIR)):
        if not path.startswith(prefix):
            continue
        rel = urllib.parse.unquote(path[len(prefix):])
        parts = rel.split("/")
        if not rel or any(p in ("", ".", "..") or p.startswith(".") or "\\" in p for p in parts):
            return None
        full = os.path.realpath(os.path.join(root, *parts))
        if not full.startswith(os.path.realpath(root) + os.sep):
            return None
        if os.path.splitext(full)[1].lower() not in MIME or not os.path.isfile(full):
            return None
        return full
    return None


class Handler(BaseHTTPRequestHandler):
    server_version = "SentinelViz/2"

    def log_message(self, fmt, *args):  # 20 Hz polling would flood the console
        pass

    def _send(self, code, body, ctype, extra=None):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("X-Content-Type-Options", "nosniff")
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def do_HEAD(self):
        self.do_GET()

    def do_GET(self):
        url = urllib.parse.urlsplit(self.path)
        path = url.path
        try:
            if path == "/api/state":
                snap = self.server.telemetry.snapshot()
                snap["udp_port"] = self.server.udp_port
                body = json.dumps(snap, separators=(",", ":"), allow_nan=False).encode()
                self._send(200, body, "application/json", {"Cache-Control": "no-store"})
                return
            if path == "/api/fault-timeline":
                self._send(200, self.server.report, "application/json", {"Cache-Control": "no-store"})
                return
            if path == "/favicon.ico":
                self._send(204, b"", "image/x-icon")
                return
            full = resolve_asset(path)
            if full is None:
                self._send(404, b"not found\n", "text/plain")
                return
            with open(full, "rb") as f:
                body = f.read()
            if full.endswith(".html"):          # kiosk is the dashboard's recording layout only
                kiosk = full.endswith("index.html") and _flag(url.query, "kiosk")
                body = render_page(body.decode("utf-8"), self.server.replay, kiosk).encode("utf-8")
            ext = os.path.splitext(full)[1].lower()
            cache = "max-age=86400" if ext in (".woff2", ".ttf") else "no-cache"
            self._send(200, body, MIME[ext], {"Cache-Control": cache})
        except (BrokenPipeError, ConnectionResetError):
            pass


def start(bind, udp_port, http_port, record=None):
    telemetry = Telemetry()
    rec = open(record, "ab") if record else None
    udp = UdpListener(telemetry, bind, udp_port, rec)
    try:
        httpd = VizServer((bind, http_port), telemetry, udp.port)
    except Exception:
        udp.sock.close()
        raise
    udp.start()
    return telemetry, udp, httpd


def start_replay(bind, http_port, path, speed=1.0, at=None, loop=True):
    """Replay mode: no UDP socket at all, the recording is the only source."""
    telemetry = Telemetry()
    replay = Replay(telemetry, path, speed, at, loop)
    httpd = VizServer((bind, http_port), telemetry, None, replay=True,
                      report=fault_report(replay.lines, replay.name_, replay.bad))
    replay.start()
    return telemetry, replay, httpd


# --------------------------------------------------------------------------
# Self-test
# --------------------------------------------------------------------------

SAMPLE_STATE = {
    "type": "state", "seq": 123, "t": 12.345678, "state": "HOLD", "demand": "HOLD",
    "latched": "HOLD", "cause": "teleop_stale", "q": [0.0, 0.6, -1.8],
    "qd": [0.0, 0.0, 0.0], "base": [0, 0, 0], "shoulder": [0, 0, 0.30],
    "elbow": [0.28, 0.0, 0.51], "tip": [0.40, 0.0, 0.22], "arm_mode": "HOLD",
    "teleop_age_ms": 52.5, "ctrl_age_ms": 0.6,
    "rules": {"teleop_stale": "HOLD", "ctrl_heartbeat": "RUN", "joint_limit": "RUN",
              "joint_velocity": "RUN", "nofly_zone": "RUN", "operator": "RUN"},
    "nofly": {"enabled": True, "c": [0.45, 0.0, 0.10], "r": 0.04, "hold": 0.06,
              "warn": 0.09, "dist": 0.12},
    "limits": {"q_min": [-2.5, -0.3, -2.5], "q_max": [2.5, 1.8, 0.0]},
    "arm": {"overruns": 0, "jitter_max_us": 45.0, "ticks": 12345},
    "thresholds": {"teleop_ms": [25, 50, 1000], "ctrl_ms": [20, 150], "qd": [1.6, 2.0, 3.0],
                   "q_warn": 0.1, "q_estop": 0.15},
    "cmd": {"brake": False, "outstanding": False, "rtt_us": 640.0, "ack_timeout_ms": 20,
            "keepalive_ms": 100, "escalations": 0},
    "loop_gap_max_ms": 0.0,
    "events": 2, "lat_us": {"n": 2, "p50": 45.6, "p99": 80.0, "max": 80.0},
}


def _sample_event(i, frm, to, cause, lat, late):
    return {"type": "event", "id": i, "t": 12.0 + i, "from": frm, "to": to,
            "cause": cause, "value": 50.3, "unit": "ms",
            "t_detect_ns": 12300000000, "t_deadline_ns": 12299990000,
            "timer_late_us": late, "cmd": to, "ack": lat >= 0, "latency_us": lat}


def _state(t, name, tip, ticks, seq, profile=None):
    st = dict(SAMPLE_STATE, t=t, state=name, seq=seq, tip=list(tip),
              arm={"overruns": 0, "jitter_max_us": 1.0, "ticks": ticks})
    if profile:
        st["profile"] = profile
    return json.dumps(st).encode()


def _selftest_store():
    """Marks, the ghost pose, the profile bound (no network)."""
    tm = Telemetry()
    prof = {"name": "strict", "ack_bound_us": 2000}
    tm.ingest_line(_state(10.00, "RUN", [0.40, 0.0, 0.22], 1000, 1, prof))
    tm.ingest_line(_state(10.02, "RUN", [0.41, 0.0, 0.22], 1020, 2, prof))
    tm.ingest_line(json.dumps({"type": "mark", "id": 1, "t": 10.021, "kind": "fault",
                               "text": "stall 300"}).encode())
    tm.ingest_line(json.dumps({"type": "mark", "id": 2, "kind": "step", "text": "no t"}).encode())
    for i, (frm, to, lat) in enumerate((("RUN", "DEGRADED", 900.0), ("DEGRADED", "HOLD", 2500.0))):
        ev = _sample_event(i + 1, frm, to, "teleop_stale", lat, 3.0)
        ev["t"] = 10.025 + i * 0.01
        tm.ingest_line(json.dumps(ev).encode())
    tm.ingest_line(_state(10.04, "HOLD", [0.43, 0.0, 0.22], 1040, 3, prof))
    snap = tm.snapshot()
    assert snap["counters"]["mark_msgs"] == 1 and snap["counters"]["lines_bad"] == 1, snap["counters"]
    assert snap["marks"] == [{"id": 1, "t": 10.021, "kind": "fault", "text": "stall 300"}]
    g = snap["ghost"]
    # the last pose at or before the first stop-like command (DEGRADED -> HOLD at 10.035)
    assert g and g["to"] == "HOLD" and g["tip"] == [0.41, 0.0, 0.22] and g["t"] == 10.02, g
    lat = snap["latency"]
    assert lat["bound_us"] == 2000 and lat["over"] == 1 and lat["n"] == 2, lat
    # escalation keeps the first ghost; a restarted controller (ticks go back) drops it
    ev = _sample_event(3, "HOLD", "ESTOP", "teleop_stale", 500.0, 1.0)
    ev["t"] = 10.05
    tm.ingest_line(json.dumps(ev).encode())
    assert tm.snapshot()["ghost"]["to"] == "HOLD"
    tm.ingest_line(_state(10.06, "ESTOP", [0.40, 0.0, 0.22], 5, 4, prof))
    assert tm.snapshot()["ghost"] is None, "ghost must not survive a controller restart"
    # moving again clears it too
    ev = _sample_event(4, "RUN", "HOLD", "operator", 500.0, -1)
    ev["t"] = 10.07
    tm.ingest_line(_state(10.065, "RUN", [0.40, 0.0, 0.22], 10, 5, prof))
    tm.ingest_line(json.dumps(ev).encode())
    assert tm.snapshot()["ghost"]["to"] == "HOLD"
    tm.ingest_line(_state(10.09, "RUN", [0.40, 0.0, 0.22], 30, 6, prof))
    assert tm.snapshot()["ghost"] is None
    # no profile: no bound
    assert Telemetry().snapshot()["latency"]["bound_us"] is None
    tm.reset()
    snap = tm.snapshot()
    assert snap["state"] is None and snap["marks"] == [] and snap["latency"]["n"] == 0


def _selftest_replay():
    """load_recording (plain and gzip, bad lines, restarts) and replay mode over HTTP."""
    tmp = tempfile.mkdtemp(prefix="viz-selftest-")
    try:
        qnx = dict(SAMPLE_STATE, platform={"os": "QNX", "release": "8.0.0", "machine": "x86_64",
                                           "ipc": "qnx-native", "sched": "SCHED_FIFO",
                                           "prio": 63, "timers": 4})
        lines = [json.dumps(dict(qnx, t=100.0 + 0.02 * i, seq=i)) for i in range(5)]
        lines.insert(2, json.dumps({"type": "mark", "id": 1, "t": 100.03, "kind": "scenario",
                                    "text": "01-x Test"}))
        lines.insert(3, json.dumps(dict(_sample_event(1, "RUN", "HOLD", "operator", 50.0, -1),
                                        t=100.01)))   # earlier than the line before it
        lines.insert(1, "{broken")
        lines.append("")
        lines.append(json.dumps(dict(qnx, t=3.0, seq=1)))   # sentinel restarted
        lines.append(json.dumps(dict(qnx, t=3.5, seq=2)))
        plain = os.path.join(tmp, "rec.jsonl")
        with open(plain, "w") as f:
            f.write("\n".join(lines) + "\n")
        gz = plain + ".gz"
        with gzip.open(gz, "wt") as f:
            f.write("\n".join(lines) + "\n")
        for path in (plain, gz):
            recs, bad = load_recording(path)
            assert bad == 1 and len(recs) == 9, (path, bad, len(recs))
            pts = [p for p, _ in recs]
            assert pts == sorted(pts), "pace must be non-decreasing"
            assert abs(pts[-1] - (100.08 + 0.5)) < 1e-6, pts   # restart continues the pace
            (off, kind, text), = recording_marks(recs)
            assert abs(off - 0.03) < 1e-9 and kind == "scenario" and text == "01-x Test"
        empty = os.path.join(tmp, "empty.jsonl")
        open(empty, "w").close()
        try:
            Replay(Telemetry(), empty)
            raise AssertionError("an empty recording must be refused")
        except ValueError:
            pass

        telemetry, replay, httpd = start_replay("127.0.0.1", 0, gz, at=0.05)
        th = threading.Thread(target=httpd.serve_forever, kwargs={"poll_interval": 0.05},
                              daemon=True)
        th.start()
        base = "http://127.0.0.1:%d" % httpd.server_address[1]
        try:
            replay.join(2.0)
            assert not replay.is_alive(), "replay --replay-at must stop at its frame"
            with urllib.request.urlopen(base + "/api/state", timeout=2) as r:
                snap = json.loads(r.read().decode())
            assert snap["mode"] == "replay" and snap["udp_port"] is None, snap["mode"]
            rp = snap["replay"]
            assert rp["frozen"] and rp["file"] == "rec.jsonl.gz" and rp["pos_s"] == 0.05, rp
            assert snap["connected"] is True, "a paused replay is not 'stale'"
            assert snap["state"]["seq"] == 2 and snap["state"]["platform"]["os"] == "QNX"
            assert [m["text"] for m in snap["marks"]] == ["01-x Test"]
            assert snap["counters"]["source"] == "replay: rec.jsonl.gz"
            for q in ("/", "/?kiosk=1"):
                with urllib.request.urlopen(base + q, timeout=2) as r:
                    page = r.read().decode()
                assert 'data-mode="replay"' in page and "Simulated replay" in page, q
                assert ('data-kiosk="1"' in page) is ("kiosk" in q)
            with urllib.request.urlopen(base + "/timeline", timeout=2) as r:
                page = r.read().decode()
            assert 'data-mode="replay"' in page and "Simulated replay" in page
            with urllib.request.urlopen(base + "/api/fault-timeline", timeout=2) as r:
                rep = json.loads(r.read().decode())
            # the whole file, not just the part before --replay-at
            assert rep["available"] and rep["file"] == "rec.jsonl.gz", rep
            assert rep["counts"]["restarts"] == 1 and rep["counts"]["unread_lines"] == 1, rep["counts"]
        finally:
            replay.stop()
            httpd.shutdown()
            httpd.server_close()
            th.join(1.0)

        # paced replay: about speed x real time, then it loops from a clean store
        tm = Telemetry()
        rp = Replay(tm, plain, speed=10.0, loop=False)
        t_start = time.monotonic()
        rp.start()
        rp.join(2.0)
        took = time.monotonic() - t_start
        assert not rp.is_alive() and 0.04 <= took < 1.0, took   # 0.58 s of pace / 10
        assert tm.snapshot()["replay"]["frozen"] is True
    finally:
        for name in os.listdir(tmp):
            os.unlink(os.path.join(tmp, name))
        os.rmdir(tmp)


def _selftest_report():
    """The fault timeline says what was recorded, and what was not."""
    def st(t, seq, name):
        return {"type": "state", "t": 100 + t, "seq": seq, "state": name}

    def ev(t, i, frm, to):
        return dict(_sample_event(i, frm, to, "teleop_stale", 900.0, 3.0), t=100 + t)

    def mark(t, kind, text):
        return {"type": "mark", "id": 1, "t": 100 + t, "kind": kind, "text": text}

    msgs = [st(0, 1, "RUN"), st(0.02, 2, "RUN"), mark(0.03, "scenario", "01-x Test"),
            mark(0.04, "fault", "stall 300"), st(0.04, 3, "RUN"), st(0.06, 4, "HOLD"),
            ev(0.045, 1, "RUN", "HOLD"),                    # its line follows the state's
            st(0.08, 6, "DEGRADED"),                        # seq 5 lost, no event line
            mark(1.0, "fault", "hog"), st(2.0, 7, "RUN"),   # a gap, then another state
            st(2.02, 8, "BOGUS"), st(2.04, 9, "RUN"),
            ev(2.04, 3, "RUN", "HOLD"),                     # event 2 is missing
            st(2.06, 1, "HOLD")]                            # sequence restarts
    rep = fault_report([(0, json.dumps(m).encode()) for m in msgs], "x.jsonl")
    assert [s["state"] for s in rep["segments"]] == ["RUN", "HOLD", "STALE", "RUN", "UNKNOWN"], rep["segments"]
    assert rep["counts"] == {"faults": 2, "transitions": 2, "inferred": 3, "stale": 1, "unknown": 1,
                             "restarts": 1, "state_samples": 9, "lost_samples": 1,
                             "missing_events": 1, "unread_lines": 0}, rep["counts"]
    rows = [r for c in rep["cases"] for r in c["rows"]]
    f1, f2 = [r for r in rows if r["kind"] == "fault"]
    assert f1["next"]["to"] == "HOLD" and abs(f1["next"]["after_ms"] - 5) < 1e-3 and not f1["gap"], f1
    assert f2["gap"] is True, "a reaction after a telemetry gap must be flagged"
    assert f2["next"] is None, "an inferred change precedes the later logged event"
    assert next(r for r in rows if r["kind"] == "unknown")["raw"] == "BOGUS"
    only = fault_report([(0, json.dumps(mark(0, "fault", "kill")).encode()),
                         (2, json.dumps(mark(2, "note", "end")).encode())])
    assert [s["state"] for s in only["segments"]] == ["UNKNOWN"], "no state sample: unknown, not RUN"
    assert only["cases"][0]["rows"][0]["next"] is None


SAMPLE_DIR = os.path.join(HERE, "samples")


def _selftest_sample():
    """The shipped recording: a real host run of every scenario."""
    path = os.path.join(SAMPLE_DIR, "host-scenarios-strict.jsonl.gz")
    recs, bad = load_recording(path)
    assert bad == 0 and len(recs) > 1000, (bad, len(recs))
    marks = recording_marks(recs)
    started = sorted({t.split("-")[0] for _, k, t in marks if k == "scenario" and t})
    assert started == ["%02d" % i for i in range(1, 12)], started
    assert any(k == "fault" for _, k, _ in marks)
    tm = Telemetry()
    for _, raw in recs:
        tm.ingest_line(raw)
    snap = tm.snapshot()
    plat = snap["state"]["platform"]
    assert plat["ipc"] == "linux-shim" and plat["os"] == "Linux", plat   # recorded on the host
    assert snap["state"]["profile"]["name"] == "strict"
    assert snap["latency"]["n"] > 30 and snap["latency"]["over"] == 0, snap["latency"]
    rep = fault_report(recs)
    assert rep["counts"]["transitions"] == snap["counters"]["event_msgs"], rep["counts"]
    assert len([c for c in rep["cases"] if c["scenario"]]) >= 11 and rep["counts"]["faults"] > 0
    spans = rep["segments"]
    assert all(a["t1"] == b["t0"] for a, b in zip(spans, spans[1:])), "segments must cover the run"


def selftest():
    t0 = time.monotonic()
    telemetry, udp, httpd = start("127.0.0.1", 0, 0)
    th = threading.Thread(target=httpd.serve_forever, kwargs={"poll_interval": 0.05},
                          name="viz-http", daemon=True)
    th.start()
    base = "http://127.0.0.1:%d" % httpd.server_address[1]
    tx = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        ev1 = _sample_event(1, "RUN", "DEGRADED", "teleop_stale", 45.6, 10.0)
        ev2 = _sample_event(2, "DEGRADED", "HOLD", "teleop_stale", 80.0, -1)
        tx.sendto((json.dumps(SAMPLE_STATE) + "\n").encode(), ("127.0.0.1", udp.port))
        # second datagram: two lines, one malformed, no trailing newline on the last
        tx.sendto(("%s\n{not json\n" % json.dumps(ev1)).encode(), ("127.0.0.1", udp.port))
        tx.sendto(json.dumps(ev2).encode(), ("127.0.0.1", udp.port))

        snap = None
        deadline = time.monotonic() + 2.0
        while time.monotonic() < deadline:
            with urllib.request.urlopen(base + "/api/state", timeout=2) as r:
                assert r.status == 200 and "json" in r.headers["Content-Type"]
                snap = json.loads(r.read().decode())
            if snap["counters"]["datagrams"] >= 3 and len(snap["events"]) >= 2:
                break
            time.sleep(0.02)
        assert snap is not None, "no /api/state response"
        c = snap["counters"]
        assert c["datagrams"] == 3, c
        assert c["lines_ok"] == 3 and c["lines_bad"] == 1, c
        assert snap["connected"] is True and snap["age_s"] < STALE_S, snap["age_s"]
        st = snap["state"]
        assert st["state"] == "HOLD" and st["tip"] == [0.40, 0.0, 0.22], st
        assert st["rules"]["teleop_stale"] == "HOLD"
        assert [e["id"] for e in snap["events"]] == [2, 1], "events not newest-first"
        lat = snap["latency"]
        assert lat["n"] == 2 and lat["max"] == 80.0 and lat["p50"] == 45.6, lat
        assert sum(lat["counts"]) == 2 and len(lat["counts"]) == len(lat["edges"]) - 1
        assert snap["timer_late"]["n"] == 1, "timer_late -1 must be excluded"
        assert snap["trail"] == [[0.40, 0.0, 0.22]]

        assert snap["timeline"] == [[12.345678, "HOLD"]], snap["timeline"]
        assert snap["udp_port"] == udp.port

        def get(path):
            with urllib.request.urlopen(base + path, timeout=2) as r:
                return r.status, r.headers["Content-Type"], r.read()

        # the page and its own assets
        code, ctype, body = get("/")
        html = body.decode()
        assert code == 200 and ctype.startswith("text/html"), ctype
        for marker in ("Sentinel", 'id="hero"', 'id="top"', 'id="side"', 'id="gauges"',
                       'id="tl"', 'id="hist-lat"', 'id="events"', 'id="cmd"',
                       "/design/fonts.css", "/design/tokens.css", "/static/app.js"):
            assert marker in html, "page missing %r" % marker
        assert "http://" not in html and "https://" not in html, "page must not load remote resources"
        # live page: live mode, no kiosk; the replay label exists but only CSS for
        # data-mode="replay" shows it; ?kiosk=1 is set server-side
        assert snap["mode"] == "live" and snap["replay"] is None
        assert 'data-mode="live"' in html and 'data-kiosk="0"' in html
        for marker in ('id="replay-flag"', 'id="evidence"', 'id="ev-plat"', 'id="ev-tags"',
                       'id="narr"', 'id="narr-cap"', 'id="narr-fault"', 'id="verdict"'):
            assert marker in html, "page missing %r" % marker
        for q, on in (("/?kiosk=1", True), ("/?kiosk=true", True), ("/?kiosk=0", False),
                      ("/index.html?theme=light&kiosk=1", True), ("/?kiosky=1", False)):
            page = get(q)[2].decode()
            assert ('data-kiosk="1"' in page) is on and 'data-mode="live"' in page, q
        code, ctype, js = get("/static/app.js")
        assert code == 200 and "javascript" in ctype and b"/api/state" in js
        code, ctype, appcss = get("/static/app.css")
        assert code == 200 and ctype.startswith("text/css")
        assert b'html[data-mode="replay"] .replay-flag' in appcss, "replay label CSS missing"
        assert b"prefers-reduced-motion" in appcss and b'html[data-kiosk="1"]' in appcss
        # the platform shown is the one in the telemetry: the script never names QNX itself
        assert b"platformInfo(st ? st.platform" in js and b'"QNX 8' not in js

        # fault timeline: no recording in live mode, its page and bundle are local
        assert json.loads(get("/api/fault-timeline")[2].decode()) == {"available": False}
        page = get("/timeline")[2].decode()
        assert 'data-mode="live"' in page and "connect-src 'self'" in page
        assert "http://" not in page and "https://" not in page
        for path in ("/static/timeline.js", "/static/timeline.css", "/static/timeline-LICENSES.txt"):
            assert get(path)[0] == 200, path
        assert b"@openuidev/react-lang 1.3.1" in get("/static/timeline-LICENSES.txt")[2]

        # Dune Rise, Roboto and the Cobalt roles, with the fonts' licences
        assert get("/static/Dune_Rise.woff2")[2][:4] == b"wOF2"
        assert b"SIL OPEN FONT LICENSE" in get("/static/License.txt")[2]
        assert b"Apache License" in get("/static/Roboto-LICENSE.txt")[2]
        cobalt = get("/design/cobalt.css")[2]
        # relative font URLs: the video build opens the dashboard from file://
        assert b"../static/Dune_Rise.woff2" in cobalt and b"oklch(0.58 0.190 264)" in cobalt
        for cut in ("Regular", "Medium", "Bold"):
            assert b"../static/Roboto-%s.ttf" % cut.encode() in cobalt, cut
            code, ctype, font = get("/static/Roboto-%s.ttf" % cut)
            assert code == 200 and ctype == "font/ttf" and font[:4] == b"\x00\x01\x00\x00", cut

        # design tokens and every self-hosted font the stylesheet references
        code, ctype, tokens = get("/design/tokens.css")
        assert code == 200 and ctype.startswith("text/css")
        for fam in (b'"Instrument Serif"', b'"Geist"', b'"Geist Mono"', b"--color-text"):
            assert fam in tokens, fam
        code, ctype, fcss = get("/design/fonts.css")
        assert code == 200 and ctype.startswith("text/css")
        urls = re.findall(r'url\("([^"]+)"\)', fcss.decode())
        assert len(urls) == 10, urls
        families = set()
        for u in urls:
            assert u.startswith("fonts/") and u.endswith(".woff2"), u
            code, ctype, font = get("/design/" + u)
            assert code == 200 and ctype == "font/woff2", (u, ctype)
            assert font[:4] == b"wOF2" and len(font) > 4000, u
            families.add(u.split("/")[1])
        assert families == {"instrument-serif", "geist", "geist-mono"}, families
        for fam in families:   # the licence travels with the fonts
            code, ctype, lic = get("/design/fonts/%s/OFL.txt" % fam)
            assert code == 200 and b"SIL OPEN FONT LICENSE" in lic.upper(), fam
        assert os.path.isfile(os.path.join(DESIGN_DIR, "NOTICE.md"))

        for bad in ("/design/../viz.py", "/design/%2e%2e/viz.py", "/static/../viz.py",
                    "/design/fonts/geist/../../../viz.py", "/static/%2e%2e%2fviz.py",
                    "/design/fonts/../../../../../etc/passwd", "/static/", "/design/.x.css",
                    "/static/app.js/", "/design/fonts/geist/geist.ttf", "/fonts/x.woff2", "/nope"):
            try:
                urllib.request.urlopen(base + bad, timeout=2)
                raise AssertionError("expected 404 for " + bad)
            except urllib.error.HTTPError as e:
                assert e.code == 404, (bad, e.code)
    finally:
        tx.close()
        httpd.shutdown()
        httpd.server_close()
        th.join(1.0)
        udp.stop()
    assert not th.is_alive() and not udp.is_alive(), "threads still running"
    _selftest_store()
    _selftest_replay()
    _selftest_report()
    _selftest_sample()
    assert time.monotonic() - t0 < 8.0, "selftest too slow"
    print("viz selftest: OK")
    return 0


# --------------------------------------------------------------------------
# Main
# --------------------------------------------------------------------------

def main(argv=None):
    ap = argparse.ArgumentParser(description="Sentinel-RT telemetry dashboard")
    ap.add_argument("--udp-port", type=int, default=47000, help="telemetry UDP port")
    ap.add_argument("--http-port", type=int, default=8080, help="dashboard HTTP port")
    ap.add_argument("--bind", default="127.0.0.1",
                    help="address for both listeners (0.0.0.0 to accept a remote target)")
    ap.add_argument("--record", metavar="FILE",
                    help="live mode: also append every received telemetry line to FILE")
    ap.add_argument("--demo-replay", metavar="FILE",
                    help="replay a recording (.jsonl or .jsonl.gz) instead of listening for "
                         "UDP; the page is labelled SIMULATED REPLAY")
    ap.add_argument("--replay-speed", type=float, default=1.0, help="replay speed factor")
    ap.add_argument("--replay-at", type=float, metavar="SECONDS",
                    help="replay up to SECONDS into the recording, then hold that frame")
    ap.add_argument("--no-loop", action="store_true", help="replay once, then hold the end")
    ap.add_argument("--replay-list", metavar="FILE",
                    help="print the recording's duration and marks (with offsets) and exit")
    ap.add_argument("--selftest", action="store_true", help="run the self-test and exit")
    args = ap.parse_args(argv)

    if args.selftest:
        try:
            return selftest()
        except Exception as e:  # report any failure as non-zero exit
            print("viz selftest: FAIL: %s: %s" % (type(e).__name__, e), file=sys.stderr)
            return 1

    if args.replay_list:
        lines, bad = load_recording(args.replay_list)
        dur = lines[-1][0] - lines[0][0] if lines else 0.0
        print("%s: %d lines, %.1f s, %d skipped" % (args.replay_list, len(lines), dur, bad))
        for off, kind, text in recording_marks(lines):
            print("%8.2f  %-8s %s" % (off, kind, text or "(end)"))
        return 0

    if args.demo_replay and args.record:
        ap.error("--record is for live telemetry; it can't be combined with --demo-replay")
    try:
        if args.demo_replay:
            _telemetry, udp, httpd = start_replay(args.bind, args.http_port, args.demo_replay,
                                                  args.replay_speed, args.replay_at,
                                                  not args.no_loop)
        else:
            _telemetry, udp, httpd = start(args.bind, args.udp_port, args.http_port, args.record)
    except OSError as e:
        print("viz: cannot start: %s" % e, file=sys.stderr)
        return 2
    except ValueError as e:
        print("viz: %s" % e, file=sys.stderr)
        return 2
    host = "localhost" if args.bind in ("127.0.0.1", "0.0.0.0", "") else args.bind
    if args.demo_replay:
        print("Sentinel-RT viz: SIMULATED REPLAY of %s (%.1f s%s), no UDP listener"
              % (args.demo_replay, udp.duration,
                 ", held at %.2f s" % args.replay_at if args.replay_at is not None else ""))
    else:
        print("Sentinel-RT viz: telemetry on udp://%s:%d%s" % (
            args.bind, udp.port, ", recording to " + args.record if args.record else ""))
    print("Sentinel-RT viz: open http://%s:%d/  (Ctrl-C to quit)"
          % (host, httpd.server_address[1]), flush=True)
    def _on_term(signum, frame):
        raise KeyboardInterrupt
    signal.signal(signal.SIGTERM, _on_term)
    try:
        httpd.serve_forever(poll_interval=0.2)
    except KeyboardInterrupt:
        print("\nSentinel-RT viz: bye")
    finally:
        httpd.server_close()
        udp.stop()
    return 0


if __name__ == "__main__":
    sys.exit(main())
