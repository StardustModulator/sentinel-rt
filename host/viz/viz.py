#!/usr/bin/env python3
"""Sentinel-RT host dashboard.

Receives the supervisor's UDP telemetry (newline-delimited JSON) and serves a
live dashboard over HTTP: safety state and its timeline, arm top/side views
with the vessel no-fly sphere, deadline gauges, reaction-latency histogram,
command-path health and the event log.  Python 3.8+ standard library only.

The page lives in static/ (index.html, app.css, app.js); the design tokens
and the self-hosted fonts in design/ (see design/NOTICE.md). Nothing is
loaded from a CDN; only files under those two directories are served.

    python3 host/viz/viz.py [--udp-port 47000] [--http-port 8080] [--bind 127.0.0.1]
    python3 host/viz/viz.py --selftest
"""

import argparse
import bisect
import collections
import json
import re
import math
import os
import signal
import socket
import sys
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

HERE = os.path.dirname(os.path.abspath(__file__))
STATIC_DIR = os.path.join(HERE, "static")
DESIGN_DIR = os.path.join(HERE, "design")
MIME = {".html": "text/html; charset=utf-8", ".css": "text/css; charset=utf-8",
        ".js": "text/javascript; charset=utf-8", ".woff2": "font/woff2",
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


def _stats(samples):
    """Percentiles (nearest-rank) + log histogram of a list of non-negative floats."""
    counts = [0] * _N_BINS
    for s in samples:
        i = bisect.bisect_right(HIST_EDGES, s) - 1
        counts[min(max(i, 0), _N_BINS - 1)] += 1
    out = {"n": len(samples), "edges": HIST_EDGES, "counts": counts,
           "p50": None, "p90": None, "p99": None, "max": None, "min": None, "mean": None}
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
        self.state = None
        self.events = collections.deque(maxlen=MAX_EVENTS)
        self.latency = collections.deque(maxlen=MAX_SAMPLES)
        self.timer_late = collections.deque(maxlen=MAX_SAMPLES)
        self.trail = collections.deque(maxlen=TRAIL_LEN)
        self.timeline = []           # [[t, state], ...] on the sentinel's clock
        self.t_first = None
        self.datagrams = 0
        self.lines_ok = 0
        self.lines_bad = 0
        self.n_state = 0
        self.n_event = 0
        self.seq_gaps = 0
        self.last_seq = None
        self.last_rx = None          # time.monotonic() of last datagram
        self.source = None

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
                    if not self.timeline or self.timeline[-1][1] != name:
                        self.timeline.append([t, name])
                    while len(self.timeline) > 1 and self.timeline[1][0] < t - TIMELINE_S:
                        self.timeline.pop(0)
                tip = _vec3(msg.get("tip"))
                if tip is not None:
                    self.trail.append(tip)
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
            else:
                self.lines_bad += 1

    def snapshot(self):
        with self.lock:
            now = time.monotonic()
            age = None if self.last_rx is None else now - self.last_rx
            snap = {
                "server_time": time.time(),
                "age_s": age,
                "connected": age is not None and age <= STALE_S,
                "stale_after_s": STALE_S,
                "counters": {
                    "datagrams": self.datagrams, "lines_ok": self.lines_ok,
                    "lines_bad": self.lines_bad, "state_msgs": self.n_state,
                    "event_msgs": self.n_event, "seq_gaps": self.seq_gaps,
                    "source": self.source,
                },
                "state": self.state,
                "trail": list(self.trail),
                "timeline": [list(x) for x in self.timeline],
                "t_first": self.t_first,
                "events": list(reversed(self.events)),
                "latency": list(self.latency),
                "timer_late": list(self.timer_late),
            }
        snap["latency"] = _stats(snap["latency"])
        snap["timer_late"] = _stats(snap["timer_late"])
        return snap


# --------------------------------------------------------------------------
# UDP listener
# --------------------------------------------------------------------------

class UdpListener(threading.Thread):
    def __init__(self, telemetry, bind, port):
        threading.Thread.__init__(self, name="viz-udp", daemon=True)
        self.telemetry = telemetry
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

    def stop(self):
        self._stop_evt.set()
        if self.is_alive():
            self.join(1.0)
        self.sock.close()


# --------------------------------------------------------------------------
# HTTP
# --------------------------------------------------------------------------

class VizServer(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True

    def __init__(self, addr, telemetry, udp_port=None):
        self.telemetry = telemetry
        self.udp_port = udp_port
        ThreadingHTTPServer.__init__(self, addr, Handler)


def resolve_asset(path):
    """URL path -> file on disk, or None. Only files below static/ and design/
    with a known extension; no dot-files, no escaping via .. or symlinks."""
    if path in ("/", "/index.html"):
        return os.path.join(STATIC_DIR, "index.html")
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
        path = urllib.parse.urlsplit(self.path).path
        try:
            if path == "/api/state":
                snap = self.server.telemetry.snapshot()
                snap["udp_port"] = self.server.udp_port
                body = json.dumps(snap, separators=(",", ":"), allow_nan=False).encode()
                self._send(200, body, "application/json", {"Cache-Control": "no-store"})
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
            ext = os.path.splitext(full)[1].lower()
            cache = "max-age=86400" if ext == ".woff2" else "no-cache"
            self._send(200, body, MIME[ext], {"Cache-Control": cache})
        except (BrokenPipeError, ConnectionResetError):
            pass


def start(bind, udp_port, http_port):
    telemetry = Telemetry()
    udp = UdpListener(telemetry, bind, udp_port)
    try:
        httpd = VizServer((bind, http_port), telemetry, udp.port)
    except Exception:
        udp.sock.close()
        raise
    udp.start()
    return telemetry, udp, httpd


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
        code, ctype, js = get("/static/app.js")
        assert code == 200 and "javascript" in ctype and b"/api/state" in js
        code, ctype, _ = get("/static/app.css")
        assert code == 200 and ctype.startswith("text/css")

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
    assert time.monotonic() - t0 < 5.0, "selftest too slow"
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
    ap.add_argument("--selftest", action="store_true", help="run the self-test and exit")
    args = ap.parse_args(argv)

    if args.selftest:
        try:
            return selftest()
        except Exception as e:  # report any failure as non-zero exit
            print("viz selftest: FAIL: %s: %s" % (type(e).__name__, e), file=sys.stderr)
            return 1

    try:
        _telemetry, udp, httpd = start(args.bind, args.udp_port, args.http_port)
    except OSError as e:
        print("viz: cannot bind: %s" % e, file=sys.stderr)
        return 2
    host = "localhost" if args.bind in ("127.0.0.1", "0.0.0.0", "") else args.bind
    print("Sentinel-RT viz: telemetry on udp://%s:%d" % (args.bind, udp.port))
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
