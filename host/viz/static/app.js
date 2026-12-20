/* Sentinel-RT dashboard: polls /api/state (20 Hz) and renders. No libraries. */
"use strict";

const STATES = ["RUN", "DEGRADED", "HOLD", "SAFE_STOP", "ESTOP"];
const NICE = { RUN: "Run", DEGRADED: "Degraded", HOLD: "Hold", SAFE_STOP: "Safe stop", ESTOP: "E-stop" };
const MEANING = {
  RUN: "teleoperation normal",
  DEGRADED: "slowed: a link or limit is close",
  HOLD: "arm holds position",
  SAFE_STOP: "motors off, brakes on",
  ESTOP: "emergency stop",
};
const CAUSE = {
  teleop_stale: "teleop link silent",
  ctrl_heartbeat: "controller heartbeat late",
  joint_limit: "joint limit",
  joint_velocity: "joint velocity",
  nofly_zone: "vessel no-fly zone",
  arm_no_ack: "arm did not apply a command",
  operator: "operator",
  none: "",
};
const SVGNS = "http://www.w3.org/2000/svg";
const $ = (id) => document.getElementById(id);
const stVar = (s) => `var(--st-${STATES.includes(s) ? s : "NONE"})`;
const esc = (t) => String(t).replace(/[&<>"]/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;" })[c]);
const remPx = () => parseFloat(getComputedStyle(document.documentElement).fontSize) || 16;

function el(tag, attrs, parent) {
  const e = document.createElementNS(SVGNS, tag);
  for (const k in attrs) e.setAttribute(k, attrs[k]);
  if (parent) parent.appendChild(e);
  return e;
}
function text(parent, t, attrs) { const e = el("text", attrs, parent); e.textContent = t; return e; }
/* value and unit separately, so the numerals can be large and the unit small */
function usParts(us) {
  if (us == null || !isFinite(us)) return ["-", ""];
  if (us < 1000) return [us.toFixed(us < 10 ? 1 : 0), "µs"];
  if (us < 1e6) return [(us / 1000).toFixed(us < 1e4 ? 2 : 1), "ms"];
  return [(us / 1e6).toFixed(2), "s"];
}
function fmtUs(us) { const [v, u] = usParts(us); return u ? v + " " + u : v; }
function fmtDur(s) {
  if (s == null || !isFinite(s)) return "-";
  if (s < 60) return s.toFixed(1) + " s";
  const m = Math.floor(s / 60);
  return m + " min " + Math.floor(s % 60) + " s";
}
function fmtCount(n) {
  if (n == null || !isFinite(n)) return "-";
  if (n < 10000) return String(n);
  if (n < 1e6) return (n / 1000).toFixed(n < 1e5 ? 1 : 0) + "k";
  return (n / 1e6).toFixed(1) + "M";
}
/* width of a chart label in the page's own font (Dune Rise is far wider than a
 * mono face, so a per-character guess would let labels run into each other) */
const measurer = document.createElement("canvas").getContext("2d");
function textW(t, px) {
  measurer.font = `${px}px "Dune Rise", "Geist Mono", monospace`;
  return measurer.measureText(t).width;
}
function restart(node, cls) { // re-trigger a CSS animation
  node.classList.remove(cls);
  void node.offsetWidth;
  node.classList.add(cls);
}

/* ---------------- page flags ---------------- */
const params = new URLSearchParams(location.search);
// the server sets data-kiosk / data-mode; this only covers a page opened from disk
if (/^(1|true|yes|on)$/i.test(params.get("kiosk") || "")) document.documentElement.dataset.kiosk = "1";
const kiosk = document.documentElement.dataset.kiosk === "1";

/* ---------------- theme ---------------- */
function applyTheme(t) {
  if (t === "light") document.documentElement.removeAttribute("data-md-color-scheme");
  else document.documentElement.setAttribute("data-md-color-scheme", "slate");
  $("theme").textContent = t === "light" ? "Dark" : "Light";
}
let theme = params.get("theme") === "light" ? "light" : "dark";
applyTheme(theme);
$("theme").addEventListener("click", () => { theme = theme === "light" ? "dark" : "light"; applyTheme(theme); histKey = null; });

/* ---------------- icons ---------------- */
const ICON = {
  RUN: '<circle cx="24" cy="24" r="17" fill="currentColor"/><path d="M16 24l6 6 11-12" fill="none" stroke="var(--color-bg)" stroke-width="4" stroke-linecap="round" stroke-linejoin="round"/>',
  DEGRADED: '<path d="M24 6l20 36H4z" fill="currentColor"/><path d="M24 19v11" stroke="var(--color-bg)" stroke-width="4" stroke-linecap="round"/><circle cx="24" cy="36" r="2.4" fill="var(--color-bg)"/>',
  HOLD: '<rect x="7" y="7" width="34" height="34" rx="8" fill="currentColor"/><rect x="17" y="15" width="5" height="18" rx="1.5" fill="var(--color-bg)"/><rect x="26" y="15" width="5" height="18" rx="1.5" fill="var(--color-bg)"/>',
  SAFE_STOP: '<path d="M16 5h16l11 11v16L32 43H16L5 32V16z" fill="currentColor"/><rect x="15" y="21" width="18" height="6" rx="2" fill="var(--color-bg)"/>',
  ESTOP: '<path d="M16 5h16l11 11v16L32 43H16L5 32V16z" fill="currentColor"/><path d="M17 17l14 14M31 17L17 31" stroke="var(--color-bg)" stroke-width="4.5" stroke-linecap="round"/>',
  NONE: '<circle cx="24" cy="24" r="16" fill="none" stroke="currentColor" stroke-width="3" stroke-dasharray="4 5"/>',
};

