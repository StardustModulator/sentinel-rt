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
const css = (name) => getComputedStyle(document.documentElement).getPropertyValue(name).trim();
const stVar = (s) => `var(--st-${STATES.includes(s) ? s : "NONE"})`;

function el(tag, attrs, parent) {
  const e = document.createElementNS(SVGNS, tag);
  for (const k in attrs) e.setAttribute(k, attrs[k]);
  if (parent) parent.appendChild(e);
  return e;
}
function fmtUs(us) {
  if (us == null || !isFinite(us)) return "-";
  if (us < 1000) return us.toFixed(us < 10 ? 1 : 0) + " µs";
  if (us < 1e6) return (us / 1000).toFixed(us < 1e4 ? 2 : 1) + " ms";
  return (us / 1e6).toFixed(2) + " s";
}
function fmtDur(s) {
  if (s == null || !isFinite(s)) return "-";
  if (s < 60) return s.toFixed(1) + " s";
  const m = Math.floor(s / 60);
  return m + " min " + Math.floor(s % 60) + " s";
}

/* ---------------- theme ---------------- */
function applyTheme(t) {
  if (t === "light") document.documentElement.removeAttribute("data-md-color-scheme");
  else document.documentElement.setAttribute("data-md-color-scheme", "slate");
  $("theme").textContent = t === "light" ? "Dark" : "Light";
}
let theme = new URLSearchParams(location.search).get("theme") === "light" ? "light" : "dark";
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

/* ---------------- hero ---------------- */
function renderHero(st, snap) {
  const hero = $("hero");
  const s = st ? st.state : null;
  hero.style.setProperty("--st", stVar(s));
  $("hero-icon").innerHTML = ICON[s] || ICON.NONE;
  $("hero-state").textContent = s ? NICE[s] || s : "—";
  if (!st) return;
  const tl = snap.timeline || [];
  const enteredAt = tl.length && tl[tl.length - 1][1] === s ? tl[tl.length - 1][0] : null;
  const cause = st.cause && st.cause !== "none" ? st.cause : null;
  const meaning = MEANING[s] || "";
  $("hero-cause").innerHTML = cause
    ? `${meaning} · <b>${cause}</b>${CAUSE[cause] ? " (" + CAUSE[cause] + ")" : ""}`
    : meaning;
  const badges = [];
  if (st.latched && st.latched !== "RUN") badges.push(["latched " + st.latched.replace("_", " ").toLowerCase(), false]);
  if (st.cmd && st.cmd.brake) badges.push(["brake line asserted", true]);
  if (st.cmd && st.cmd.outstanding) badges.push(["ack pending", false]);
  if (st.rules && st.rules.operator && st.rules.operator !== "RUN") badges.push(["operator", false]);
  if (!snap.connected) badges.push(["telemetry stale", true]);
  $("badges").innerHTML = badges.map(([t, a]) => `<li${a ? ' class="alert"' : ""}>${t}</li>`).join("");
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
const PAD = 22;
/* size an SVG's coordinate system to its on-screen pixels, so text stays at
 * its CSS size however the card is laid out */
function fitSvg(svg, dw, dh) {
  const r = svg.getBoundingClientRect();
  const w = Math.max(200, Math.round(r.width) || dw), h = Math.max(120, Math.round(r.height) || dh);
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
function renderArm(id, st, trail) {
  const v = VIEW[id], svg = $(id);
  svg.innerHTML = "";
  [W, H] = fitSvg(svg, 400, 300);
  const s = proj(v, [0, 0, 0])[2];
  // grid every 0.1 m
  for (let g = -0.6; g <= 0.71; g += 0.1) {
    const gx = proj(v, [g, g, g]);
    const o = Math.abs(g) < 1e-9;
    if (g >= v.ax[0] - 1e-9 && g <= v.ax[1] + 1e-9) el("line", { x1: gx[0], y1: PAD / 2, x2: gx[0], y2: H - PAD / 2, class: o ? "ax0" : "ax" }, svg);
    if (g >= v.bx[0] - 1e-9 && g <= v.bx[1] + 1e-9) el("line", { x1: PAD / 2, y1: gx[1], x2: W - PAD / 2, y2: gx[1], class: o ? "ax0" : "ax" }, svg);
  }
  const lab = (t, x, y, anchor) => { const e = el("text", { x, y, "text-anchor": anchor || "start" }, svg); e.textContent = t; };
  lab(v.la + " →", W - PAD, H - 6, "end");
  lab(v.lb + " ↑", 6, 14);
  lab("0.1 m grid", W - PAD, 14, "end");
  if (!st) return;
  const nf = st.nofly;
  if (nf && nf.enabled) {
    const c = proj(v, nf.c);
    el("circle", { cx: c[0], cy: c[1], r: nf.warn * s, class: "m-warn" }, svg);
    el("circle", { cx: c[0], cy: c[1], r: nf.hold * s, class: "m-hold" }, svg);
    el("circle", { cx: c[0], cy: c[1], r: nf.r * s, class: "vessel" }, svg);
  }
  if (trail && trail.length > 1) {
    el("polyline", { points: trail.map((p) => proj(v, p).slice(0, 2).join(",")).join(" "), class: "trail" }, svg);
  }
  const pts = [st.base || [0, 0, 0], st.shoulder, st.elbow, st.tip].map((p) => proj(v, p));
  el("rect", { x: pts[0][0] - 16, y: pts[0][1] - 5, width: 32, height: 10, rx: 3, class: "base" }, svg);
  for (let i = 1; i < pts.length; i++) {
    el("line", { x1: pts[i - 1][0], y1: pts[i - 1][1], x2: pts[i][0], y2: pts[i][1], class: "link-seg" }, svg);
  }
  for (let i = 1; i < 3; i++) el("circle", { cx: pts[i][0], cy: pts[i][1], r: 6, class: "joint" }, svg);
  el("circle", { cx: pts[3][0], cy: pts[3][1], r: 6, class: "tipdot" }, svg);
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
      zones: [[tms[0], "DEGRADED"], [tms[1], "HOLD"]], scale: ["0", tms[0], tms[1], "stop at " + tms[2]] },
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
    zb.innerHTML = g.zones.map(([t, lv], i) => {
      const a = Math.max(0, Math.min(1, g.f(t)));
      const b = i + 1 < g.zones.length ? Math.max(0, Math.min(1, g.f(g.zones[i + 1][0]))) : 1;
      return `<div class="g-zone" style="left:${a * 100}%;width:${(b - a) * 100}%;background:${stVar(lv)}"></div>` +
        `<div class="g-tick" style="left:calc(${a * 100}% - 1px)"></div>`;
    }).join("");
  }
}

