// /api/fault-timeline (viz.py fault_report) -> an OpenUI Lang program.
// A fixed template, no model involved. Recorded text only ever enters the
// program through lit(), as a string literal, so it can't become a statement.

export const NICE = {
  RUN: "Run", DEGRADED: "Degraded", HOLD: "Hold", SAFE_STOP: "Safe stop", ESTOP: "E-stop",
  STALE: "Stale: no telemetry", UNKNOWN: "Unknown",
};
const CAUSE = {
  teleop_stale: "teleop link silent", ctrl_heartbeat: "controller heartbeat late",
  joint_limit: "joint limit", joint_velocity: "joint velocity", nofly_zone: "vessel no-fly zone",
  arm_no_ack: "arm did not apply a command", operator: "operator",
};
const NO_ACK = {
  pending: "Acknowledgement still pending", unreachable: "Not acknowledged: arm unreachable",
  superseded: "Superseded by a newer command", timeout: "Not acknowledged: deadline missed",
  none: "No command to acknowledge: brake line and kill",
};

// JSON literals are OpenUI Lang literals. ">" and "`" are escaped because the
// runtime looks for "]]>" markers and code fences before it parses.
const lit = (v) => JSON.stringify(v).replace(/>/g, "\\u003e").replace(/`/g, "\\u0060");
const us = (v) => (v < 1000 ? `${v.toFixed(0)} µs` : `${(v / 1000).toFixed(2)} ms`);
const plural = (n, one, many = `${one}s`) => `${n} ${n === 1 ? one : many}`;

function cause(r) {
  if (!r.cause) return "Unknown: no cause recorded";
  if (r.cause === "none") return "No cause given";
  const value = r.value != null && r.unit ? `, ${Number(r.value.toPrecision(3))} ${r.unit}` : "";
  return (CAUSE[r.cause] ? `${CAUSE[r.cause]} (${r.cause})` : r.cause) + value;
}

function reaction(r) {
  if (r.latency_us == null) return { timing: NO_ACK[r.ack] || "Unknown: no acknowledgement recorded" };
  const over = r.bound_us != null && r.latency_us > r.bound_us;
  const bound = r.bound_us == null ? "no bound announced" : `${over ? "over" : "within"} the ${us(r.bound_us)} bound`;
  return { timing: `In force after ${us(r.latency_us)}, ${bound}`, over };
}

function row(r) {
  const base = { t: r.t, kind: r.kind };
  const change = `${NICE[r.from]} to ${NICE[r.to]}`;
  switch (r.kind) {
    case "fault": {
      const n = r.next;
      const next = n
        ? `Next transition: ${NICE[n.to]}, ${n.after_ms.toFixed(0)} ms after the mark`
        : r.gap ? "First transition timing unknown" : "No transition recorded before the next mark";
      return { ...base, what: r.text || "Unnamed fault", why: next + (r.gap ? ". Telemetry is missing in this window, so an earlier transition may be lost" : "") };
    }
    case "transition": return { ...base, what: change, state: r.to, why: cause(r), ...reaction(r) };
    case "inferred": return { ...base, what: change, state: r.to, why: "Unknown: the sampled state changed, but no event was recorded", timing: "Unknown" };
    case "stale": return { ...base, what: `No telemetry for ${r.gap_s.toFixed(2)} s`, state: "STALE", why: `State not known. The last sample said ${NICE[r.from]}` };
    case "unknown": return { ...base, what: "State unknown", state: "UNKNOWN", why: r.raw ? `Unrecognised state name: ${r.raw}` : "The sample has no state name" };
    case "restart": return { ...base, what: "Supervisor restarted", state: r.to, why: "Its clock or sequence number went back. The time in between is not known" };
    default: return { ...base, what: r.text || "Unnamed", why: "Runner housekeeping between scenarios, not a test fault" };
  }
}

function source(rep) {
  const p = rep.platform;
  const host = !p || !p.os ? "platform not reported"
    : p.ipc === "qnx-native" ? `${p.os} ${p.release}, ${p.virt || "native"}` : `${p.os} host shim, not QNX`;
  return `${rep.file}: ${rep.duration_s.toFixed(1)} s, ${host}${rep.profile?.name ? `, ${rep.profile.name} profile` : ""}`;
}

/* what the recording can't tell, in words; empty means nothing was found missing */
function gaps(rep) {
  const c = rep.counts, out = [];
  if (!c.state_samples) out.push("No state samples at all: the supervisor's state is unknown throughout.");
  if (c.stale) out.push(`${plural(c.stale, "gap")} longer than ${rep.stale_after_s} s without a state sample.`);
  if (c.unknown) out.push(`${plural(c.unknown, "run")} of samples with an unknown state.`);
  if (c.inferred) out.push(`${plural(c.inferred, "state change")} seen in the samples with no event recorded.`);
  if (c.missing_events) out.push(`${plural(c.missing_events, "event")} missing from the numbering.`);
  if (c.lost_samples) out.push(`${plural(c.lost_samples, "state sample")} lost.`);
  if (c.restarts) out.push(`${plural(c.restarts, "supervisor restart")}.`);
  if (c.unread_lines) out.push(`${plural(c.unread_lines, "line")} could not be read.`);
  return out;
}

export function program(rep) {
  const c = rep.counts;
  const missing = rep.cases.flatMap(k => k.rows).filter(r => r.kind === "transition" && !r.cause).length;
  const unknown = c.inferred + missing + Math.max(c.unknown, Number(!c.state_samples),
    rep.segments.filter(s => s.state === "UNKNOWN").length);
  const facts = [
    { label: "faults injected", value: String(c.faults) },
    { label: "transitions recorded", value: String(c.transitions) },
    { label: "stale gaps", value: String(c.stale), alert: c.stale > 0 },
    { label: "unknown causes or states", value: String(unknown), alert: unknown > 0 },
  ];
  const marks = rep.cases.flatMap((k) => k.rows.filter((r) => r.kind === "fault").map((r) => r.t));
  const ids = rep.cases.map((_, i) => `case${i}`);
  return [
    `root = FaultReport(${lit(source(rep))}, summary, lane, [${ids.join(", ")}])`,
    `summary = RecordingSummary(${lit(facts)}, ${lit(gaps(rep))})`,
    `lane = StateLane(${lit(rep.duration_s)}, ${lit(rep.segments)}, ${lit(marks)})`,
    ...rep.cases.map((k, i) => `${ids[i]} = FaultCase(${lit(ids[i])}, ${lit(k.title)}, ${lit(k.t0)}, ${lit(k.t1)}, ${lit(k.rows.map(row))})`),
  ].join("\n");
}