/* ---------------- mode: live or SIMULATED REPLAY ---------------- */
function renderMode(snap) {
  const replay = snap.mode === "replay";
  // the server-rendered flag is authoritative; this can only add it, never remove it
  if (replay) document.documentElement.dataset.mode = "replay";
  if (document.documentElement.dataset.mode === "replay") {
    const r = snap.replay || {};
    // a recording of a run on the QNX target (the telemetry says so) is not "simulated":
    // still labelled a replay, never passed off as live
    const main = document.querySelector("#replay-flag .rf-main");
    if (main) main.textContent = snap.state && snap.state.platform && snap.state.platform.ipc === "qnx-native" ? "Replay of a recorded QNX run" : "Simulated replay";
    const pos = r.pos_s != null ? `${r.pos_s.toFixed(1)} / ${(r.duration_s || 0).toFixed(1)} s` : "";
    $("replay-sub").textContent = `recorded telemetry, not live · ${r.file || "recording"}` +
      (pos ? ` · ${pos}` : "") + (r.frozen ? " · paused" : r.speed && r.speed !== 1 ? ` · ×${r.speed}` : "");
  }
}

/* ---------------- evidence strip ---------------- */
/* Everything here comes from the sentinel's own report of what it runs on
 * (uname, the IPC implementation it was built with, SCHED_FIFO granted or
 * not) and its live counters. Nothing says "QNX" unless the telemetry does. */
function platformInfo(p) {
  if (!p) return { kind: "none", label: "platform not reported", detail: "" };
  const qnx = p.ipc === "qnx-native";
  // p.virt: how the target is hosted, as its operator states it (SRT_VM_LABEL, e.g.
  // "emulated QEMU, no KVM"). When present it replaces "native": the strip then says
  // exactly what the run was, and never claims more than the telemetry does.
  const virt = typeof p.virt === "string" && p.virt ? p.virt : "";
  const label = qnx ? `${p.os === "QNX" ? "QNX" : p.os} ${p.release} ${virt ? "· " + virt : "native"}` : `host: ${p.os} shim`;
  const sched = p.sched === "SCHED_FIFO" ? `SCHED_FIFO prio ${p.prio}` : "no SCHED_FIFO";
  const detail = `${p.release} ${p.machine} · ${sched}`;
  return { kind: qnx ? "qnx" : "host", label, detail, qnx };
}
let prevDeadlines = null;
function renderEvidence(st) {
  const pi = platformInfo(st ? st.platform : null);
  const pv = $("ev-plat");
  if (!st) { pv.textContent = "no telemetry yet"; pv.dataset.kind = "none"; return; }
  pv.textContent = pi.label;
  pv.dataset.kind = pi.kind;
  $("ev-sched").textContent = pi.detail;
  const ipc = st.ipc || {}, dev = st.dev || {}, cmd = st.cmd || {}, plat = st.platform || {};
  const shim = !pi.qnx;
  const devOn = dev.kind && dev.kind !== "none";
  // QNX API names; on the host the shim emulates each one (AF_UNIX
  // seqpacket for messages and pulses, timerfd for timer pulses, a file + FIFO
  // for /dev/sentinel), and the group label says so.
  $("ev-mech").textContent = shim ? "shim-emulated" : "QNX mechanisms";
  const tags = [
    { k: "msg", name: "MsgSend/Reply", n: ipc.msgs },
    { k: "hb", name: "heartbeat pulses", n: ipc.hb_pulses },
    { k: "tm", name: `SIGEV_PULSE timers ×${plat.timers != null ? plat.timers : "?"}`, n: ipc.timer_pulses },
    { k: "dl", name: "deadline expiries", n: ipc.deadline_pulses },
    { k: "ack", name: `ack deadline ${cmd.ack_timeout_ms != null ? cmd.ack_timeout_ms : "?"} ms`, n: ipc.ack_pulses, nl: "acks" },
    { k: "dev", name: devOn ? `/dev/sentinel${dev.kind === "resmgr" ? " resmgr" : ""}` : "/dev/sentinel idle", n: null, on: devOn },
  ];
  const ul = $("ev-tags");
  if (ul.children.length !== tags.length) ul.innerHTML = tags.map((t) => `<li data-k="${t.k}"></li>`).join("");
  tags.forEach((t, i) => {
    const li = ul.children[i];
    const on = t.on != null ? t.on : t.n > 0;
    const html = `<b>${esc(t.name)}</b>` + (t.n != null ? `<span class="n">${fmtCount(t.n)}${t.nl ? " " + t.nl : ""}</span>` : "");
    if (li.innerHTML !== html) li.innerHTML = html;
    li.classList.toggle("idle", !on);
  });
  if (prevDeadlines != null && ipc.deadline_pulses > prevDeadlines) restart(ul.querySelector('[data-k="dl"]'), "hot");
  prevDeadlines = ipc.deadline_pulses;
}

/* Fault marks inside a scenario (or with no scenario framework at all) are
 * injected faults. After a scenario's end mark and before the next start
 * they are the runner's housekeeping (older recordings mark its teardown
 * kills): listed in the event log as such, not narrated or flagged. */
