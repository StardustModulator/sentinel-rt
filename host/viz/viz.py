#!/usr/bin/env python3
"""Sentinel-RT host dashboard.

Receives the supervisor's UDP telemetry (newline-delimited JSON) and serves a
small live dashboard over HTTP: arm view, safety state, reaction-latency
histogram and the event log.  Python 3.8+ standard library only.

    python3 host/viz/viz.py [--udp-port 47000] [--http-port 8080] [--bind 127.0.0.1]
    python3 host/viz/viz.py --selftest
"""

import argparse
import bisect
import collections
import glob
import json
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
TRAIL_LEN = 150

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
# Fonts
# --------------------------------------------------------------------------

FONT_DIRS = ["/usr/share/fonts", "/usr/local/share/fonts",
             "~/.local/share/fonts", "~/.fonts"]
FONT_FAMILIES = [  # (css family, filename prefix)
    ("Instrument Serif", "InstrumentSerif-"),
    ("Geist Mono", "GeistMono-"),
    ("Geist", "Geist-"),
]
_WEIGHTS = {"thin": 100, "extralight": 200, "ultralight": 200, "light": 300,
            "regular": 400, "book": 400, "medium": 500, "semibold": 600,
            "demibold": 600, "bold": 700, "extrabold": 800, "ultrabold": 800,
            "black": 900, "heavy": 900}
_FONT_MIME = {".ttf": "font/ttf", ".otf": "font/otf", ".woff": "font/woff",
              ".woff2": "font/woff2"}


def discover_fonts(dirs=None):
    """Return {basename: (abs_path, family, weight_css, style)} for wanted fonts."""
    found = {}
    for d in dirs or FONT_DIRS:
        d = os.path.expanduser(d)
        if not os.path.isdir(d):
            continue
        for path in sorted(glob.glob(os.path.join(d, "**", "*"), recursive=True)):
            name = os.path.basename(path)
            stem, ext = os.path.splitext(name)
            if ext.lower() not in _FONT_MIME or name in found or not os.path.isfile(path):
                continue
            for family, prefix in FONT_FAMILIES:
                if not stem.startswith(prefix):
                    continue
                rest = stem[len(prefix):].lower()
                style = "italic" if "italic" in rest else "normal"
                if "variablefont" in rest:
                    weight = "100 900"
                else:
                    key = rest.replace("italic", "").replace("-", "") or "regular"
                    if key not in _WEIGHTS:
                        break
                    weight = str(_WEIGHTS[key])
                found[name] = (os.path.realpath(path), family, weight, style)
                break
    return found


def fontface_css(fonts):
    fmt = {".ttf": "truetype", ".otf": "opentype", ".woff": "woff", ".woff2": "woff2"}
    rules = []
    for name, (_path, family, weight, style) in sorted(fonts.items()):
        ext = os.path.splitext(name)[1].lower()
        rules.append(
            "@font-face{font-family:'%s';src:url('/fonts/%s') format('%s');"
            "font-weight:%s;font-style:%s;font-display:swap;}"
            % (family, urllib.parse.quote(name), fmt[ext], weight, style))
    return "\n".join(rules)


# --------------------------------------------------------------------------
# HTTP
# --------------------------------------------------------------------------

class VizServer(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True

    def __init__(self, addr, telemetry, fonts):
        self.telemetry = telemetry
        self.fonts = fonts
        self.page = PAGE.replace("/*__FONTFACE__*/", fontface_css(fonts)).encode("utf-8")
        ThreadingHTTPServer.__init__(self, addr, Handler)


class Handler(BaseHTTPRequestHandler):
    server_version = "SentinelViz/1"

    def log_message(self, fmt, *args):  # 20 Hz polling would flood the console
        pass

    def _send(self, code, body, ctype, extra=None):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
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
            if path in ("/", "/index.html"):
                self._send(200, self.server.page, "text/html; charset=utf-8",
                           {"Cache-Control": "no-cache"})
            elif path == "/api/state":
                body = json.dumps(self.server.telemetry.snapshot(),
                                  separators=(",", ":"), allow_nan=False).encode()
                self._send(200, body, "application/json",
                           {"Cache-Control": "no-store"})
            elif path.startswith("/fonts/"):
                name = urllib.parse.unquote(path[len("/fonts/"):])
                entry = self.server.fonts.get(name)  # whitelist: exact basename only
                if entry is None:
                    self._send(404, b"not found\n", "text/plain")
                    return
                with open(entry[0], "rb") as f:
                    body = f.read()
                ext = os.path.splitext(name)[1].lower()
                self._send(200, body, _FONT_MIME[ext],
                           {"Cache-Control": "max-age=86400"})
            elif path == "/favicon.ico":
                self._send(204, b"", "image/x-icon")
            else:
                self._send(404, b"not found\n", "text/plain")
        except (BrokenPipeError, ConnectionResetError):
            pass


def start(bind, udp_port, http_port, fonts=None):
    telemetry = Telemetry()
    udp = UdpListener(telemetry, bind, udp_port)
    try:
        httpd = VizServer((bind, http_port), telemetry,
                          discover_fonts() if fonts is None else fonts)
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
    "events": 2, "lat_us": {"n": 2, "p50": 45.6, "p99": 80.0, "max": 80.0},
}