/* ---------------- timeline ---------------- */
function renderTimeline(snap) {
  const svg = $("tl");
  svg.querySelectorAll(":scope > :not(defs)").forEach((n) => n.remove());
  const hist = snap.timeline || [];
  const st = snap.state;
  if (!st || !hist.length) return;
  const now = st.t, span = 60, Wt = 1200, Ht = 64;
  const x = (t) => Math.max(0, Math.min(Wt, ((t - (now - span)) / span) * Wt));
  for (let i = 0; i < hist.length; i++) {
    const [t0, s] = hist[i];
    const t1 = i + 1 < hist.length ? hist[i + 1][0] : now;
    if (t1 < now - span) continue;
    const x0 = x(t0), x1 = x(t1);
    if (x1 - x0 < 0.5) continue;
    el("rect", { x: x0, y: 6, width: x1 - x0, height: Ht - 12, rx: 4, fill: s === "ESTOP" ? "url(#hatch)" : stVar(s), class: "tl-seg" }, svg).appendChild(
      Object.assign(document.createElementNS(SVGNS, "title"), { textContent: `${NICE[s] || s}: ${(t1 - t0).toFixed(2)} s` }));
    if (x1 - x0 > 70) {
      const t = el("text", { x: x0 + 8, y: Ht / 2 + 5, class: "tl-label" }, svg);
      t.textContent = (NICE[s] || s).toUpperCase();
    }
  }
}

