// The OpenUI component library of the fault timeline. Props are positional in
// the order of each schema. There are no actions, queries or mutations: the
// report can be read and narrowed to a scenario, nothing else.
import { createLibrary, defineComponent } from "@openuidev/react-lang";
import { createContext, useContext, useState } from "react";
import { z } from "zod/v4";
import { NICE } from "./template.js";

const Picked = createContext(null); // the chosen FaultCase's props, or null for the whole recording
const sec = (t) => `${t.toFixed(t < 100 ? 2 : 1)} s`;
const State = z.enum(Object.keys(NICE));
const KIND = {
  fault: "Fault injected", transition: "Transition", inferred: "Inferred from samples",
  stale: "Stale", unknown: "Unknown", restart: "Restart", housekeeping: "Housekeeping",
};

const RecordingSummary = defineComponent({
  name: "RecordingSummary",
  description: "Counts for the recording, and what it is missing",
  props: z.object({
    facts: z.array(z.object({ label: z.string(), value: z.string(), alert: z.boolean().optional() })),
    gaps: z.array(z.string()),
  }),
  component: ({ props }) => (
    <section aria-label="Summary">
      <dl className="ft-facts">
        {props.facts.map((f) => (
          <div key={f.label} className={f.alert ? "alert" : undefined}><dt>{f.label}</dt><dd>{f.value}</dd></div>
        ))}
      </dl>
      {props.gaps.length > 0
        ? <ul className="ft-gaps">{props.gaps.map((g) => <li key={g}>{g}</li>)}</ul>
        : <p>No gaps, lost samples or missing events found in this recording.</p>}
    </section>
  ),
});

const StateLane = defineComponent({
  name: "StateLane",
  description: "Supervisor state over time, with stale and unknown spans and fault marks",
  props: z.object({
    duration: z.number(),
    segments: z.array(z.object({ t0: z.number(), t1: z.number(), state: State })),
    marks: z.array(z.number()),
  }),
  component: function Lane({ props }) {
    const picked = useContext(Picked);
    const a = picked ? picked.t0 : 0;
    const span = Math.max((picked ? picked.t1 : props.duration) - a, 1e-6);
    const left = (t) => `${((t - a) / span) * 100}%`;
    const segments = props.segments.filter((s) => s.t1 > a && s.t0 < a + span);
    const marks = props.marks.filter((t) => t >= a && t <= a + span);
    const total = {};
    for (const s of segments) total[s.state] = (total[s.state] || 0) + Math.min(s.t1, a + span) - Math.max(s.t0, a);
    const states = Object.keys(NICE).filter((s) => s in total);
    return (
      <figure className="ft-lane">
        <div className="ft-track" role="img" aria-label={`Supervisor state from ${sec(a)} to ${sec(a + span)}. ${states.map((s) => `${NICE[s]}: ${sec(total[s])}`).join(", ")}. Faults injected: ${marks.length}.`}>
          {segments.map((s) => (
            <div key={s.t0} className="ft-seg" data-state={s.state} title={`${NICE[s.state]}, ${sec(s.t0)} to ${sec(s.t1)}`}
              style={{ left: left(Math.max(s.t0, a)), width: `${((Math.min(s.t1, a + span) - Math.max(s.t0, a)) / span) * 100}%` }} />
          ))}
          {marks.map((t, i) => <div key={i} className="ft-mark" title={`Fault injected at ${sec(t)}`} style={{ left: left(t) }} />)}
        </div>
        <div className="ft-axis" aria-hidden="true">
          {[0, 1, 2, 3, 4].map((i) => <span key={i}>{sec(a + (span * i) / 4)}</span>)}
        </div>
        <ul className="ft-legend">
          {states.map((s) => <li key={s}><span className="ft-swatch" data-state={s} aria-hidden="true" />{NICE[s]}, {sec(total[s])}</li>)}
          {marks.length > 0 && <li><span className="ft-swatch ft-swatch-fault" aria-hidden="true" />Fault injected</li>}
        </ul>
      </figure>
    );
  },
});

const FaultCase = defineComponent({
  name: "FaultCase",
  description: "One scenario: its faults, transitions and telemetry gaps in time order",
  props: z.object({
    id: z.string(),
    title: z.string(),
    t0: z.number(),
    t1: z.number(),
    rows: z.array(z.object({
      t: z.number(),
      kind: z.enum(Object.keys(KIND)),
      what: z.string(),
      why: z.string(),
      state: State.optional(),
      timing: z.string().optional(),
      over: z.boolean().optional(),
    })),
  }),
  component: function Case({ props }) {
    const picked = useContext(Picked);
    if (picked && picked.id !== props.id) return null;
    return (
      <section className="ft-case" aria-labelledby={props.id}>
        <h2 id={props.id}>{props.title}</h2>
        <p className="ft-span">{sec(props.t0)} to {sec(props.t1)}</p>
        {props.rows.length === 0 ? <p>No faults, transitions or gaps recorded.</p> : (
          <table className="ft-table" aria-labelledby={props.id}>
            <thead><tr><th scope="col">Time</th><th scope="col">What happened</th><th scope="col">Cause or evidence</th><th scope="col">Command at the arm</th></tr></thead>
            <tbody>
              {props.rows.map((r, i) => (
                <tr key={i} data-kind={r.kind}>
                  <td>{r.t.toFixed(3)} s</td>
                  <td>
                    <span className="ft-kind">{KIND[r.kind]}</span>
                    <span className="ft-what">{r.state && <span className="ft-swatch" data-state={r.state} aria-hidden="true" />}{r.what}</span>
                  </td>
                  <td>{r.why}</td>
                  <td className={r.over ? "ft-over" : undefined}>{r.timing}</td>
                </tr>
              ))}
            </tbody>
          </table>
        )}
      </section>
    );
  },
});

const FaultReport = defineComponent({
  name: "FaultReport",
  description: "Root: a recording's summary, state lane and scenarios, with a scenario picker",
  props: z.object({
    source: z.string(),
    summary: RecordingSummary.ref,
    lane: StateLane.ref,
    cases: z.array(FaultCase.ref),
  }),
  component: function Report({ props, renderNode }) {
    const [id, setId] = useState("");
    const picked = props.cases.find((c) => c.props.id === id)?.props ?? null;
    return (
      <Picked.Provider value={picked}>
        <p className="ft-source">{props.source}</p>
        {renderNode(props.summary)}
        <div className="ft-pick">
          <label htmlFor="ft-pick">Show</label>
          <select id="ft-pick" value={id} onChange={(e) => setId(e.target.value)}>
            <option value="">Whole recording</option>
            {props.cases.map((c) => <option key={c.props.id} value={c.props.id}>{c.props.title}</option>)}
          </select>
        </div>
        {renderNode(props.lane)}
        {renderNode(props.cases)}
      </Picked.Provider>
    );
  },
});

export const library = createLibrary({
  id: "sentinel-rt-fault-timeline",
  root: "FaultReport",
  components: [FaultReport, RecordingSummary, StateLane, FaultCase],
});
