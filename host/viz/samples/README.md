# Recorded telemetry samples

Replays for the dashboard's recording mode. They are real telemetry, but a
replay is never live data: `viz.py --demo-replay` labels the page
**SIMULATED REPLAY** (server-side, before any script runs) and opens no UDP
port, so recorded and live data can't mix.

| File | What |
| --- | --- |
| `host-scenarios-strict.jsonl.gz` | All 11 scenarios (`scenarios/run.sh --profile strict --pause 1.5`), 11/11 PASS, 44 s. Recorded 2026-12-03 on the **Linux host** (`linux-shim` IPC, no `SCHED_FIFO`, kernel 6.12, x86_64): the telemetry says so in its `platform` field and the dashboard shows "host: Linux shim". Not a QNX run. |

Format: the sentinel's UDP telemetry lines (JSON, one per line: `state`,
`event`, `mark`) exactly as received, gzipped. Made with

```sh
python3 host/viz/viz.py --udp-port 47124 --record rec.jsonl &
scenarios/run.sh --profile strict --telemetry 127.0.0.1:47124 --pause 1.5
gzip -9 rec.jsonl
```

and played with

```sh
python3 host/viz/viz.py --demo-replay host/viz/samples/host-scenarios-strict.jsonl.gz       # loops
python3 host/viz/viz.py --replay-list host/viz/samples/host-scenarios-strict.jsonl.gz       # marks + offsets
python3 host/viz/viz.py --demo-replay FILE --replay-at 35.3                                 # hold one frame
```