function tagFaults(marks) {
  let inScn = true;
  for (const m of marks) {
    if (m.kind === "scenario") inScn = !!m.text;
    else if (m.kind === "fault") m.inScn = inScn;
  }
  return marks;
}

/* ---------------- narration (scenario marks) ---------------- */
let prevCap = null, prevFaultId = null;
function renderNarr(snap) {
  const st = snap.state, narr = $("narr");
  const scn = st && st.scenario;
  narr.classList.toggle("idle", !scn);
  let cap;
  if (scn) {
    const num = (scn.id.match(/^\d+/) || [""])[0];
    $("narr-id").textContent = `scenario ${num || scn.id}` + (st.t != null && scn.t0 ? ` · ${fmtDur(st.t - scn.t0)}` : "") +
      (st.profile ? ` · ${st.profile.name} profile` : "");
    $("narr-title").textContent = scn.title || scn.id;
    cap = scn.caption || "";
  } else {
    const ran = (snap.marks || []).some((m) => m.kind === "scenario");
    $("narr-id").textContent = !st ? "—" : ran ? "between scenarios" : "no scenario";
    $("narr-title").textContent = "No scenario running";
    cap = st ? "Supervising. Captions appear here while scenarios/run.sh drives the system." : "Waiting for telemetry.";
  }
  const capEl = $("narr-cap");
  if (cap !== prevCap) {
    capEl.textContent = cap;
    if (prevCap != null) restart(capEl, "enter");
    prevCap = cap;
  }
  // the latest fault injection of this scenario; with no scenario framework in
  // use at all (faultinj by hand), the latest one of the last 10 s
  const marks = snap.marks || [];
  const manual = !marks.some((m) => m.kind === "scenario");
  let fault = null;
  for (let i = marks.length - 1; i >= 0; i--) {
    const m = marks[i];
    if (m.kind !== "fault" || !m.inScn) continue;
    if (st && (scn ? m.t >= scn.t0 - 0.05 : manual && st.t - m.t < 10)) fault = m;
    break;
  }
  const box = $("narr-fault");
  box.hidden = !fault;
  if (fault) {
    $("nf-what").textContent = fault.text;
    $("nf-age").textContent = `${fmtDur(Math.max(0, st.t - fault.t))} ago`;
    if (fault.id !== prevFaultId) restart(box, "enter");
  }
  prevFaultId = fault ? fault.id : null;
}

/* ---------------- hero ---------------- */
let prevState = null;
function renderHero(st, snap) {
  const hero = $("hero");
  const s = st ? st.state : null;
  hero.style.setProperty("--st", stVar(s));
  document.documentElement.style.setProperty("--st", stVar(s));
  if (s !== prevState) {
    $("hero-icon").innerHTML = ICON[s] || ICON.NONE;
    $("hero-state").textContent = s ? NICE[s] || s : "—";
    if (prevState != null && s != null) restart(hero, "flash");
    prevState = s;
  }
  if (!st) return;
  const tl = snap.timeline || [];
  const enteredAt = tl.length && tl[tl.length - 1][1] === s ? tl[tl.length - 1][0] : null;
  const cause = st.cause && st.cause !== "none" ? st.cause : null;
  const meaning = MEANING[s] || "";
  $("hero-cause").innerHTML = cause
    ? `${meaning} · <b>${esc(cause)}</b>${CAUSE[cause] ? " (" + CAUSE[cause] + ")" : ""}`
    : meaning;
  const badges = [];
  if (st.latched && st.latched !== "RUN") badges.push(["latched " + st.latched.replace("_", " ").toLowerCase(), false]);
  if (st.cmd && st.cmd.brake) badges.push(["brake line asserted", true]);
  if (st.cmd && st.cmd.outstanding) badges.push(["ack pending", false]);
  if (st.rules && st.rules.operator && st.rules.operator !== "RUN") badges.push(["operator", false]);
  if (!snap.connected) badges.push(["telemetry stale", true]);
  const bh = badges.map(([t, a]) => `<li${a ? ' class="alert"' : ""}>${t}</li>`).join("");
  if ($("badges").innerHTML !== bh) $("badges").innerHTML = bh;
  $("f-instate").textContent = enteredAt != null ? fmtDur(st.t - enteredAt) : "-";
  $("f-demand").textContent = st.demand || "-";
  $("f-latched").textContent = st.latched || "-";
  $("f-armmode").textContent = st.arm_mode || "-";
  document.querySelectorAll(".ladder span").forEach((sp) => sp.classList.toggle("on", sp.dataset.s === s));
}

/* ---------------- arm views ---------------- */
const VIEW = {
  top: { a: 0, b: 1, ax: [-0.08, 0.58], bx: [-0.24, 0.24], la: "x", lb: "y" },
  side: { a: 0, b: 2, ax: [-0.08, 0.58], bx: [-0.03, 0.56], la: "x", lb: "z" },
};
let W = 400, H = 300;
let PAD = 22;
/* size an SVG's coordinate system to its on-screen pixels, so text stays at
 * its CSS size however the card is laid out */
