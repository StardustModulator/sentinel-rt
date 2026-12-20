// Fault timeline page: one GET of the recording's report, then the OpenUI
// Renderer. It sends nothing back, so it can't reach the supervisor.
import { Renderer } from "@openuidev/react-lang";
import { useCallback, useEffect, useState } from "react";
import { createRoot } from "react-dom/client";
import { library } from "./library.jsx";
import { program } from "./template.js";

if (new URLSearchParams(location.search).get("theme") === "light")
  document.documentElement.removeAttribute("data-md-color-scheme");

async function load() {
  const r = await fetch("/api/fault-timeline", { cache: "no-store", signal: AbortSignal.timeout(10000) });
  if (!r.ok) throw new Error(`the server answered ${r.status}`);
  const rep = await r.json();
  return rep.available ? { program: program(rep), platform: rep.platform } : { none: true };
}

function App() {
  const [view, setView] = useState({});
  const [errors, setErrors] = useState([]);
  const refresh = useCallback(() => {
    setView({});
    load().then(setView, (e) => setView({ error: e.message }));
  }, []);
  useEffect(refresh, [refresh]);
  useEffect(() => {
    // same wording as the dashboard: a recorded QNX run is a replay, but not simulated
    if (view.platform?.ipc === "qnx-native") document.querySelector(".rf-main").textContent = "Replay of a recorded QNX run";
  }, [view]);

  if (view.error) return (
    <div role="alert">
      <p className="ft-status ft-alert">Could not load the timeline: {view.error}. Check that viz.py is still running.</p>
      <button className="ft-button" type="button" onClick={refresh}>Try again</button>
    </div>
  );
  if (view.none) return (
    <p className="ft-status">No recording loaded, so there is no fault timeline. Record a live run with viz.py --record FILE, then open it with viz.py --demo-replay FILE.</p>
  );
  if (!view.program) return <p className="ft-status" role="status">Loading the timeline</p>;
  return (
    <>
      {errors.length > 0 && (
        <p className="ft-status ft-alert" role="alert">
          Part of this report could not be drawn ({errors[0].message}). The full data is at <a href="/api/fault-timeline">/api/fault-timeline</a>.
        </p>
      )}
      <Renderer response={view.program} library={library} onError={setErrors} />
    </>
  );
}

createRoot(document.getElementById("timeline-root")).render(<App />);
