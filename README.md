# Sentinel-RT

**A hard-real-time safety supervisor for teleoperated surgical and assistive robot arms, built on QNX 8.0.**

> Status: QNX Global Hackathon entry (Robotics & Medical). Built with `qcc` (QNX SDP 8.0) and run on QNX 8.0 in an emulated QEMU VM (no KVM): 6/6 test programs pass, 10/11 fault scenarios pass in the `ci` profile (1/11 in the `strict` profile); see [Status](#status). Not a medical device. Research and education only.

## The problem

In teleoperated surgery and assistive robotics, the most dangerous moment is not when the network drops. It is the
200 milliseconds *after* it drops, while the arm keeps executing the last command it heard. A general-purpose OS can tell
you that a deadline was missed; it cannot promise *when* the safety reaction itself will run.

Sentinel-RT is a small, separate, highest-priority supervisor process that watches every link in the teleoperation chain
(operator input, control loop, joint state) and drives the arm to a safe state within a **bounded, measured** reaction time,
no matter what the rest of the system is doing.

## Why QNX

| Need | QNX 8.0 mechanism used |
| --- | --- |
| Fault isolation: a crashed teleop or controller must not take down the safety monitor | Microkernel, separate processes |
| Command path that can never block the supervisor | Pulses over `ConnectAttach` (`MsgSendPulse`) + an ack deadline; `MsgSend` / `MsgReceive` / `MsgReply` only towards the supervisor |
| Cheap, non-blocking heartbeats | Pulses (`MsgSendPulse`) |
| Deadline timers that fire as messages | `timer_create` + `SIGEV_PULSE` |
| Deterministic scheduling | `SCHED_FIFO` priorities, `clock_nanosleep(TIMER_ABSTIME)` |
| An inspectable, scriptable safety interface | A resource manager at `/dev/sentinel` (`cat` status, `echo estop >`) |

## Architecture

```
  operator / script           1 kHz control loop            joint state
  +-----------+  MsgSend   +-------------+  pulses    +---------------+
  |  teleop   | ---------> |   armsim    | ---------> |   sentinel    |  <- highest priority
  +-----------+  setpoint  +-------------+ heartbeat  | (supervisor)  |
        |  heartbeat pulses                           |  deadline     |
        +-------------------------------------------> |  timers,      |
                                                      |  state machine|
   faultinj (latency, drops, CPU hog, kill) -->       +-------+-------+
                                                              | /dev/sentinel (resource manager)
                                                              v
                                              telemetry (UDP) -> host/viz dashboard
```

Safety state machine: `RUN -> DEGRADED -> HOLD -> SAFE_STOP -> ESTOP` (latched; operator reset required).

## Repository layout

| Path | What |
| --- | --- |
| `src/common` | Shared types, IPC portability layer (QNX native vs Linux host shim), time utilities |
| `src/sentinel` | The safety supervisor (rules, state machine, deadline timers) |
| `src/armsim` | 1 kHz simulated 3-DOF arm with PD joint control |
| `src/teleop` | Operator input: scripted trajectories, replay, or UDP from the host |
| `src/faultinj` | Fault injection: latency, packet loss, CPU hog, process kill |
| `src/resmgr` | `/dev/sentinel` resource manager (QNX only) |
| `host/viz` | Host-side Python dashboard, stdlib only: state, arm view, deadlines, latency vs bound, scenario captions; live, record and replay |
| `tests` | Unit tests (rules, state machine, IPC, arm, kinematics) and a multi-process integration test |
| `bench` | Reaction-latency benchmark (`latbench`, `run-bench.sh`): p50/p99/max, histogram, CSV |
| `qnx` | QEMU target notes (`mkqnximage`), `deploy.sh`, `run-target.sh` |
| `scripts` | `demo-host.sh`: the whole system on Linux with a scripted fault sequence |
| `docs/codelab` | Codelab: *Build a deadline-guaranteed safety watchdog on QNX 8.0* |

## Build

### Host (Linux, for simulation and tests)

Needs `gcc`, GNU `make` and `python3` (stdlib only). Everything builds with
`-std=c11 -Wall -Wextra -Werror`.

```sh
make                      # all binaries + tests into build/host/bin
make test                 # unit tests, host integration test, dashboard tests
make bench                # reaction-latency benchmark (N=200 stalls), CSV in build/bench/
./scripts/demo-host.sh    # whole system + scripted fault tour (dashboard on :8080)
```

Running pieces by hand (each in its own terminal, or with `&`):

```sh
python3 host/viz/viz.py                     # dashboard: http://127.0.0.1:8080/
build/host/bin/sentinel                     # telemetry -> 127.0.0.1:47000
build/host/bin/armsim
build/host/bin/teleop --path figure8        # or --path approach, or --udp 47010
build/host/bin/sentinel-dev                 # /dev/sentinel stand-in (see below)
build/host/bin/faultinj stall 300           # also: latency, drop, runaway, freeze, hog, kill
build/host/bin/sentinelctl status           # also: estop | reset | hold | wait STATE MS
```

On the host, `sentinel-dev` mimics the QNX resource manager with a status file and a FIFO
under `/tmp/sentinel-rt-main/dev/`: `cat .../sentinel`, `echo reset > .../sentinel.ctl`.
Without root there is no `SCHED_FIFO`; the programs say so and carry on.

| Binary | Role |
| --- | --- |
| `sentinel` | supervisor: rules, state machine, deadline timers, arm commands, UDP telemetry |
| `armsim` | 1 kHz 3-DOF arm (PD control, joint limits, brake), heartbeats + joint state |
| `teleop` | 200 Hz operator input: scripted figure-8 / vessel approach, or UDP |
| `faultinj` | teleop stall / latency / drop, arm runaway / freeze, CPU hog, process kill |
| `sentinel-dev` | `/dev/sentinel` resource manager (QNX) or file+FIFO shim (Linux) |
| `sentinelctl` | status and operator commands over the sentinel's channel |
| `latbench` | reaction-latency benchmark driver (`bench/run-bench.sh`) |

### QNX 8.0 target (QEMU x86_64)

Requires QNX SDP 8.0 (free non-commercial licence via QNX Everywhere), installed at `~/qnx800`.

```sh
source ~/qnx800/qnxsdp-env.sh
make TARGET=qnx            # cross-compiles with qcc -Vgcc_ntox86_64 into build/qnx
qnx/deploy.sh <target-ip>  # scp to the target; see qnx/README.md for mkqnximage steps
```

- QNX version: QNX SDP 8.0 (QNX OS 8.0)
- Target: QEMU x86_64 image built with `mkqnximage --type=qemu --arch=x86_64`
- Toolchain: `qcc` (gcc 12.2.0, `gcc_ntox86_64`; see [docs/qnx-run/qcc-version.txt](docs/qnx-run/qcc-version.txt)), `-Vgcc_ntox86_64`

## Dashboard

![Dashboard during the no-fly breach scenario: HOLD at the vessel margin](docs/media/dashboard.png)

*A replay of a real host run (labelled SIMULATED REPLAY), 1920x1080.*

`host/viz/viz.py` (Python standard library only, no CDN; fonts self-hosted) reads the
sentinel's UDP telemetry and serves one screen:

- **Platform strip**: what the sentinel reports about itself, never assumed. On this
  machine it says `host: Linux shim` and labels the QNX mechanisms *shim-emulated*; on the
  QNX target it says `QNX <release> native`, or, when the operator sets a VM label
  (`SRT_VM_LABEL`), `QNX <release> · <label>` (`QNX 8.0.0 · emulated QEMU, no KVM` in the video).
  The capture screenshot [docs/qnx-run/dashboard-qnx-live.png](docs/qnx-run/dashboard-qnx-live.png)
  predates that label and reads `QNX 8.0.0 native`, although that VM was also emulated QEMU,
  no KVM. Live counters show messages, heartbeat pulses, `SIGEV_PULSE` timer pulses,
  deadline expiries, the ack deadline and acks, and whether `/dev/sentinel` is in use.
- **Narration** from the scenario runner's marks: scenario, a plain-words caption of the
  current step, and the latest injected fault.
- **Safety state**, arm top/side views with the vessel and its hold/warn margins (and, on
  HOLD/STOP, a ghost of the pose when the command was sent and how far the tip moved
  since), deadline gauges, a **state timeline** with scenario starts and fault flags, the
  **reaction-latency histogram** with the active profile's bound (pass/fail), the command
  path and the event log.

| | | |
| --- | --- | --- |
| ![RUN](docs/media/state-run.png) RUN | ![DEGRADED](docs/media/state-degraded.png) DEGRADED | ![HOLD](docs/media/state-hold.png) HOLD |
| ![SAFE_STOP](docs/media/state-safe_stop.png) SAFE_STOP | ![ESTOP](docs/media/state-estop.png) ESTOP | ![1280x720](docs/media/dashboard-720p.png) 1280x720 (kiosk) |

```sh
python3 host/viz/viz.py                                  # live: UDP :47000 -> http://127.0.0.1:8080/
python3 host/viz/viz.py --record run.jsonl               # live, and keep every telemetry line
python3 host/viz/viz.py --demo-replay host/viz/samples/host-scenarios-strict.jsonl.gz
python3 host/viz/viz.py --demo-replay FILE --replay-at 35.3   # hold one frame (screenshots)
python3 host/viz/viz.py --replay-list FILE               # scenario/step/fault marks with offsets
./scripts/screenshots.sh                                 # regenerate docs/media/ (headless Chrome)
```

- **Replay** plays recorded telemetry at its recorded pace (looping). The page is always
  labelled **SIMULATED REPLAY** with the file name: the server sets the flag in the HTML,
  so it shows before any script runs, and replay mode opens no UDP port, so recorded and
  live data can't mix. The sample in `host/viz/samples/` is a real Linux-host run of all
  11 scenarios (strict profile, 11/11 PASS); it is not QNX data.
- **Fault timeline** (`/timeline`, replay only): every injected fault in the recording, the
  transition that followed, its cause and its reaction latency, per scenario. It is read-only.
  Gaps of more than 1 s without a state sample are shown as *stale*, and a state or cause that
  was not recorded as *unknown*. Rendered with [OpenUI](https://github.com/thesysdev/openui)
  from a fixed template (no model, no network). The bundle is committed; to rebuild it, run
  `npm ci && npm test && npm run build` in `host/viz/ui/` (Node 20.11 or later).
  Inspect the strict Linux host replay on [desktop](docs/media/timeline.png) or
  [mobile](docs/media/timeline-mobile.png), or watch the [scenario filter](docs/media/timeline.mp4).
  This [preview](docs/media/timeline.gif) is separate from the historical QNX recording.
- **`?kiosk=1`** is the recording layout: no theme button, footer or hover tips, no
  cursor, and the type scales with the window, so 1280x720 is the 1920x1080 composition.
  `?theme=light` switches theme. Motion (state flash, caption and fault entrances) is off
  under `prefers-reduced-motion`.
- Tests: `viz.py --selftest` (server, replay parsing and pacing, page flags, fonts, the
  sample) and `tests/test_viz_ui.sh` (the rendered page in headless Chrome: the platform
  label follows the telemetry; skipped without Chrome). Both run in `make test` and CI.

## Docs

Final drafts, kept in the repository only (nothing has been posted or submitted). QNX outputs
and numbers come from the QNX 8.0 run captured 2026-12-12 on an emulated QEMU VM (no KVM), raw
files in [docs/qnx-run/](docs/qnx-run/); host numbers are labelled as the Linux baseline.
`scripts/qnx-fill-docs.py` pasted the captured outputs into the docs;
`python3 scripts/qnx-fill-docs.py --check` reports 0 open `TODO-QNX` markers.

| Document | What |
| --- | --- |
| [docs/codelab/CODELAB.md](docs/codelab/CODELAB.md) | Codelab: *Build a deadline-guaranteed safety watchdog on QNX 8.0* (prerequisites, 8 steps, troubleshooting), with a standalone example in [docs/codelab/minimal/](docs/codelab/minimal/) |
| [docs/video/SCRIPT.md](docs/video/SCRIPT.md) | Demo video script, recording checklist, what to re-record on QNX |
| [docs/media/video/](docs/media/video/) | Silent cut of the demo video (shots 4 to 9 from a recorded run on the emulated QNX 8.0 VM, labelled), voiceover subtitles, how to rebuild it (`scripts/make-video-qnx.sh`) |
| [docs/qnx-api-review.md](docs/qnx-api-review.md) | Every QNX call checked against the QNX 8.0 docs |

### The QNX run in three commands

```sh
source ~/qnx800/qnxsdp-env.sh
scripts/qnx-deploy.sh [vm-ip]                         # build, deploy, capture on the VM as root, fetch
python3 scripts/qnx-fill-docs.py build/qnx-capture/latest   # paste the real outputs into the docs
```

`scripts/qnx-capture.sh` (POSIX sh, runs on the target) writes one file per output the docs
need; `scripts/qnx-fill-docs.py` refuses any capture whose `uname -s` is not `QNX`.

## Status

As of 2026-12-15:

- **Working on the Linux host, covered by `make test` and CI:** the rule engine and state
  machine, the IPC shim (with the QNX REPLY-blocked semantics), arm dynamics and kinematics,
  telemetry, a multi-process integration test, the dashboard (self-test and headless Chrome),
  and the doc filler against a fake capture. `scripts/demo-host.sh` runs all 11 fault
  scenarios (strict profile: 11/11 on a quiet host).
- **Built with `qcc` and run on QNX 8.0** (QNX 8.0.0 x86pc, **emulated QEMU, no KVM**,
  captured 2026-12-12 04:42 UTC; raw outputs in [docs/qnx-run/](docs/qnx-run/)).
  `make TARGET=qnx` builds with `-Werror` after one resource-manager fix. On the target:
  6/6 test programs pass; 10/11 fault scenarios pass in the `ci` profile (scenario 04,
  stall during approach, failed in that run); in the `strict` profile only 1/11 pass, because
  the emulated VM misses the tight windows
  ([scenarios-strict-summary.txt](docs/qnx-run/scenarios-strict-summary.txt)). Over 500
  injected stalls, HOLD detect → arm-ack latency was p50 1018 µs, p99 2071 µs, max 2152 µs
  ([bench.txt](docs/qnx-run/bench.txt)). QEMU timing is not real-hardware timing.
- `make qnx-check` (a syntax check against stub headers transcribed from the QNX 8.0 docs,
  [docs/qnx-api-review.md](docs/qnx-api-review.md)) still runs in CI, which has no QNX SDP.

## Licence

MIT. See [LICENSE](LICENSE).