function fitSvg(svg, dw, dh) {
  const r = svg.getBoundingClientRect();
  const w = Math.max(120, Math.round(r.width) || dw), h = Math.max(40, Math.round(r.height) || dh);
  svg.setAttribute("viewBox", `0 0 ${w} ${h}`);
  return [w, h];
}
function proj(v, p) {
  const sx = (W - 2 * PAD) / (v.ax[1] - v.ax[0]);
  const sy = (H - 2 * PAD) / (v.bx[1] - v.bx[0]);
  const s = Math.min(sx, sy);
  const cx = W / 2 - s * (v.ax[0] + v.ax[1]) / 2, cy = H / 2 + s * (v.bx[0] + v.bx[1]) / 2;
  return [cx + s * p[v.a], cy - s * p[v.b], s];
}
const STOPLIKE = ["HOLD", "SAFE_STOP", "ESTOP"];
function renderArm(id, st, snap) {
  const v = VIEW[id], svg = $(id);
  svg.innerHTML = "";
  [W, H] = fitSvg(svg, 400, 300);
  const rp = remPx();
  PAD = Math.round(rp * 1.4);
  const s = proj(v, [0, 0, 0])[2];
  // grid every 0.1 m
  for (let g = -0.6; g <= 0.71; g += 0.1) {
    const gx = proj(v, [g, g, g]);
    const o = Math.abs(g) < 1e-9;
    if (g >= v.ax[0] - 1e-9 && g <= v.ax[1] + 1e-9) el("line", { x1: gx[0], y1: PAD / 2, x2: gx[0], y2: H - PAD / 2, class: o ? "ax0" : "ax" }, svg);
    if (g >= v.bx[0] - 1e-9 && g <= v.bx[1] + 1e-9) el("line", { x1: PAD / 2, y1: gx[1], x2: W - PAD / 2, y2: gx[1], class: o ? "ax0" : "ax" }, svg);
  }
  text(svg, v.la + " →", { x: W - PAD, y: H - 0.4 * rp, "text-anchor": "end" });
  text(svg, v.lb + " ↑", { x: 0.4 * rp, y: 1.1 * rp });
  text(svg, "0.1 m grid", { x: W - PAD, y: 1.1 * rp, "text-anchor": "end" });
  if (!st) return;
  const nf = st.nofly;
  if (nf && nf.enabled) {
    const c = proj(v, nf.c);
    const hot = st.rules && st.rules.nofly_zone && st.rules.nofly_zone !== "RUN";
    const g = el("g", { class: hot ? "zone-hot" : "" }, svg);
    el("circle", { cx: c[0], cy: c[1], r: nf.warn * s, class: "z-warn" }, g);
    el("circle", { cx: c[0], cy: c[1], r: nf.hold * s, class: "z-hold" }, g);
    el("circle", { cx: c[0], cy: c[1], r: nf.r * s, class: "vessel" }, g);
  }
  const trail = snap.trail;
  if (trail && trail.length > 1) {
    el("polyline", { points: trail.map((p) => proj(v, p).slice(0, 2).join(",")).join(" "), class: "trail" }, svg);
  }
  const gh = snap.ghost;
  const pts = [st.base || [0, 0, 0], st.shoulder, st.elbow, st.tip].map((p) => proj(v, p));
  if (gh && STOPLIKE.includes(st.state)) {
    const gp = [gh.base, gh.shoulder, gh.elbow, gh.tip].map((p) => proj(v, p));
    for (let i = 1; i < gp.length; i++) el("line", { x1: gp[i - 1][0], y1: gp[i - 1][1], x2: gp[i][0], y2: gp[i][1], class: "ghost-seg" }, svg);
    el("circle", { cx: gp[3][0], cy: gp[3][1], r: 7, class: "ghost-tip" }, svg);
    el("line", { x1: gp[3][0], y1: gp[3][1], x2: pts[3][0], y2: pts[3][1], class: "drift" }, svg);
    const right = gp[3][0] < W - 9 * rp;
    const drift = Math.hypot(gp[3][0] - pts[3][0], gp[3][1] - pts[3][1]);
    if (drift > 12) text(svg, `at ${NICE[gh.to] || gh.to} command`, { x: gp[3][0] + (right ? 12 : -12), y: gp[3][1] - 10, "text-anchor": right ? "start" : "end", class: "ghost-label" });
  }
  el("rect", { x: pts[0][0] - 16, y: pts[0][1] - 5, width: 32, height: 10, rx: 3, class: "base" }, svg);
  for (let i = 1; i < pts.length; i++) {
    el("line", { x1: pts[i - 1][0], y1: pts[i - 1][1], x2: pts[i][0], y2: pts[i][1], class: "link-seg" }, svg);
  }
  for (let i = 1; i < 3; i++) el("circle", { cx: pts[i][0], cy: pts[i][1], r: 6, class: "joint" }, svg);
  el("circle", { cx: pts[3][0], cy: pts[3][1], r: 6, class: "tipdot" }, svg);
}
function renderArmSub(st, snap) {
  if (!st) return;
  const clr = st.nofly && st.nofly.enabled ? (st.nofly.dist - st.nofly.r) : null;
  let t = `tip ${st.tip.map((v) => v.toFixed(3)).join(" ")} m · clearance ${clr == null ? "-" : (clr * 1000).toFixed(1) + " mm"}`;
  const gh = snap.ghost;
  if (gh && STOPLIKE.includes(st.state)) {
    const d = Math.hypot(st.tip[0] - gh.tip[0], st.tip[1] - gh.tip[1], st.tip[2] - gh.tip[2]);
    t += ` · moved ${(d * 1000).toFixed(1)} mm since the ${NICE[gh.to] || gh.to} command`;
  }
  $("arm-sub").textContent = t;
}

