# Sentinel-RT

**A hard-real-time safety supervisor for teleoperated surgical and assistive robot arms, built on QNX 8.0.**

> Status: in development for the QNX Global Hackathon (Robotics & Medical). Not a medical device. Research and education only.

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
| Synchronous, priority-inheriting command path | Native message passing (`MsgSend` / `MsgReceive` / `MsgReply`) |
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
| `host/viz` | Host-side Python dashboard (arm view, state, latency histogram) |
| `tests` | Host unit tests for the rules and state machine |
| `bench` | Reaction-latency and loop-jitter benchmarks |
| `qnx` | QNX build files and `mkqnximage` QEMU target notes |
| `docs/codelab` | Codelab: *Build a deadline-guaranteed safety watchdog on QNX 8.0* |

## Build

### Host (Linux, for simulation and tests)

```sh
make            # builds host binaries into build/host
make test       # runs unit tests
./scripts/demo-host.sh
```

### QNX 8.0 target (QEMU x86_64)

Requires QNX SDP 8.0 (free non-commercial licence via QNX Everywhere), installed at `~/qnx800`.

```sh
source ~/qnx800/qnxsdp-env.sh
make TARGET=qnx            # cross-compiles with qcc -Vgcc_ntox86_64
# see qnx/README.md to build and boot the QEMU image and deploy
```

- QNX version: QNX SDP 8.0 (QNX OS 8.0)
- Target: QEMU x86_64 image built with `mkqnximage --type=qemu --arch=x86_64`
- Toolchain: `qcc` (GCC 12.2 based), `-Vgcc_ntox86_64`

## Licence

MIT. See [LICENSE](LICENSE).