def _sample_event(i, frm, to, cause, lat, late):
    return {"type": "event", "id": i, "t": 12.0 + i, "from": frm, "to": to,
            "cause": cause, "value": 50.3, "unit": "ms",
            "t_detect_ns": 12300000000, "t_deadline_ns": 12299990000,
            "timer_late_us": late, "cmd": to, "ack": lat >= 0, "latency_us": lat}


def selftest():
    t0 = time.monotonic()
    telemetry, udp, httpd = start("127.0.0.1", 0, 0, fonts={})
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

        with urllib.request.urlopen(base + "/", timeout=2) as r:
            html = r.read().decode()
            assert r.status == 200 and "text/html" in r.headers["Content-Type"]
        for marker in ("Sentinel-RT", 'id="side"', 'id="top"', 'id="hist-lat"',
                       'id="events"', "/api/state", "ui-monospace"):
            assert marker in html, "page missing %r" % marker

        for bad in ("/fonts/../../../../etc/passwd", "/fonts/%2e%2e%2fetc%2fpasswd",
                    "/fonts/Geist-VariableFont_wght.ttf", "/nope"):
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

    fonts = discover_fonts()
    try:
        _telemetry, udp, httpd = start(args.bind, args.udp_port, args.http_port, fonts)
    except OSError as e:
        print("viz: cannot bind: %s" % e, file=sys.stderr)
        return 2
    host = "localhost" if args.bind in ("127.0.0.1", "0.0.0.0", "") else args.bind
    fams = sorted(set(v[1] for v in fonts.values()))
    print("Sentinel-RT viz: telemetry on udp://%s:%d" % (args.bind, udp.port))
    print("Sentinel-RT viz: fonts: %s" % (", ".join(fams) if fams else "system fallback"))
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


# --------------------------------------------------------------------------
# Page (vanilla HTML/CSS/JS, no external resources)
# --------------------------------------------------------------------------