/* ---------------- gauges ---------------- */
/* Each gauge maps its value onto [0,1] with danger to the right; zones give
 * the thresholds (warn / hold / stop) in the same coordinates. */
function gaugeDefs(st) {
  const th = st.thresholds || {};
  const tms = th.teleop_ms || [25, 50, 1000], cms = th.ctrl_ms || [5, 25];
  const qd = th.qd || [1.6, 2.0, 3.0];
  const qw = th.q_warn != null ? th.q_warn : 0.1, qe = th.q_estop != null ? th.q_estop : 0.15;
  // joint headroom: smallest distance to a soft limit (negative = beyond)
  let head = null;
  if (st.q && st.limits) {
    head = Infinity;
    for (let j = 0; j < st.q.length; j++) head = Math.min(head, st.q[j] - st.limits.q_min[j], st.limits.q_max[j] - st.q[j]);
  }
  const vmax = st.qd ? Math.max(...st.qd.map(Math.abs)) : null;
  const clr = st.nofly && st.nofly.enabled ? st.nofly.dist - st.nofly.r : null;
  const hm = st.nofly ? st.nofly.hold - st.nofly.r : 0.02, wm = st.nofly ? st.nofly.warn - st.nofly.r : 0.05;
  const lin = (lo, hi) => (x) => (x - lo) / (hi - lo); // lo..hi, danger at hi
  const tmax = tms[1] * 2.4, cmax = cms[1] * 1.2;
  return [
    { key: "teleop_stale", name: "Teleop link age", val: st.teleop_age_ms, unit: "ms", d: 1, f: lin(0, tmax),
      zones: [[tms[0], "DEGRADED"], [tms[1], "HOLD"]], scale: ["0", tms[0], tms[1], "stop " + tms[2]] },
    { key: "ctrl_heartbeat", name: "Controller heartbeat age", val: st.ctrl_age_ms, unit: "ms", d: 1, f: lin(0, cmax),
      zones: [[cms[0], "DEGRADED"], [cms[1], "SAFE_STOP"]], scale: ["0", cms[0], cms[1]] },
    { key: "joint_limit", name: "Joint limit headroom", val: head, unit: "rad", d: 3, f: lin(0.5, -qe - 0.05),
      zones: [[qw, "DEGRADED"], [0, "HOLD"], [-qe, "ESTOP"]], scale: ["0.5", qw.toFixed(2), "0", (-qe).toFixed(2)] },
    { key: "joint_velocity", name: "Joint speed (max)", val: vmax, unit: "rad/s", d: 2, f: lin(0, qd[2] * 1.15),
      zones: [[qd[0], "DEGRADED"], [qd[1], "HOLD"], [qd[2], "ESTOP"]], scale: ["0", qd[0], qd[1], qd[2]] },
    { key: "nofly_zone", name: "Vessel clearance", val: clr, unit: "m", d: 3, f: lin(0.15, -0.01),
      zones: [[wm, "DEGRADED"], [hm, "HOLD"], [0, "ESTOP"]], scale: ["0.15", wm.toFixed(3), hm.toFixed(3), "0"] },
  ];
}
let gaugesBuilt = false;
function renderGauges(st) {
  const box = $("gauges");
  if (!st) return;
  const defs = gaugeDefs(st);
  if (!gaugesBuilt) {
    box.innerHTML = defs.map((g) => `
      <div class="gauge" id="g-${g.key}" role="group" aria-label="${g.name}">
        <div class="g-top"><span class="g-name">${g.name}</span>
          <span><span class="g-val"></span><span class="g-lvl"></span></span></div>
        <div class="g-bar"><div class="g-zones"></div><div class="g-fill"></div></div>
        <div class="g-scale">${g.scale.map((x) => `<span>${x}</span>`).join("")}</div>
      </div>`).join("");
    gaugesBuilt = true;
  }
  for (const g of defs) {
    const root = $("g-" + g.key);
    const lvl = (st.rules && st.rules[g.key]) || "RUN";
    root.style.setProperty("--lv", stVar(lvl));
    root.querySelector(".g-val").textContent = g.val == null || !isFinite(g.val) || g.val < -1e8 ? "-" : `${g.val.toFixed(g.d)} ${g.unit}`;
    root.querySelector(".g-lvl").textContent = lvl.replace("_", " ").toLowerCase();
    const x = g.val == null || !isFinite(g.val) ? 0 : Math.max(0.015, Math.min(1, g.f(g.val)));
    root.querySelector(".g-fill").style.width = (x * 100).toFixed(1) + "%";
    const zb = root.querySelector(".g-zones");
    const zh = g.zones.map(([t, lv], i) => {
      const a = Math.max(0, Math.min(1, g.f(t)));
      const b = i + 1 < g.zones.length ? Math.max(0, Math.min(1, g.f(g.zones[i + 1][0]))) : 1;
      return `<div class="g-zone" style="left:${a * 100}%;width:${(b - a) * 100}%;background:${stVar(lv)}"></div>` +
        `<div class="g-tick" style="left:calc(${a * 100}% - 1px)"></div>`;
    }).join("");
    if (zb.innerHTML.length === 0 || zb.dataset.k !== zh) { zb.innerHTML = zh; zb.dataset.k = zh; }
  }
}

/* ---------------- timeline ---------------- */
/* Three lanes: scenario starts (top), safety state (middle), fault
 * injections (bottom, with a line through the state lane at the instant). */