/* ---------------- latency histogram ---------------- */
let histKey = null;
function renderHist(lat) {
  const bb = $("hist-lat").getBoundingClientRect();
  const key = [lat.n, lat.max, theme, Math.round(bb.width), Math.round(bb.height)].join("|");
  if (key === histKey) return;
  histKey = key;
  const svg = $("hist-lat");
  svg.innerHTML = "";
  const [Wh, Hh] = fitSvg(svg, 560, 190);
  const L = 34, R = 30, T = 18, B = 24;
  const edges = lat.edges || [], counts = lat.counts || [];
  const lo = Math.log10(edges[0] || 1), hi = Math.log10(edges[edges.length - 1] || 1e5);
  const x = (us) => L + ((Math.log10(Math.max(us, edges[0])) - lo) / (hi - lo)) * (Wh - L - R);
  const cmax = Math.max(1, ...counts);
  const y = (c) => Hh - B - (c / cmax) * (Hh - B - T);
  // axis + decade ticks
  el("line", { x1: L, y1: Hh - B, x2: Wh - R, y2: Hh - B, class: "ax0" }, svg);
  const names = { 1: "1 µs", 10: "10 µs", 100: "100 µs", 1000: "1 ms", 10000: "10 ms", 100000: "100 ms" };
  for (let d = 0; d <= 5; d++) {
    const v = 10 ** d, xx = x(v);
    el("line", { x1: xx, y1: T, x2: xx, y2: Hh - B, class: "ax" }, svg);
    const t = el("text", { x: xx, y: Hh - 8, "text-anchor": "middle" }, svg);
    t.textContent = names[v];
  }
  const yl = el("text", { x: L - 6, y: T + 4, "text-anchor": "end" }, svg);
  yl.textContent = cmax;
  const y0 = el("text", { x: L - 6, y: Hh - B, "text-anchor": "end" }, svg);
  y0.textContent = "0";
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
      const bar = el("path", { d, class: "bar" }, svg);
      const hit = el("rect", { x: x0 - 1, y: T, width: x1 - x0 + 2, height: Hh - B - T, class: "bar-hit" }, svg);
      const label = `${fmtUs(edges[i])} – ${fmtUs(edges[i + 1])}: ${counts[i]} event${counts[i] === 1 ? "" : "s"}`;
      hit.addEventListener("mouseenter", () => {
        bar.classList.add("hl");
        tip.hidden = false;
        tip.textContent = label;
        const bb = svg.getBoundingClientRect(), sc = bb.width / Wh || 1;
        tip.style.left = Math.min(bb.width - 180, Math.max(0, x0 * sc - 40)) + "px";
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
  for (const [name, v] of qs) {
    const xx = x(v);
    row = xx - lastX < 46 ? row + 1 : 0;
    lastX = xx;
    el("line", { x1: xx, y1: T - 4 + row * 12, x2: xx, y2: Hh - B, class: "qline" }, svg);
    const t = el("text", { x: xx + 3, y: T + 4 + row * 12, class: "qlabel" }, svg);
    t.textContent = name;
  }
  $("l-p50").textContent = fmtUs(lat.p50);
  $("l-p99").textContent = fmtUs(lat.p99);
  $("l-max").textContent = fmtUs(lat.max);
  $("l-n").textContent = lat.n != null ? lat.n : "-";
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
    ["escalations (ESTOP + kill)", c.escalations != null ? c.escalations : "-", c.escalations > 0],
    ["arm loop jitter (max)", fmtUs(a.jitter_max_us)],
    ["arm loop overruns", a.overruns != null ? a.overruns : "-"],
    ["supervisor loop gap (max)", st.loop_gap_max_ms != null ? st.loop_gap_max_ms.toFixed(1) + " ms" : "-"],
  ];
  $("cmd").innerHTML = rows.map(([k, v, al]) => `<dt>${k}</dt><dd${al ? ' class="alert"' : ""}>${v}</dd>`).join("");
}

/* ---------------- events ---------------- */
let evKey = null;
function renderEvents(evs, now) {
  const tb = $("events").querySelector("tbody");
  const key = (evs.length ? evs[0].id : 0) + "|" + Math.floor((now || 0) * 2);
  if (key === evKey) return;
  evKey = key;
  tb.innerHTML = evs.slice(0, 60).map((e) => {
    const val = e.value != null && e.unit ? `${(+e.value).toPrecision(3)} ${e.unit}` : "";
    const ack = e.ack_state || (e.ack ? "ok" : "-");
    const lat = e.latency_us != null && e.latency_us >= 0 ? fmtUs(e.latency_us) : "–";
    const age = now != null ? Math.max(0, now - e.t) : null;
    const fresh = age != null && age < 2 ? ' class="fresh"' : "";
    return `<tr${fresh} style="--lv:${stVar(e.to)}"><td>${e.id}</td><td class="num">${age == null ? "-" : "−" + fmtDur(age)}</td>` +
      `<td class="tr">${e.from} → ${e.to}</td><td>${e.cause}</td><td class="num">${val}</td>` +
      `<td>${ack}</td><td class="num">${lat}</td></tr>`;
  }).join("");
}

/* ---------------- loop ---------------- */
async function tick() {
  try {
    const r = await fetch("/api/state", { cache: "no-store" });
    const snap = await r.json();
    const st = snap.state;
    const link = $("link");
    link.classList.toggle("ok", !!snap.connected);
    link.classList.toggle("stale", !snap.connected && snap.age_s != null);
    $("link-text").textContent = snap.connected ? "live telemetry" : snap.age_s == null ? "waiting for telemetry" : `stale ${snap.age_s.toFixed(1)} s`;
    $("overlay").hidden = !!snap.connected;
    $("ov-sub").textContent = snap.age_s == null ? `Waiting for the sentinel's UDP telemetry on port ${snap.udp_port || ""}.` : `Last packet ${snap.age_s.toFixed(1)} s ago.`;
    $("m-uptime").textContent = st ? fmtDur(st.t - (snap.t_first || st.t)) : "-";
    $("m-source").textContent = (snap.counters && snap.counters.source) || "-";
    $("m-events").textContent = st ? st.events : "-";
    renderHero(st, snap);
    renderArm("top", st, snap.trail);
    renderArm("side", st, snap.trail);
    renderGauges(st);
    renderTimeline(snap);
    renderHist(snap.latency || {});
    renderCmd(st);
    renderEvents(snap.events || [], st ? st.t : null);
    if (st) {
      const clr = st.nofly && st.nofly.enabled ? (st.nofly.dist - st.nofly.r) : null;
      $("arm-sub").textContent = `tip ${st.tip.map((v) => v.toFixed(3)).join(" ")} m · clearance ${clr == null ? "-" : (clr * 1000).toFixed(1) + " mm"}`;
    }
  } catch (e) {
    $("link-text").textContent = "dashboard server unreachable";
    $("link").classList.add("stale");
  }
}
tick();
setInterval(tick, 50);
