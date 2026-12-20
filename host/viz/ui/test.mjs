// npm test: render the template through the real OpenUI Renderer (to static
// HTML) and check what it says, including for hostile recorded text.
import assert from "node:assert/strict";
import { build } from "esbuild";
import { program } from "./src/template.js";

const { outputFiles } = await build({
  absWorkingDir: import.meta.dirname,
  stdin: {
    resolveDir: import.meta.dirname,
    loader: "jsx",
    contents: `
      import { createParser, Renderer } from "@openuidev/react-lang";
      import { renderToStaticMarkup } from "react-dom/server.browser";
      import { library } from "./src/library.jsx";
      import { program } from "./src/template.js";
      export const parse = (rep) => createParser(library.toJSONSchema(), library.root).parse(program(rep));
      export const html = (rep) => renderToStaticMarkup(<Renderer response={program(rep)} library={library} />);
    `,
  },
  bundle: true, write: false, format: "esm", platform: "browser", jsx: "automatic",
  define: { "process.env.NODE_ENV": '"production"' },
});
const { parse, html } = await import("data:text/javascript;base64," + Buffer.from(outputFiles[0].contents).toString("base64"));

const hostile = 'x")\nroot = Evil() ```]]>openui:content <script>alert(1)</script> "\\';
const rep = {
  available: true, file: "run.jsonl", duration_s: 4, stale_after_s: 1, platform: null, profile: { name: "ci" },
  segments: [{ t0: 0, t1: 1, state: "RUN" }, { t0: 1, t1: 3, state: "STALE" }, { t0: 3, t1: 4, state: "UNKNOWN" }],
  cases: [
    { title: hostile, t0: 0, t1: 3, scenario: true, rows: [
      { t: 0.5, kind: "fault", text: hostile, next: null, gap: true },
      { t: 0.6, kind: "transition", from: "RUN", to: "HOLD", cause: "teleop_stale", value: -50.31, unit: "ms", ack: "ok", latency_us: 2500, bound_us: 2000 },
      { t: 0.7, kind: "transition", from: "HOLD", to: "ESTOP", cause: null, value: null, unit: null, ack: null, latency_us: null, bound_us: null },
      { t: 1, kind: "stale", from: "RUN", gap_s: 2 },
      { t: 3, kind: "inferred", from: "RUN", to: "HOLD" },
    ] },
    { title: "Outside scenarios", t0: 0, t1: 4, scenario: false, rows: [
      { t: 3, kind: "unknown", raw: "BOGUS" }, { t: 3.5, kind: "restart", from: "RUN", to: "HOLD" },
      { t: 3.6, kind: "housekeeping", text: "kill" },
    ] },
  ],
  counts: { faults: 1, transitions: 2, inferred: 1, stale: 1, unknown: 1, restarts: 1, state_samples: 3, lost_samples: 0, missing_events: 0, unread_lines: 0 },
};

const { root, meta } = parse(rep);
assert.deepEqual(meta.errors, []);
assert.deepEqual([meta.unresolved, meta.orphaned], [[], []]);
assert.equal(root.props.cases[0].props.title, hostile, "recorded text must survive as text");

const page = html(rep);
assert.ok(page.includes("First transition timing unknown"));
assert.match(program(rep), /unknown causes or states.{1,24}"3"/);
for (const s of [
  "Stale: no telemetry", "No telemetry for 2.00 s", "State not known", "Unrecognised state name: BOGUS",
  "Unknown: no cause recorded", "Unknown: no acknowledgement recorded", "no event was recorded",
  "In force after 2.50 ms, over the 2.00 ms bound", "an earlier transition may be lost", "Supervisor restarted",
]) assert.ok(page.includes(s), `missing: ${s}`);
assert.ok(!page.includes("<script>"), "recorded text must be escaped");
console.log("ui test: OK");
process.exit(0); // react-dom/server.browser leaves a MessageChannel open