function renderTimeline(snap) {
  const svg = $("tl");
  svg.querySelectorAll(":scope > :not(defs)").forEach((n) => n.remove());
  const hist = snap.timeline || [];
  const st = snap.state;
  const [Wt, Ht] = fitSvg(svg, 1200, 96);
  const rp = remPx(), lane = Math.round(rp * 1.35);
  const y0 = lane + 2, y1 = Ht - lane - 2; // state lane
  if (!st || !hist.length) return;
  // the window grows with the run, 20 s up to 60 s, so a fresh run fills the strip
  const now = st.t;
  const span = Math.min(60, Math.max(20, Math.ceil((now - (snap.t_first != null ? snap.t_first : now)) / 10) * 10));
  if (svg.dataset.span !== String(span)) {
    svg.dataset.span = span;
    $("tl-axis").innerHTML = [4, 3, 2, 1].map((k) => `<span>−${(span * k) / 4} s</span>`).join("") + "<span>now</span>";
    $("tl-span").textContent = `last ${span} s`;
    svg.setAttribute("aria-label", `Safety state over the last ${span} seconds, with fault injections marked`);
  }
  const x = (t) => Math.max(0, Math.min(Wt, ((t - (now - span)) / span) * Wt));
  const width = (t) => textW(t, rp * 0.8125);
  for (let i = 0; i < hist.length; i++) {
    const [t0, s] = hist[i];
    const t1 = i + 1 < hist.length ? hist[i + 1][0] : now;
    if (t1 < now - span) continue;
    const xa = x(t0), xb = x(t1);
    if (xb - xa < 0.5) continue;
    el("rect", { x: xa, y: y0, width: xb - xa, height: y1 - y0, rx: 4, fill: s === "ESTOP" ? "url(#hatch)" : stVar(s), class: "tl-seg" }, svg).appendChild(
      Object.assign(document.createElementNS(SVGNS, "title"), { textContent: `${NICE[s] || s}: ${(t1 - t0).toFixed(2)} s` }));
    const label = (NICE[s] || s).toUpperCase();
    if (xb - xa > width(label) + 14) text(svg, label, { x: xa + 7, y: (y0 + y1) / 2 + rp * 0.3, class: "tl-label" });
  }
  // marks; each label is cut to the room before the next mark of its lane
  const marks = (snap.marks || []).filter((m) => m.t >= now - span && m.t <= now + 0.5);
  const fit = (lab, room) => {
    if (width(lab) <= room) return lab;
    let n = lab.length - 1;
    while (n >= 3 && width(lab.slice(0, n) + "…") > room) n--;
    return n >= 3 ? lab.slice(0, n) + "…" : "";
  };
  const scn = marks.filter((m) => m.kind === "scenario" && m.text);
  const flt = marks.filter((m) => m.kind === "fault" && m.inScn);
  scn.forEach((m, i) => {
    const xm = x(m.t), next = i + 1 < scn.length ? x(scn[i + 1].t) : Wt;
    el("line", { x1: xm, y1: 2, x2: xm, y2: y1, class: "tl-scn" }, svg);
    const lab = fit(m.text.split(" ")[0].replace(/^(\d+)-/, "$1 ").replace(/-/g, " "), next - xm - 10);
    if (lab) text(svg, lab, { x: xm + 5, y: lane - 3, class: "tl-scn-text" });
  });
  flt.forEach((m, i) => {
    const xm = x(m.t), next = i + 1 < flt.length ? x(flt[i + 1].t) : Wt;
    el("line", { x1: xm, y1: y0 - 2, x2: xm, y2: Ht - 1, class: "tl-fault" }, svg);
    const lab = fit("⚡ " + m.text.split(" --")[0], next - xm - 14);
    if (lab) {
      el("rect", { x: xm, y: y1 + 3, width: width(lab) + 10, height: lane - 3, rx: 3, class: "tl-fault-flag" }, svg);
      text(svg, lab, { x: xm + 5, y: Ht - 0.32 * lane, class: "tl-fault-text" });
    }
  });
  el("line", { x1: Wt - 1, y1: y0 - 3, x2: Wt - 1, y2: y1 + 3, class: "tl-now" }, svg);
}