PAGE = r"""<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Sentinel-RT &middot; safety supervisor</title>
<style>
/*__FONTFACE__*/
:root{
  color-scheme:dark;
  --page:#0d0d0d; --surface:#1a1a19; --surface-2:#222220;
  --ink:#f0efec; --ink-2:#c3c2b7; --muted:#898781;
  --grid:#2c2c2a; --axis:#383835; --ring:rgba(255,255,255,0.10);
  --series:#3987e5;
  --good:#0ca30c; --warning:#fab219; --serious:#ec835a; --critical:#d03b3b;
  --neutral:#6b6a65;
  --f-head:'Instrument Serif',Georgia,'Times New Roman',serif;
  --f-ui:'Geist',system-ui,-apple-system,'Segoe UI',Roboto,sans-serif;
  --f-num:'Geist Mono',ui-monospace,SFMono-Regular,Menlo,Consolas,monospace;
}
*{box-sizing:border-box}
html,body{margin:0;background:var(--page);color:var(--ink);font:16px/1.4 var(--f-ui)}
body{min-height:100vh;display:flex;flex-direction:column;padding:18px 24px 20px;gap:16px}
.num{font-family:var(--f-num);font-variant-numeric:tabular-nums}
header{display:flex;align-items:baseline;gap:18px}
header h1{font:400 40px/1 var(--f-head);margin:0;letter-spacing:.01em}
header .sub{color:var(--muted);font-size:15px}
header .spacer{flex:1}
.link{display:flex;align-items:center;gap:10px;font-size:15px;color:var(--ink-2);
  padding:6px 14px;border-radius:999px;border:1px solid var(--ring);background:var(--surface)}
.link .dot{width:10px;height:10px;border-radius:50%;background:var(--good)}
.link.down{color:var(--ink);border-color:var(--critical);background:#2a1414}
.link.down .dot{background:var(--critical)}
main{flex:1;display:grid;gap:16px;grid-template-columns:400px minmax(0,1fr) minmax(0,1fr);
  grid-template-rows:minmax(330px,41vh) minmax(250px,28vh) minmax(220px,1fr)}
.card{background:var(--surface);border:1px solid var(--ring);border-radius:12px;padding:14px 16px;
  min-height:0;min-width:0;display:flex;flex-direction:column;position:relative}
.card h2{font:400 24px/1.1 var(--f-head);margin:0 0 8px;display:flex;align-items:baseline;gap:12px}
.card h2 small{font:13px var(--f-ui);color:var(--muted)}
.canvas-wrap{flex:1;min-height:0;position:relative}
canvas{position:absolute;inset:0;width:100%;height:100%;display:block}
#sidebar{grid-row:1 / span 3;gap:14px;overflow:auto}
main.stale .live{opacity:.45;transition:opacity .3s}
/* state badge */
.badge{border-radius:10px;padding:16px 18px;display:flex;align-items:center;gap:16px;
  border:2px solid var(--neutral);background:var(--surface-2);color:var(--ink)}
.badge .icon{font-size:30px;line-height:1;width:40px;text-align:center;font-family:system-ui,sans-serif}
.badge .word{font:600 46px/1 var(--f-ui);letter-spacing:.02em}
.badge .note{font-size:14px;margin-top:6px;opacity:.9}
.badge.s-RUN{border-color:var(--good)} .badge.s-RUN .icon{color:var(--good)}
.badge.s-DEGRADED{background:var(--warning);border-color:var(--warning);color:#0b0b0b}
.badge.s-HOLD{background:var(--serious);border-color:var(--serious);color:#0b0b0b}
.badge.s-SAFE_STOP{background:var(--critical);border-color:var(--critical);color:#fff}
.badge.s-ESTOP{background:var(--critical);border-color:#fff;color:#fff;
  box-shadow:0 0 0 4px var(--critical);animation:pulse 1.2s ease-in-out infinite}
@keyframes pulse{50%{box-shadow:0 0 0 10px rgba(208,59,59,.35)}}
@media (prefers-reduced-motion:reduce){.badge.s-ESTOP{animation:none}}
dl.kv{display:grid;grid-template-columns:auto 1fr;gap:4px 14px;margin:0;font-size:15px}
dl.kv dt{color:var(--muted)} dl.kv dd{margin:0;color:var(--ink)}
.section-title{font:400 20px/1 var(--f-head);color:var(--ink);margin:4px 0 6px}
table{border-collapse:collapse;width:100%}
.rules td{padding:3px 0;font-size:15px;border-bottom:1px solid var(--grid)}
.rules td:last-child{text-align:right}
.lvl{display:inline-flex;align-items:center;gap:8px}
.lvl i{width:10px;height:10px;border-radius:50%;display:inline-block;background:var(--neutral)}
.joints td{font-size:14px;padding:3px 0;vertical-align:middle}
.jbar{position:relative;height:6px;background:var(--grid);border-radius:3px;width:100%}
.jbar b{position:absolute;top:-3px;width:4px;height:12px;border-radius:2px;background:var(--ink-2);margin-left:-2px}
.stats{display:flex;gap:22px;font-size:15px;color:var(--ink-2);margin:0 0 4px;flex-wrap:wrap}
.stats b{color:var(--ink);font-weight:500}
.foot{color:var(--muted);font-size:12px}
/* event log */
#logcard{grid-column:2 / span 2}
.log{overflow:auto;flex:1;min-height:0}
.log table{font-size:15px}
.log th{position:sticky;top:0;background:var(--surface);text-align:left;font-weight:500;
  color:var(--muted);font-size:13px;padding:4px 10px 6px 0;border-bottom:1px solid var(--axis)}
.log td{padding:4px 10px 4px 0;border-bottom:1px solid var(--grid);white-space:nowrap}
.log td.r,.log th.r{text-align:right}
.log tr.new td{background:rgba(57,135,229,.10)}
.empty{color:var(--muted);font-size:15px;padding:10px 0}
@media (max-width:1600px){main{grid-template-columns:330px minmax(0,1fr) minmax(0,1fr)}
  .card h2 small{display:none}.stats{gap:12px;font-size:14px}.badge .word{font-size:38px}}
#tip{position:fixed;pointer-events:none;background:var(--surface-2);border:1px solid var(--ring);
  border-radius:8px;padding:8px 10px;font-size:13px;display:none;z-index:9;box-shadow:0 4px 18px #0008}
#tip b{font:600 16px var(--f-num);display:block}
#tip span{color:var(--ink-2)}
</style>
</head>
<body>
<header>
  <h1>Sentinel-RT</h1>
  <span class="sub">Safety supervisor &middot; 3-DOF teleoperated arm &middot; QNX 8.0</span>
  <span class="spacer"></span>
  <span class="sub num" id="tclock"></span>
  <span class="link" id="link"><span class="dot"></span><span id="linktext">waiting for telemetry</span></span>
</header>
<main id="main">
  <section class="card" id="sidebar">
    <div class="badge live" id="badge"><div class="icon" id="bicon">&#9675;</div>
      <div><div class="word" id="bword">&mdash;</div><div class="note" id="bnote">no state received</div></div></div>
    <dl class="kv live">
      <dt>Demand</dt><dd id="demand">&mdash;</dd>
      <dt>Latched</dt><dd id="latched">&mdash;</dd>
      <dt>Cause</dt><dd id="cause">&mdash;</dd>
      <dt>Arm mode</dt><dd id="armmode">&mdash;</dd>
      <dt>Teleop age</dt><dd class="num" id="tage">&mdash;</dd>
      <dt>Control age</dt><dd class="num" id="cage">&mdash;</dd>
      <dt>Vessel distance</dt><dd class="num" id="vdist">&mdash;</dd>
    </dl>
    <div class="live">
      <div class="section-title">Rules</div>
      <table class="rules"><tbody id="rules"></tbody></table>
    </div>
    <div class="live">
      <div class="section-title">Joints</div>
      <table class="joints"><tbody id="joints"></tbody></table>
    </div>
    <div class="live">
      <div class="section-title">Arm loop</div>
      <dl class="kv">
        <dt>Overruns</dt><dd class="num" id="overruns">&mdash;</dd>
        <dt>Jitter max</dt><dd class="num" id="jitter">&mdash;</dd>
        <dt>Ticks</dt><dd class="num" id="ticks">&mdash;</dd>
      </dl>
    </div>
    <div class="foot num" id="counters"></div>
  </section>

  <section class="card"><h2>Side view <small>radial distance r = &radic;(x&sup2;+y&sup2;) vs height z, metres</small></h2>
    <div class="canvas-wrap live"><canvas id="side"></canvas></div></section>
  <section class="card"><h2>Top view <small>x vs y, metres</small></h2>
    <div class="canvas-wrap live"><canvas id="top"></canvas></div></section>

  <section class="card"><h2>Reaction latency <small>detection &rarr; stop command acknowledged by the arm</small></h2>
    <div class="stats num" id="lat-stats"></div>
    <div class="canvas-wrap"><canvas id="hist-lat"></canvas></div></section>
  <section class="card"><h2>Timer lateness <small>deadline timer fire vs deadline (timer-driven events)</small></h2>
    <div class="stats num" id="late-stats"></div>
    <div class="canvas-wrap"><canvas id="hist-late"></canvas></div></section>

  <section class="card" id="logcard"><h2>Event log <small id="logcount">newest first</small></h2>
    <div class="log"><table>
      <thead><tr><th>t (s)</th><th>Transition</th><th>Cause</th><th class="r">Value</th>
        <th>Command</th><th>Ack</th><th class="r">Latency</th><th class="r">Timer late</th></tr></thead>
      <tbody id="events"></tbody></table>
      <div class="empty" id="noevents">No events yet.</div></div></section>
</main>
<div id="tip"></div>
<script>
"use strict";
const API = "/api/state";
const css = n => getComputedStyle(document.documentElement).getPropertyValue(n).trim();
const C = {};
["--surface","--ink","--ink-2","--muted","--grid","--axis","--series","--good","--warning",
 "--serious","--critical","--neutral"].forEach(k => C[k.slice(2)] = css(k));
const LEVEL = {RUN:"good", DEGRADED:"warning", HOLD:"serious", SAFE_STOP:"critical", ESTOP:"critical",
  SLOW:"warning", STOP:"critical"};
const ICON = {RUN:"●", DEGRADED:"▲", HOLD:"❚❚", SAFE_STOP:"■", ESTOP:"✖"};
const NOTE = {RUN:"Nominal: teleoperation enabled", DEGRADED:"Degraded: arm speed limited",
  HOLD:"Hold: arm holding position", SAFE_STOP:"Safe stop: arm braked",
  ESTOP:"Emergency stop: latched, operator reset required"};
const levelColor = s => C[LEVEL[s]] || C.neutral;
const $ = id => document.getElementById(id);
const fin = v => typeof v === "number" && isFinite(v);
const fmt = (v, d) => fin(v) ? v.toFixed(d) : "—";
function fmtUs(v) {
  if (!fin(v)) return "—";
  if (v >= 1000) return (v / 1000).toFixed(v >= 10000 ? 1 : 2) + " ms";
  return v.toFixed(v >= 100 ? 0 : 1) + " µs";
}
function setText(id, t) { const e = $(id); if (e.textContent !== t) e.textContent = t; }

/* ---------- canvas helpers ---------- */
function prep(cv) {
  const r = cv.getBoundingClientRect(), dpr = window.devicePixelRatio || 1;
  const w = Math.max(1, Math.round(r.width * dpr)), h = Math.max(1, Math.round(r.height * dpr));
  if (cv.width !== w || cv.height !== h) { cv.width = w; cv.height = h; }
  const g = cv.getContext("2d");
  g.setTransform(dpr, 0, 0, dpr, 0, 0);
  g.clearRect(0, 0, r.width, r.height);
  return [g, r.width, r.height];
}
function alpha(hex, a) {
  const n = parseInt(hex.slice(1), 16);
  return `rgba(${n >> 16},${(n >> 8) & 255},${n & 255},${a})`;
}

/* ---------- arm views ---------- */
const v3 = a => Array.isArray(a) && a.length >= 3 && a.slice(0, 3).every(fin) ? a : null;
const dist = (a, b) => Math.hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
let reach = 0.7;

function drawView(cv, st, trail, mode) {
  const [g, W, H] = prep(cv);
  const base = v3(st && st.base) || [0, 0, 0], sh = v3(st && st.shoulder);
  const el = v3(st && st.elbow), tip = v3(st && st.tip);
  if (sh && el && tip) reach = Math.max(0.2, dist(sh, el) + dist(el, tip));
  const proj = p => mode === "side" ? [Math.hypot(p[0], p[1]), p[2]] : [p[0], p[1]];
  // world window: auto-fit around arm + vessel (+ warn ring) + trail, eased so it doesn't jump
  let bx0 = 0, bx1 = 0, by0 = 0, by1 = 0;
  const grow = (p, r) => { const [u, v] = proj(p); r = r || 0;
    bx0 = Math.min(bx0, u - r); bx1 = Math.max(bx1, u + r); by0 = Math.min(by0, v - r); by1 = Math.max(by1, v + r); };
  [base, sh, el, tip].forEach(p => p && grow(p));
  trail.forEach(p => v3(p) && grow(p));
  const nf0 = st && st.nofly, c0 = nf0 && v3(nf0.c);
  if (c0) grow(c0, Math.max(nf0.warn || 0, nf0.hold || 0, nf0.r || 0));
  if (!(sh && el && tip)) { const R = reach; if (mode === "side") { bx1 = R; by1 = 0.3 + R; } else { bx0 = by0 = -R; bx1 = by1 = R; } }
  const m = Math.max(0.05, 0.12 * Math.max(bx1 - bx0, by1 - by0, 0.3));
  const want = [bx0 - m, bx1 + m, by0 - m, by1 + m];
  if (!cv._box) cv._box = want;
  else cv._box = cv._box.map((b, i) => b + (want[i] - b) * 0.15);
  let [x0, x1, y0, y1] = cv._box;
  const pad = {l: 44, r: 12, t: 10, b: 26};
  const s = Math.min((W - pad.l - pad.r) / (x1 - x0), (H - pad.t - pad.b) / (y1 - y0));
  // equal aspect: grow the window evenly to fill the panel
  const ex = (W - pad.l - pad.r) / s - (x1 - x0), ey = (H - pad.t - pad.b) / s - (y1 - y0);
  x0 -= ex / 2; x1 += ex / 2; y0 -= ey / 2; y1 += ey / 2;
  const ox = pad.l, oy = pad.t;
  const X = u => ox + (u - x0) * s, Y = v => oy + (y1 - v) * s;
  const label = (t, x, y) => { g.lineWidth = 4; g.lineJoin = "round"; g.strokeStyle = C.surface;
    g.strokeText(t, x, y); g.fillText(t, x, y); };
  const tick = u => (Math.abs(u) < 1e-9 ? 0 : u).toFixed(step < 0.1 || step === 0.25 ? 2 : 1);
  const P = p => { const [u, v] = proj(p); return [X(u), Y(v)]; };

  // grid (0.1 m), solid hairlines
  g.lineWidth = 1; g.font = "12px " + css("--f-num"); g.fillStyle = C.muted;
  const step = [0.05, 0.1, 0.2, 0.25, 0.5, 1, 2, 5].find(v => v * s >= 46) || 5;
  g.textAlign = "center"; g.textBaseline = "top";
  for (let u = Math.ceil(x0 / step) * step; u <= x1 + 1e-9; u += step) {
    g.strokeStyle = Math.abs(u) < 1e-9 ? C.axis : C.grid;
    g.beginPath(); g.moveTo(X(u) + .5, Y(y1)); g.lineTo(X(u) + .5, Y(y0)); g.stroke();
    g.fillText(tick(u), X(u), Y(y0) + 6);
  }
  g.textAlign = "right"; g.textBaseline = "middle";
  for (let v = Math.ceil(y0 / step) * step; v <= y1 + 1e-9; v += step) {
    g.strokeStyle = Math.abs(v) < 1e-9 ? C.axis : C.grid;
    g.beginPath(); g.moveTo(X(x0), Y(v) + .5); g.lineTo(X(x1), Y(v) + .5); g.stroke();
    g.fillText(tick(v), X(x0) - 6, Y(v));
  }
  g.textAlign = "left"; g.textBaseline = "top";
  g.fillText(mode === "side" ? "z" : "y", X(x0) + 4, Y(y1) + 2);
  g.textAlign = "right"; g.textBaseline = "bottom";
  g.fillText(mode === "side" ? "r" : "x", X(x1) - 4, Y(y0) - 2);
  if (mode === "side") { g.strokeStyle = C["ink-2"]; g.lineWidth = 2; g.beginPath(); g.moveTo(X(x0), Y(0)); g.lineTo(X(x1), Y(0)); g.stroke(); }

  // no-fly vessel
  const nf = st && st.nofly, c = nf && v3(nf.c);
  if (c) {
    const [cx, cy] = P(c), on = nf.enabled !== false;
    const ring = (rad, col, dash, w) => { if (!fin(rad) || rad <= 0) return;
      g.setLineDash(dash); g.strokeStyle = col; g.lineWidth = w;
      g.beginPath(); g.arc(cx, cy, rad * s, 0, 2 * Math.PI); g.stroke(); g.setLineDash([]); };
    ring(nf.warn, on ? C.warning : C.neutral, [6, 5], 1.5);
    ring(nf.hold, on ? C.serious : C.neutral, [3, 4], 1.5);
    if (fin(nf.r)) {
      g.fillStyle = alpha(on ? C.critical : C.neutral, 0.22);
      g.beginPath(); g.arc(cx, cy, nf.r * s, 0, 2 * Math.PI); g.fill();
      ring(nf.r, on ? C.critical : C.neutral, [], 2);
    }
    const lr = (fin(nf.warn) ? nf.warn : (nf.r || 0.04)) * s;
    g.fillStyle = C["ink-2"]; g.font = "13px " + css("--f-ui"); g.textAlign = "center"; g.textBaseline = "top";
    label(on ? "vessel (no-fly)" : "vessel (disabled)", cx, cy + lr + 4);
  }

  // trail: fading tip history
  const n = trail.length;
  for (let i = 1; i < n; i++) {
    const a = v3(trail[i - 1]), b = v3(trail[i]);
    if (!a || !b) continue;
    const [ax, ay] = P(a), [bx, by] = P(b);
    g.strokeStyle = alpha(C["ink-2"], 0.05 + 0.6 * (i / n));
    g.lineWidth = 2; g.lineCap = "round";
    g.beginPath(); g.moveTo(ax, ay); g.lineTo(bx, by); g.stroke();
  }

  // pedestal
  const [bx, by] = P(base);
  g.fillStyle = C.axis;
  if (mode === "side") g.fillRect(bx - 14, by - 4, 28, 8);
  else { g.beginPath(); g.arc(bx, by, 14, 0, 2 * Math.PI); g.fill(); }

  if (!(sh && el && tip)) {
    g.fillStyle = C.muted; g.font = "15px " + css("--f-ui"); g.textAlign = "center"; g.textBaseline = "middle";
    g.fillText("waiting for arm state", W / 2, H / 2); return;
  }
  const col = levelColor(st.state);
  const pts = [base, sh, el, tip].map(P);
  g.strokeStyle = col; g.lineWidth = 7; g.lineCap = "round"; g.lineJoin = "round";
  g.beginPath(); pts.forEach(([x, y], i) => i ? g.lineTo(x, y) : g.moveTo(x, y)); g.stroke();
  pts.forEach(([x, y], i) => {
    const r = i === 3 ? 7 : 6;
    g.fillStyle = C.surface; g.beginPath(); g.arc(x, y, r + 2, 0, 2 * Math.PI); g.fill();
    g.fillStyle = i === 3 ? C.ink : col; g.beginPath(); g.arc(x, y, r, 0, 2 * Math.PI); g.fill();
  });
  const [tx, ty] = pts[3];
  g.fillStyle = C.ink; g.font = "13px " + css("--f-num"); g.textAlign = "left"; g.textBaseline = "bottom";
  const lbl = mode === "side" ? `tip r ${Math.hypot(tip[0], tip[1]).toFixed(3)}  z ${tip[2].toFixed(3)}`
                              : `tip x ${tip[0].toFixed(3)}  y ${tip[1].toFixed(3)}`;
  const tw = g.measureText(lbl).width;
  label(lbl, Math.min(tx + 12, W - tw - 6), Math.max(ty - 10, 18));
}

/* ---------- histograms ---------- */
const hist = {};
const DECADES = [[1, "1 µs"], [10, "10 µs"], [100, "100 µs"], [1e3, "1 ms"], [1e4, "10 ms"], [1e5, "100 ms"]];
function drawHist(cv, h) {
  const [g, W, H] = prep(cv);
  const pad = {l: 40, r: 14, t: 26, b: 24};
  const pw = W - pad.l - pad.r, ph = H - pad.t - pad.b;
  const lo = Math.log10(h.edges[0]), hi = Math.log10(h.edges[h.edges.length - 1]);
  const X = v => pad.l + (Math.log10(Math.min(Math.max(v, h.edges[0]), h.edges[h.edges.length - 1])) - lo) / (hi - lo) * pw;
  const maxc = Math.max(1, ...h.counts);
  const nice = [1, 2, 5, 10, 20, 25, 50, 100, 200, 250, 500, 1000, 2000, 2500, 5000];
  const tickStep = nice.find(s => maxc / s <= 4) || 5000;
  const top = Math.ceil(maxc / tickStep) * tickStep;
  const Y = c => pad.t + ph - c / top * ph;
  g.font = "12px " + css("--f-num"); g.lineWidth = 1;
  g.textAlign = "right"; g.textBaseline = "middle"; g.fillStyle = C.muted;
  for (let c = 0; c <= top; c += tickStep) {
    g.strokeStyle = c === 0 ? C.axis : C.grid;
    g.beginPath(); g.moveTo(pad.l, Math.round(Y(c)) + .5); g.lineTo(pad.l + pw, Math.round(Y(c)) + .5); g.stroke();
    g.fillText(String(c), pad.l - 6, Y(c));
  }
  g.textAlign = "center"; g.textBaseline = "top";
  DECADES.forEach(([v, t]) => g.fillText(t, Math.min(Math.max(X(v), pad.l + 14), pad.l + pw - 20), pad.t + ph + 6));
  const rects = [];
  g.fillStyle = C.series;
  for (let i = 0; i < h.counts.length; i++) {
    const xa = X(h.edges[i]) + 1, xb = X(h.edges[i + 1]) - 1, w = Math.min(24, xb - xa);
    const xc = (xa + xb) / 2 - w / 2;
    rects.push([X(h.edges[i]), X(h.edges[i + 1]), i]);
    if (!h.counts[i]) continue;
    const y = Y(h.counts[i]), bh = pad.t + ph - y, r = Math.min(4, bh, w / 2);
    g.fillStyle = hist.hover && hist.hover.cv === cv && hist.hover.i === i ? alpha(C.series, 0.7) : C.series;
    g.beginPath(); g.moveTo(xc, pad.t + ph); g.lineTo(xc, y + r); g.arcTo(xc, y, xc + r, y, r);
    g.lineTo(xc + w - r, y); g.arcTo(xc + w, y, xc + w, y + r, r); g.lineTo(xc + w, pad.t + ph); g.closePath(); g.fill();
  }
  cv._rects = rects; cv._h = h;
  if (!h.n) {
    g.fillStyle = C.muted; g.font = "15px " + css("--f-ui"); g.textAlign = "center"; g.textBaseline = "middle";
    g.fillText("no samples yet", pad.l + pw / 2, pad.t + ph / 2); return;
  }
  // percentile markers: hairline + short tag at staggered heights so tags never collide
  const marks = [["p50", h.p50], ["p99", h.p99], ["max", h.max]].filter(m => fin(m[1]));
  g.font = "12px " + css("--f-num"); g.textBaseline = "bottom";
  let lastRight = -1e9, row = 0;
  marks.forEach(([name, v]) => {
    const x = Math.round(X(v)) + .5;
    g.strokeStyle = C.ink; g.lineWidth = 1; g.setLineDash([]);
    g.beginPath(); g.moveTo(x, pad.t + ph); g.lineTo(x, pad.t - 6); g.stroke();
    const w = g.measureText(name).width;
    let tx = x + 4; if (tx + w > W - 2) tx = x - 4 - w;
    row = tx < lastRight + 4 ? row + 1 : 0;
    g.fillStyle = C.ink; g.textAlign = "left";
    g.fillText(name, tx, pad.t - 8 + row * 14);
    lastRight = tx + w;
  });
}
const tipEl = $("tip");
function bindHover(cv, label) {
  cv.parentElement.addEventListener("pointermove", ev => {
    const r = cv.getBoundingClientRect(), x = ev.clientX - r.left;
    const hit = (cv._rects || []).find(([a, b]) => x >= a && x < b);
    if (!hit || !cv._h) { tipEl.style.display = "none"; hist.hover = null; return; }
    const i = hit[2], h = cv._h, n = h.counts.length;
    const lo = i === 0 ? "≤ " + fmtUs(h.edges[1]) : fmtUs(h.edges[i]);
    const range = i === 0 ? lo : i === n - 1 ? "≥ " + fmtUs(h.edges[i]) : `${fmtUs(h.edges[i])} – ${fmtUs(h.edges[i + 1])}`;
    tipEl.textContent = "";
    const b = document.createElement("b"); b.textContent = h.counts[i] + (h.counts[i] === 1 ? " event" : " events");
    const s = document.createElement("span"); s.textContent = label + " " + range;
    tipEl.append(b, s); tipEl.style.display = "block";
    tipEl.style.left = Math.min(ev.clientX + 14, innerWidth - 220) + "px"; tipEl.style.top = (ev.clientY + 14) + "px";
    hist.hover = {cv, i};
  });
  cv.parentElement.addEventListener("pointerleave", () => { tipEl.style.display = "none"; hist.hover = null; });
}
bindHover($("hist-lat"), "latency"); bindHover($("hist-late"), "lateness");
function statsLine(id, h, extra) {
  const e = $(id); e.textContent = "";
  const add = (k, v) => { const sp = document.createElement("span"); sp.append(k + " ");
    const b = document.createElement("b"); b.textContent = v; sp.append(b); e.append(sp); };
  add("n", String(h.n)); add("p50", fmtUs(h.p50)); add("p99", fmtUs(h.p99)); add("max", fmtUs(h.max));
  if (extra) { const sp = document.createElement("span"); sp.textContent = extra; sp.style.color = C.muted; e.append(sp); }
}

/* ---------- DOM panels ---------- */
function lvlCell(td, v) {
  td.textContent = "";
  const s = document.createElement("span"); s.className = "lvl";
  const i = document.createElement("i"); i.style.background = levelColor(v);
  s.append(i, document.createTextNode(v == null ? "—" : String(v))); td.append(s);
}
const RULES = ["teleop_stale", "ctrl_heartbeat", "joint_limit", "joint_velocity", "nofly_zone", "operator"];
function renderSidebar(st) {
  const state = st && st.state != null ? String(st.state) : null;
  const b = $("badge");
  b.className = "badge live" + (state ? " s-" + state : "");
  setText("bicon", ICON[state] || "○");
  setText("bword", state ? state.replace("_", " ") : "—");
  setText("bnote", state ? (NOTE[state] || "Unknown state") : "no state received");
  setText("demand", st && st.demand != null ? String(st.demand) : "—");
  setText("latched", st && st.latched != null ? String(st.latched) : "—");
  setText("cause", st && st.cause != null ? String(st.cause) : "—");
  setText("armmode", st && st.arm_mode != null ? String(st.arm_mode) : "—");
  setText("tage", st && fin(st.teleop_age_ms) ? st.teleop_age_ms.toFixed(1) + " ms" : "—");
  setText("cage", st && fin(st.ctrl_age_ms) ? st.ctrl_age_ms.toFixed(1) + " ms" : "—");
  const nf = st && st.nofly;
  setText("vdist", nf && fin(nf.dist) ? (nf.dist * 1000).toFixed(1) + " mm" + (nf.enabled === false ? " (disabled)" : "") : "—");
  // rules
  const rules = (st && st.rules) || {};
  const names = RULES.concat(Object.keys(rules).filter(k => !RULES.includes(k)));
  const tb = $("rules");
  while (tb.rows.length < names.length) { const tr = tb.insertRow(); tr.insertCell(); tr.insertCell(); }
  names.forEach((k, i) => { const tr = tb.rows[i]; tr.cells[0].textContent = k; lvlCell(tr.cells[1], rules[k]); });
  // joints
  const q = (st && st.q) || [], qd = (st && st.qd) || [], lim = (st && st.limits) || {};
  const jt = $("joints");
  for (let j = 0; j < 3; j++) {
    if (jt.rows.length <= j) { const tr = jt.insertRow(); for (let k = 0; k < 4; k++) tr.insertCell();
      tr.cells[0].textContent = "q" + j; tr.cells[0].style.color = C.muted; tr.cells[0].style.width = "28px";
      tr.cells[1].className = "num"; tr.cells[1].style.width = "78px"; tr.cells[2].className = "num"; tr.cells[2].style.width = "92px";
      tr.cells[3].innerHTML = '<div class="jbar"><b></b></div>'; }
    const tr = jt.rows[j];
    tr.cells[1].textContent = fin(q[j]) ? q[j].toFixed(3) : "—";
    tr.cells[2].textContent = fin(qd[j]) ? (qd[j] >= 0 ? "+" : "") + qd[j].toFixed(2) + "/s" : "";
    const mn = (lim.q_min || [])[j], mx = (lim.q_max || [])[j], mk = tr.cells[3].querySelector("b");
    if (fin(mn) && fin(mx) && mx > mn && fin(q[j])) {
      const f = Math.min(1, Math.max(0, (q[j] - mn) / (mx - mn)));
      mk.style.left = (f * 100) + "%"; mk.style.display = "";
      mk.style.background = f < 0.05 || f > 0.95 ? C.serious : C["ink-2"];
      tr.cells[3].title = `limits ${mn} … ${mx} rad`;
    } else mk.style.display = "none";
  }
  const arm = (st && st.arm) || {};
  setText("overruns", fin(arm.overruns) ? String(arm.overruns) : "—");
  setText("jitter", fin(arm.jitter_max_us) ? fmtUs(arm.jitter_max_us) : "—");
  setText("ticks", fin(arm.ticks) ? arm.ticks.toLocaleString("en-US") : "—");
  setText("tclock", st && fin(st.t) ? "target t = " + st.t.toFixed(3) + " s" : "");
}
let lastEvKey = "";
function renderEvents(evs, total) {
  const key = evs.length + ":" + total + ":" + (evs[0] ? evs[0].id + "/" + evs[0].t : "");
  if (key === lastEvKey) return;
  const fresh = lastEvKey !== "";
  lastEvKey = key;
  const tb = $("events"); tb.textContent = "";
  $("noevents").style.display = evs.length ? "none" : "";
  setText("logcount", `newest first · showing ${evs.length} of ${total}`);
  const now = Date.now() / 1000;
  evs.forEach(e => {
    const tr = tb.insertRow();
    if (fresh && fin(e.rx_wall) && now - e.rx_wall < 3) tr.className = "new";
    const td = (txt, cls) => { const c = tr.insertCell(); c.textContent = txt; if (cls) c.className = cls; return c; };
    td(fin(e.t) ? e.t.toFixed(3) : "—", "num");
    const c = tr.insertCell(); const s = document.createElement("span"); s.className = "lvl";
    const i1 = document.createElement("i"); i1.style.background = levelColor(e.from);
    const i2 = document.createElement("i"); i2.style.background = levelColor(e.to);
    s.append(i1, document.createTextNode(String(e.from ?? "?") + " → "), i2, document.createTextNode(String(e.to ?? "?")));
    c.append(s);
    td(String(e.cause ?? "—"));
    td(fin(e.value) ? e.value.toFixed(2) + (e.unit ? " " + e.unit : "") : "—", "num r");
    td(String(e.cmd ?? "—"));
    td(e.ack === true ? "✓ yes" : e.ack === false ? "✗ no" : "—");
    td(fin(e.latency_us) && e.latency_us >= 0 ? fmtUs(e.latency_us) : "—", "num r");
    td(fin(e.timer_late_us) && e.timer_late_us >= 0 ? fmtUs(e.timer_late_us) : "—", "num r");
  });
}

/* ---------- loop ---------- */
let snap = null, failCount = 0;
function render() {
  const s = snap;
  const st = s && s.state, trail = (s && s.trail) || [];
  drawView($("side"), st, trail, "side");
  drawView($("top"), st, trail, "top");
  if (!s) return;
  renderSidebar(st);
  drawHist($("hist-lat"), s.latency);
  drawHist($("hist-late"), s.timer_late);
  const tl = st && st.lat_us;
  statsLine("lat-stats", s.latency, tl && fin(tl.p99) ? `target: n ${tl.n} · p99 ${fmtUs(tl.p99)}` : "");
  statsLine("late-stats", s.timer_late, "");
  renderEvents(s.events || [], s.counters ? s.counters.event_msgs : 0);
  const c = s.counters || {};
  setText("counters", `rx ${c.datagrams} datagrams · ${c.state_msgs} state · ${c.event_msgs} events · ` +
    `${c.lines_bad} bad · seq gaps ${c.seq_gaps}` + (c.source ? ` · from ${c.source}` : ""));
}
function setLink(ok, text) {
  $("link").classList.toggle("down", !ok); setText("linktext", text);
  $("main").classList.toggle("stale", !ok);
}
async function poll() {
  try {
    const r = await fetch(API, {cache: "no-store"});
    snap = await r.json(); failCount = 0;
    if (snap.age_s == null) setLink(false, "no telemetry yet · waiting on UDP");
    else if (!snap.connected) setLink(false, `NO TELEMETRY · last packet ${snap.age_s.toFixed(1)} s ago`);
    else setLink(true, `live · ${(snap.age_s * 1000).toFixed(0)} ms`);
  } catch (e) {
    if (++failCount > 3) setLink(false, "dashboard server unreachable");
  }
  requestAnimationFrame(render);
  setTimeout(poll, 50);
}
addEventListener("resize", () => requestAnimationFrame(render));
poll();
</script>
</body>
</html>
"""

if __name__ == "__main__":
    sys.exit(main())
