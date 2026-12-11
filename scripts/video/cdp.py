"""Minimal Chrome DevTools Protocol screenshotter (Python stdlib only).

One headless Chrome with its own --user-data-dir and --remote-debugging-port,
N tabs driven in parallel over a tiny WebSocket client. Used instead of
`google-chrome --screenshot` because concurrent one-shot Chromes on a shared
default profile get forwarded to whichever Chrome already runs (and can hang).

    with Browser(tabs=6) as b:
        b.shoot_many([(url, out_png, w, h), ...])
"""
import base64
import concurrent.futures as cf
import json
import os
import shutil
import socket
import struct
import subprocess
import tempfile
import time
import urllib.request

CHROME = shutil.which("google-chrome") or shutil.which("chromium") or "google-chrome"


class WS:
    def __init__(self, url, timeout=60):
        assert url.startswith("ws://")
        hostport, path = url[5:].split("/", 1)
        host, port = hostport.split(":")
        self.s = socket.create_connection((host, int(port)), timeout=timeout)
        key = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall(("GET /%s HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                        "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n" % (path, hostport, key)).encode())
        buf = b""
        while b"\r\n\r\n" not in buf:
            chunk = self.s.recv(4096)
            if not chunk:
                raise IOError("websocket handshake failed")
            buf += chunk
        head, self.buf = buf.split(b"\r\n\r\n", 1)
        if b" 101 " not in head.split(b"\r\n")[0]:
            raise IOError("websocket handshake: " + head.split(b"\r\n")[0].decode())

    def send(self, text):
        data = text.encode()
        n = len(data)
        hdr = bytes([0x81])
        if n < 126:
            hdr += bytes([0x80 | n])
        elif n < 65536:
            hdr += bytes([0x80 | 126]) + struct.pack(">H", n)
        else:
            hdr += bytes([0x80 | 127]) + struct.pack(">Q", n)
        mask = os.urandom(4)
        self.s.sendall(hdr + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(data)))

    def _read(self, n):
        while len(self.buf) < n:
            chunk = self.s.recv(1 << 20)
            if not chunk:
                raise IOError("websocket closed")
            self.buf += chunk
        out, self.buf = self.buf[:n], self.buf[n:]
        return out

    def recv(self):
        msg = b""
        while True:
            b0, b1 = self._read(2)
            n = b1 & 0x7F
            if n == 126:
                n = struct.unpack(">H", self._read(2))[0]
            elif n == 127:
                n = struct.unpack(">Q", self._read(8))[0]
            if b1 & 0x80:
                mask = self._read(4)
                payload = bytes(b ^ mask[i % 4] for i, b in enumerate(self._read(n)))
            else:
                payload = self._read(n)
            op = b0 & 0x0F
            if op == 0x8:
                raise IOError("websocket closed by peer")
            if op in (0x9, 0xA):
                continue
            msg += payload
            if b0 & 0x80:
                return msg.decode()

    def close(self):
        try:
            self.s.close()
        except OSError:
            pass


class Tab:
    def __init__(self, ws_url):
        self.ws = WS(ws_url)
        self.id = 0
        self.events = []

    def call(self, method, **params):
        self.id += 1
        mid = self.id
        self.ws.send(json.dumps({"id": mid, "method": method, "params": params}))
        while True:
            m = json.loads(self.ws.recv())
            if m.get("id") == mid:
                if "error" in m:
                    raise IOError("%s: %s" % (method, m["error"]))
                return m.get("result", {})
            self.events.append(m)

    def wait_event(self, name, timeout=30):
        t_end = time.time() + timeout
        while time.time() < t_end:
            for i, m in enumerate(self.events):
                if m.get("method") == name:
                    del self.events[: i + 1]
                    return m
            self.events.append(json.loads(self.ws.recv()))
        raise IOError("timeout waiting for " + name)

    def shoot(self, url, out, w, h, settle=0.35):
        self.call("Emulation.setDeviceMetricsOverride", width=w, height=h, deviceScaleFactor=1, mobile=False)
        self.events = []
        self.call("Page.navigate", url=url)
        self.wait_event("Page.loadEventFired")
        # fonts loaded, two frames painted, then a short settle for the dashboard's first tick
        self.call("Runtime.evaluate", awaitPromise=True, expression=(
            "document.fonts.ready.then(()=>new Promise(r=>requestAnimationFrame(()=>requestAnimationFrame(r))))"))
        time.sleep(settle)
        self.call("Runtime.evaluate", awaitPromise=True, expression=(
            "document.fonts.ready.then(()=>new Promise(r=>requestAnimationFrame(()=>requestAnimationFrame(r))))"))
        r = self.call("Page.captureScreenshot", format="png",
                      clip={"x": 0, "y": 0, "width": w, "height": h, "scale": 1}, captureBeyondViewport=False)
        tmp = out + ".part"
        with open(tmp, "wb") as f:
            f.write(base64.b64decode(r["data"]))
        os.replace(tmp, out)


class Browser:
    """N independent headless Chromes (own profile and DevTools port each), one
    page each: a single Chrome with several tabs only paints the active one."""

    def __init__(self, tabs=6, log=print):
        self.ntabs = tabs
        self.log = log
        self.procs = []
        self.profs = []
        self.tabs = []

    @staticmethod
    def _free_port():
        s = socket.socket()
        s.bind(("127.0.0.1", 0))
        p = s.getsockname()[1]
        s.close()
        return p

    def _launch(self):
        port = self._free_port()
        prof = tempfile.mkdtemp(prefix="srt-video-chrome-", dir="/tmp")
        self.profs.append(prof)
        proc = subprocess.Popen([CHROME, "--headless=new", "--no-sandbox", "--disable-gpu", "--hide-scrollbars",
                                 "--allow-file-access-from-files", "--user-data-dir=" + prof,
                                 "--remote-debugging-port=%d" % port, "--no-first-run",
                                 "--disable-extensions", "--disable-background-networking",
                                 "--disable-component-update", "--force-color-profile=srgb",
                                 "--disable-renderer-backgrounding", "--disable-background-timer-throttling",
                                 "--disable-backgrounding-occluded-windows",
                                 "--window-size=1920,1080", "about:blank"],
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        self.procs.append(proc)
        base = "http://127.0.0.1:%d" % port
        opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
        for _ in range(300):
            try:
                pages = [x for x in json.loads(opener.open(base + "/json/list", timeout=1).read())
                         if x.get("type") == "page"]
                if pages:
                    break
            except Exception:
                pass
            time.sleep(0.1)
        else:
            raise SystemExit("chrome DevTools endpoint did not come up")
        t = Tab(pages[0]["webSocketDebuggerUrl"])
        t.call("Page.enable")
        t.call("Emulation.setEmulatedMedia", features=[{"name": "prefers-reduced-motion", "value": "reduce"}])
        return t

    def __enter__(self):
        try:
            for _ in range(self.ntabs):
                self.tabs.append(self._launch())
        except BaseException:
            self.__exit__()
            raise
        return self

    def __exit__(self, *a):
        for t in self.tabs:
            t.ws.close()
        for proc in self.procs:
            proc.kill()             # only the Chromes we started
            proc.wait()
        for prof in self.profs:
            shutil.rmtree(prof, ignore_errors=True)

    def shoot_many(self, jobs, settle=0.35):
        """jobs: (url, out, w, h). Splits them over the tabs."""
        if not jobs:
            return
        t0 = time.time()
        n = len(self.tabs)
        done = [0]

        def run(i):
            for url, out, w, h in jobs[i::n]:
                for attempt in range(3):
                    try:
                        self.tabs[i].shoot(url, out, w, h, settle)
                        break
                    except Exception as e:      # noqa: BLE001
                        if attempt == 2:
                            raise
                        self.log("  retry %s (%s)" % (out, e))
                done[0] += 1
                if done[0] % 100 == 0:
                    self.log("  %d/%d screenshots (%.0f s)" % (done[0], len(jobs), time.time() - t0))

        with cf.ThreadPoolExecutor(n) as ex:
            list(ex.map(run, range(n)))
        self.log("  %d screenshots in %.0f s" % (len(jobs), time.time() - t0))