/* ---------------- latency histogram ---------------- */
let histKey = null;
document.fonts.addEventListener("loadingdone", () => { histKey = null; }); // lay the labels out again
function renderHist(lat, st) {
  const bb = $("hist-lat").getBoundingClientRect();
  const prof = st && st.profile;
  const bound = lat.bound_us;
  const key = [lat.n, lat.max, bound, theme, Math.round(bb.width), Math.round(bb.height)].join("|");
  if (key === histKey) return;
  histKey = key;
  const svg = $("hist-lat");
  svg.innerHTML = "";
  const [Wh, Hh] = fitSvg(svg, 560, 190);
  const rp = remPx();
  const L = Math.round(rp * 2.4), R = Math.round(rp * 1.6), T = Math.round(rp * 2.2), B = Math.round(rp * 1.6);
  const edges = lat.edges || [], counts = lat.counts || [];
  const lo = Math.log10(edges[0] || 1), hi = Math.log10(edges[edges.length - 1] || 1e5);
  const x = (us) => L + ((Math.log10(Math.max(us, edges[0] || 1)) - lo) / (hi - lo)) * (Wh - L - R);
  const cmax = Math.max(1, ...counts);
  const y = (c) => Hh - B - (c / cmax) * (Hh - B - T);
  const pass = bound != null && lat.n > 0 ? lat.over === 0 : null;
  // the region beyond the bound, faintly
  if (bound != null) el("rect", { x: x(bound), y: T, width: Math.max(0, Wh - R - x(bound)), height: Hh - B - T, class: "bound-zone" }, svg);
  // axis + decade ticks
  el("line", { x1: L, y1: Hh - B, x2: Wh - R, y2: Hh - B, class: "ax0" }, svg);
  const names = { 1: "1 µs", 10: "10 µs", 100: "100 µs", 1000: "1 ms", 10000: "10 ms", 100000: "100 ms" };
  const px = rp * 0.8125;
  const lastLabelX = x(1e5) - textW(names[1e5], px) - 6; // kept free for the last label
  let freeX = 0;
  for (let d = 0; d <= 5; d++) {
    const v = 10 ** d, xx = x(v), w = textW(names[v], px);
    el("line", { x1: xx, y1: T, x2: xx, y2: Hh - B, class: "ax" }, svg);
    const from = d === 0 ? xx : d === 5 ? xx - w : xx - w / 2;
    if (d < 5 && (from < freeX || from + w > lastLabelX)) continue; // no room: the line stays
    freeX = from + w + 6;
    text(svg, names[v], { x: from, y: Hh - 0.35 * rp });
  }
  text(svg, cmax, { x: L - 6, y: T + 4, "text-anchor": "end" });
  text(svg, "0", { x: L - 6, y: Hh - B, "text-anchor": "end" });
  const tbody = $("hist-table").querySelector("tbody");
  tbody.innerHTML = "";
  const tip = $("hist-tip");
  for (let i = 0; i < counts.length; i++) {
    const x0 = x(edges[i]) + 1, x1 = x(edges[i + 1]) - 1; // 2 px surface gap between bars
    if (counts[i] > 0) {
      const yy = y(counts[i]), h = Hh - B - yy;
      const r = Math.min(4, h / 2, (x1 - x0) / 2);
      // rounded data end at the top, square at the baseline
      const d = `M${x0},${Hh - B}V${yy + r}Q${x0},${yy} ${x0 + r},${yy}H${x1 - r}Q${x1},${yy} ${x1},${yy + r}V${Hh - B}Z`;
      const over = bound != null && edges[i] >= bound;
      const bar = el("path", { d, class: over ? "bar over" : "bar" }, svg);
      const hit = el("rect", { x: x0 - 1, y: T, width: x1 - x0 + 2, height: Hh - B - T, class: "bar-hit" }, svg);
      const label = `${fmtUs(edges[i])} – ${fmtUs(edges[i + 1])}: ${counts[i]} event${counts[i] === 1 ? "" : "s"}`;
      hit.addEventListener("mouseenter", () => {
        bar.classList.add("hl");
        tip.hidden = false;
        tip.textContent = label;
        const sb = svg.getBoundingClientRect(), sc = sb.width / Wh || 1;
        tip.style.left = Math.min(sb.width - 180, Math.max(0, x0 * sc - 40)) + "px";
        tip.style.top = Math.max(0, yy * sc - 34) + "px";
      });
      hit.addEventListener("mouseleave", () => { bar.classList.remove("hl"); tip.hidden = true; });
    }
    const tr = document.createElement("tr");
    tr.innerHTML = `<td>${edges[i].toFixed(1)}</td><td>${edges[i + 1].toFixed(1)}</td><td>${counts[i]}</td>`;
    tbody.appendChild(tr);
  }
  // percentile markers, labels staggered so they don't collide
  const qs = [["p50", lat.p50], ["p99", lat.p99], ["max", lat.max]].filter((q) => q[1] != null);
  let lastX = -1e9, row = 0;
  const step = rp * 0.95;
  for (const [name, v] of qs) {
    const xx = x(v);
    row = xx - lastX < textW("max", px) + 10 ? row + 1 : 0;
    lastX = xx;
    el("line", { x1: xx, y1: T + row * step, x2: xx, y2: Hh - B, class: "qline" }, svg);
    text(svg, name, { x: xx + 4, y: T + 0.8 * rp + row * step, class: "qlabel" });
  }
  // the profile's reaction-latency bound
  if (bound != null) {
    const xb = x(bound), cls = pass === false ? "fail" : "pass";
    el("line", { x1: xb, y1: 2, x2: xb, y2: Hh - B, class: "bound " + cls }, svg);
    const lab = `${prof ? prof.name + " " : ""}bound ${fmtUs(bound)}`;
    const leftSide = xb > Wh - R - textW(lab, px);
    text(svg, lab, { x: xb + (leftSide ? -5 : 5), y: rp * 0.95, "text-anchor": leftSide ? "end" : "start", class: "blabel " + cls });
  }
  const setTile = (id, us) => {
    const [v, u] = usParts(us);
    $(id).innerHTML = `${v}${u ? `<small>${u}</small>` : ""}`;
  };
  setTile("l-p50", lat.p50);
  setTile("l-p99", lat.p99);
  setTile("l-max", lat.max);
  const tmax = $("t-max");
  tmax.classList.toggle("pass", pass === true);
  tmax.classList.toggle("fail", pass === false);
  const vd = $("verdict");
  const pname = prof ? prof.name : "profile";
  if (bound == null) { vd.dataset.v = "none"; vd.textContent = "no reaction-latency bound announced"; }
  else if (!lat.n) { vd.dataset.v = "none"; vd.textContent = `${pname} bound ${fmtUs(bound)} · no reactions yet`; }
  else if (pass) { vd.dataset.v = "pass"; vd.innerHTML = `all <b>${lat.n}</b> within the ${esc(pname)} bound of <b>${fmtUs(bound)}</b>`; }
  else { vd.dataset.v = "fail"; vd.innerHTML = `<b>${lat.over} of ${lat.n}</b> over the ${esc(pname)} bound of <b>${fmtUs(bound)}</b>`; }
}

/* ---------------- command path ---------------- */
function renderCmd(st) {
  if (!st) return;
  const c = st.cmd || {}, a = st.arm || {};
  const rows = [
    ["brake line", c.brake ? "ASSERTED" : "released", c.brake],
    ["last command → ack", fmtUs(c.rtt_us)],
    ["ack deadline", c.ack_timeout_ms != null ? c.ack_timeout_ms + " ms" : "-"],
    ["keepalive", c.keepalive_ms ? c.keepalive_ms + " ms" : "off"],
    ["escalations", c.escalations != null ? c.escalations : "-", c.escalations > 0],
    ["arm loop jitter (max)", fmtUs(a.jitter_max_us)],
    ["arm loop overruns", a.overruns != null ? a.overruns : "-"],
    ["supervisor loop gap", st.loop_gap_max_ms != null ? st.loop_gap_max_ms.toFixed(1) + " ms" : "-"],
  ];
  const h = rows.map(([k, v, al]) => `<dt>${k}</dt><dd${al ? ' class="alert"' : ""}>${v}</dd>`).join("");
  if ($("cmd").innerHTML !== h) $("cmd").innerHTML = h;
}

/* ---------------- events (with fault injections interleaved) ---------------- */
let evKey = null;
function renderEvents(evs, marks, now) {
  const tb = $("events").querySelector("tbody");
  const faults = (marks || []).filter((m) => m.kind === "fault");
  const key = (evs.length ? evs[0].id : 0) + "|" + faults.length + "|" + Math.floor((now || 0) * 2);
  if (key === evKey) return;
  evKey = key;
  const rows = evs.slice(0, 60).map((e) => ({ t: e.t, e }))
    .concat(faults.slice(-30).map((m) => ({ t: m.t, m })))
    .sort((a, b) => b.t - a.t).slice(0, 60);
  tb.innerHTML = rows.map(({ t, e, m }) => {
    const age = now != null ? Math.max(0, now - t) : null;
    const ageTd = `<td class="num">${age == null ? "-" : "−" + fmtDur(age)}</td>`;
    if (m && !m.inScn) return `<tr class="house"><td></td>${ageTd}<td>faultinj (no scenario)</td><td colspan="3">${esc(m.text)}</td></tr>`;
    if (m) return `<tr class="fault"><td class="fx"></td>${ageTd}<td>fault injected</td><td colspan="3">${esc(m.text)}</td></tr>`;
    const val = e.value != null && e.unit ? `${(+e.value).toPrecision(3)} ${e.unit}` : "";
    // ack latency when the arm acknowledged, otherwise why not (timeout, unreachable, ...)
    const lat = e.latency_us != null && e.latency_us >= 0 ? fmtUs(e.latency_us) : esc(e.ack_state || "no ack");
    const fresh = age != null && age < 2 ? ' class="fresh"' : "";
    return `<tr${fresh} style="--lv:${stVar(e.to)}"><td>${e.id}</td>${ageTd}` +
      `<td class="tr">${e.from} → ${e.to}</td><td>${esc(e.cause)}</td><td class="num">${val}</td>` +
      `<td class="num">${lat}</td></tr>`;
  }).join("");
}

/* ---------------- loop ---------------- */
async function tick() {
  try {
    const r = await fetch("/api/state", { cache: "no-store" });
    const snap = await r.json();
    tagFaults(snap.marks || []);
    const st = snap.state;
    renderMode(snap);
    const replay = document.documentElement.dataset.mode === "replay";
    const link = $("link");
    link.classList.toggle("ok", !!snap.connected);
    link.classList.toggle("stale", !snap.connected && snap.age_s != null);
    $("link-text").textContent = replay ? "simulated replay" : snap.connected ? "live telemetry" : snap.age_s == null ? "waiting for telemetry" : `stale ${snap.age_s.toFixed(1)} s`;
    $("overlay").hidden = !!snap.connected || kiosk;
    $("ov-sub").textContent = snap.age_s == null ? `Waiting for the sentinel's UDP telemetry on port ${snap.udp_port || ""}.` : `Last packet ${snap.age_s.toFixed(1)} s ago.`;
    $("m-uptime").textContent = st ? fmtDur(st.t - (snap.t_first || st.t)) : "-";
    $("m-source").textContent = (snap.counters && snap.counters.source) || "-";
    $("m-events").textContent = st ? st.events : "-";
    renderEvidence(st);
    renderNarr(snap);
    renderHero(st, snap);
    renderArm("top", st, snap);
    renderArm("side", st, snap);
    renderArmSub(st, snap);
    renderGauges(st);
    renderTimeline(snap);
    renderHist(snap.latency || {}, st);
    renderCmd(st);
    renderEvents(snap.events || [], snap.marks, st ? st.t : null);
  } catch (e) {
    $("link-text").textContent = "dashboard server unreachable";
    $("link").classList.add("stale");
    if (window.console) console.error(e);
  }
}
tick();
setInterval(tick, 50);
