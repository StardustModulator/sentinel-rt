# Devpost submission text (final draft)

> Kept in the repository; **nothing has been posted or submitted** from it. QNX 8.0 numbers come from the run captured 2026-12-12 04:42 UTC (`docs/qnx-run/`); host numbers are the labelled Linux baseline.

Each section below is one Devpost form field. Copy the text inside the field, not the headings.

---

## Project name

```
Sentinel-RT
```

## Tagline (max 60 characters)

```
Bounded-time safety stops for teleoperated robot arms
```

(53 characters. Alternative, 56: `A hard-real-time safety supervisor for robot arms on QNX`.)

## Category

```
Robotics & Medical
```

(One category only.)

## Bonus prizes to opt into

- Best Codelab / Tutorial (codelab URL field below)
- Best use of QNX-specific Technologies

---

## Long description

*(Markdown, paste as is.)*

### Inspiration

In teleoperated surgery and assistive robotics, the dangerous moment is not when the network
drops. It is the fraction of a second *after* it drops, while the arm keeps executing the last
command it heard. A general-purpose OS can tell you afterwards that a deadline was missed; it
cannot promise *when* the safety reaction itself will run. We wanted to build the piece of
software whose only job is that promise, and to measure it instead of asserting it.

### What it does

Sentinel-RT is a small, separate, highest-priority **safety supervisor** for a teleoperated
robot arm, running on **QNX 8.0**. It watches every link in the chain: the operator's input
(200 Hz), the arm's control loop (1 kHz) and the joint state. It drives the arm through a
safety state machine, `RUN → DEGRADED → HOLD → SAFE_STOP → ESTOP`, with the latched states
cleared only by an operator reset.

- **Heartbeats** arrive as QNX pulses; **deadlines** are kernel timers that arrive as pulses on
  the same channel. A stalled operator link slows the arm at 25 ms and holds it at 50 ms.
- **Commands to the arm can never block the supervisor.** They are pulses; the arm's control
  loop acknowledges each one once it is *in force*; an ack deadline (10 ms on QNX) catches a
  wedged controller, and the supervisor escalates: E-stop, (simulated) brake line, kill the
  controller.
- **`/dev/sentinel`** is a QNX resource manager: `cat /dev/sentinel` shows live status,
  `echo estop > /dev/sentinel` is an emergency stop from any shell.
- **11 scripted fault scenarios** (network stall, slow and lossy link, stall during a vessel
  approach, controller hang, wedge and crash, joint-velocity runaway, no-fly-zone breach, CPU
  hog storm, operator E-stop), each with its expected state sequence and bound, asserted by a
  runner that is the same on QNX and on the Linux host.
- **A latency benchmark** reports p50, p99 and **max** detection-to-ack latency, with and
  without CPU hogs.
- **A live dashboard** (Python standard library, no CDN) shows state, an arm view with the
  vessel margin, deadline gauges, the timeline, the latency histogram against the bound, and
  a platform strip that reports what the supervisor actually runs on.

On the Linux host build (no real-time scheduling), all 11 scenarios pass in the strict
profile, and over 200 injected stalls the detect → arm-ack latency was p50 982 µs, max
1.54 ms; with two CPU hogs the max grew to 6.05 ms while the median stayed at ~1 ms. That tail
is what QNX is for.

On **QNX 8.0** (QNX 8.0.0 x86pc, emulated QEMU, no KVM, captured 2026-12-12 04:42 UTC): 10/11 scenarios pass in the ci profile (scenario 04, stall during approach, failed in this run) and 1/11 in the strict profile, whose tight windows the emulated VM misses; over 500 injected stalls the detect → arm-ack latency was p50 1018 µs, p99 2071 µs, max 2152 µs; with two CPU hogs (500 stalls), p50 991 µs, p99 1228 µs, max 2046 µs. Raw outputs: `docs/qnx-run/`.

Research and education project. **Not a medical device**; not assessed against any medical
device standard.

### How we built it

- **C11**, built with `-Wall -Wextra -Werror`, cross-compiled for **QNX SDP 8.0** with
  `qcc -Vgcc_ntox86_64`, run in **QEMU x86_64** images made with `mkqnximage`.
- One small IPC API (`src/common/sentinel_ipc.h`) with two implementations: **QNX native
  message passing** (`sipc_qnx.c`) and a Linux shim (`sipc_linux.c`) that keeps the semantics
  the logic depends on, including the QNX REPLY-blocked behaviour. The shim lets the rule
  engine, the state machine and the multi-process integration test run in CI; QNX provides
  the scheduling guarantees the shim cannot.
- Every QNX call was checked against its QNX 8.0 documentation page
  (`docs/qnx-api-review.md`). That review changed the design: arm commands moved from
  `MsgSend` to pulses with an ack deadline, because a `MsgSend` to a hung server on a
  `name_attach` channel can block the sender indefinitely.
- Separate processes: `sentinel` (priority 60), `armsim` (1 kHz PD-controlled 3-DOF arm,
  priority 50), `teleop` (200 Hz), `faultinj`, `sentinel-dev` (`/dev/sentinel`),
  `sentinelctl`, `latbench`.
- Tests: unit tests for the rules and state machine (24 tests, 565 checks), IPC, kinematics,
  arm dynamics and telemetry, a multi-process integration test, the dashboard self-test and a headless-browser
  UI test, all in CI (GitHub Actions).
- We used an AI coding assistant (Claude Code) as a pair programmer throughout; the design
  decisions, the review against the QNX docs and every claim in this text were checked by us.

<!-- Shiva: keep, edit or drop the AI-assistant sentence; it is factual (see PROGRESS.md). -->

### Challenges we ran into

- **The REPLY-blocked trap.** On a channel created by `name_attach()` (`_NTO_CHF_UNBLOCK`), a
  client's `TimerTimeout` does not free it while REPLY-blocked until the server answers the
  unblock pulse. Our first design sent stop commands with `MsgSend`; a wedged controller would
  have frozen the supervisor with it. We rebuilt the command path as pulses, `ConnectAttach`
  (no message to the server, so even reconnecting can't block), acks that mean "in force", and
  an ack deadline with escalation.
- **Testing timing on non-real-time CI.** A flaky CI run turned out to be a restart race (a new
  process losing the channel name to its dying predecessor), not a threshold. We fixed the race
  and made every scenario assert the exact transitions, causes, deadlines and acks after a
  mark, with explicit timing profiles instead of hidden slack.
- **No QNX target in the first days.** We wrote the QNX paths against the docs, added a stub-
  header syntax check (`make qnx-check`), and kept every claim about QNX behaviour marked as
  unverified until it ran on the target.
- **First QNX build and run.** The first real `qcc` build (QNX SDP 8.0, gcc 12.2.0, `gcc_ntox86_64`) needed one source fix: `src/resmgr/resmgr_qnx.c` must define `RESMGR_OCB_T` as `struct _iofunc_ocb` before `<sys/dispatch.h>` pulls in `<sys/resmgr.h>`, which otherwise makes it `void` (`ocb->offset` / `ocb->attr` did not compile). After that, `make TARGET=qnx` built clean with `-Werror`. The first target run found two shell portability bugs in `scenarios/run.sh`: QNX 8.0's ksh rejects an empty `"$@"` under `set -u` (now `${1+"$@"}`), and its `getconf` knows `NPROCESSORS_ONLN` but not `_NPROCESSORS_ONLN`, so the CPU hog storm used 2 threads on a 4-CPU target (now falls back to the unprefixed name). Scenario 10 now marks its optional DEGRADED / SAFE_STOP steps `/anyack`, because the starved controller cannot ack them. In the captured run, `make TARGET=qnx` (`-Werror`) succeeded with 0 compiler warnings and every step passed except the two scenario runs (`docs/qnx-run/MANIFEST`): the ci profile passed 10/11 (scenario 04 did not settle back to RUN in time; `docs/qnx-run/notes/snags.md` records that it passed in an earlier full run on the same VM image that day), and the strict profile passed 1/11 because the emulated VM (no KVM) misses its tight windows.

### Accomplishments that we're proud of

- A stop path that provably never waits on the component it supervises, with a worst-case
  reaction that is a number we chose (keepalive + ack timeout), not "until something unblocks".
- Faults as code: 11 scenarios with expected sequences and bounds that run unchanged on QNX and
  Linux; on the host, 11/11 pass in the strict profile; on QNX 8.0 in QEMU (emulated QEMU, no KVM), 10/11 in the ci profile and 1/11 in the strict profile.
- Honest instrumentation: the dashboard's platform strip comes from the supervisor's own
  telemetry, and replays are labelled SIMULATED REPLAY by the server.
- A codelab that teaches the pattern from scratch on QNX 8.0, including a standalone watchdog
  of about 140 lines that needs nothing from this project.

### What we learned

- QNX's message passing is a design tool, not just transport: SEND- vs REPLY-blocked states,
  pulses, and priority inheritance through messages shaped the architecture.
- Delivering deadlines as messages (`SIGEV_PULSE` timers) collapses a watchdog into one receive
  loop at one priority: no polling thread, no locks.
- Report the max, not the mean. On the host, two CPU hogs left the median detect → ack latency
  unchanged and roughly quadrupled the worst case (1.54 ms to 6.05 ms).

### What's next

- Measure on real hardware, not only QEMU.
- Drop abilities with `procmgr_ability` after start-up instead of running as root.
- A GPIO resource manager for a real brake / safe-torque-off line.
- A hazard analysis written the way ISO 14971 asks, as a learning exercise (no certification
  claim).

---

## QNX evidence (for reviewers)

**QNX 8.0 target** (QNX 8.0.0 x86pc, emulated QEMU, no KVM, captured 2026-12-12 04:42 UTC by `scripts/qnx-capture.sh`; raw: [`build-qnx.log`](../qnx-run/build-qnx.log), [`qcc-version.txt`](../qnx-run/qcc-version.txt), [`file-sentinel.txt`](../qnx-run/file-sentinel.txt), [`uname.txt`](../qnx-run/uname.txt), [`test_core.txt`](../qnx-run/test_core.txt), [`test_ipc.txt`](../qnx-run/test_ipc.txt), [`test_integration.txt`](../qnx-run/test_integration.txt), [`scenarios.txt`](../qnx-run/scenarios.txt), [`bench.txt`](../qnx-run/bench.txt), [`bench-hog.txt`](../qnx-run/bench-hog.txt)):

```
$ make TARGET=qnx   # last lines
  LINK build/qnx/bin/test_arm
qcc -Vgcc_ntox86_64 -D_QNX_SOURCE -Isrc/common -Isrc/sentinel -Isrc/armsim -Isrc/teleop -O2 -g -std=c11 -Wall -Wextra -Werror  -c -o build/qnx/obj/tests/test_tel.o tests/test_tel.c
  LINK build/qnx/bin/test_tel
qcc -Vgcc_ntox86_64 -D_QNX_SOURCE -Isrc/common -Isrc/sentinel -Isrc/armsim -Isrc/teleop -O2 -g -std=c11 -Wall -Wextra -Werror  -c -o build/qnx/obj/tests/test_integration.o tests/test_integration.c
  LINK build/qnx/bin/test_integration
$ qcc -Vgcc_ntox86_64 -Wall -Wextra -o build/qnx/minimal/watchdog docs/codelab/minimal/watchdog.c
$ qcc -Vgcc_ntox86_64 -Wall -Wextra -o build/qnx/minimal/heartbeat docs/codelab/minimal/heartbeat.c
exit status: 0
$ file build/qnx/bin/sentinel
build/qnx/bin/sentinel: ELF 64-bit LSB pie executable, x86-64, version 1 (SYSV), dynamically linked, interpreter /usr/lib/ldqnx-64.so.2, BuildID[md5/uuid]=608d898ab029cf1a39c36f4b3b2c3e06, with debug_info, not stripped
$ uname -a
QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
```

Dashboard fed live by the target: `docs/qnx-run/dashboard-qnx-live.png`. Its platform strip reads `QNX 8.0.0 native` because it was captured before the dashboard learned the VM label; that VM was emulated QEMU, no KVM, like every QNX number here. The video's QNX shots show `QNX 8.0.0 · emulated QEMU, no KVM`.

| QNX API | File | Function(s) | What for |
| --- | --- | --- | --- |
| `name_attach` (creates the channel; `ChannelCreate` underneath), `name_detach` | `src/common/sipc_qnx.c` | `sipc_chan_create`, `sipc_chan_destroy`, `sipc_chan_create_wait` (retries `EEXIST` on restart) | one named channel per process |
| `MsgReceive`, `MsgReply`, `MsgError` | `src/common/sipc_qnx.c` | `sipc_receive`, `sipc_reply` | the single receive loop; `_PULSE_CODE_DISCONNECT` / `_PULSE_CODE_UNBLOCK` (`MsgError(rcvid, -1)`) / `_PULSE_CODE_COIDDEATH` handling; system messages rejected |
| `MsgSend` + `TimerTimeout(_NTO_TIMEOUT_SEND \| _NTO_TIMEOUT_REPLY)` | `src/common/sipc_qnx.c` | `sipc_send` | setpoints (teleop → armsim), joint state (armsim → sentinel), operator requests; never towards a process that may hang |
| `TimerTimeout(_NTO_TIMEOUT_RECEIVE)` | `src/common/sipc_qnx.c` | `sipc_receive` | bounded receive |
| `MsgSendPulse` | `src/common/sipc_qnx.c`; `src/teleop/teleop.c`, `src/armsim/armsim.c`, `src/sentinel/sentinel_main.c` | `sipc_send_pulse`; `control_thread`; `send_cmd`, `on_ack_deadline` | heartbeats, arm commands and their acks |
| `ConnectAttach(0, pid, chid, _NTO_SIDE_CHANNEL, _NTO_COF_CLOEXEC)`, `ConnectDetach` | `src/common/sipc_qnx.c` | `sipc_connect_addr`, `sipc_timer_create` | the supervisor's never-blocking command connection to armsim; timer self-connection |
| `name_open` / `name_close` | `src/common/sipc_qnx.c` | `sipc_connect`, `sipc_disconnect` | clients connecting by name |
| `timer_create(CLOCK_MONOTONIC)` + `SIGEV_PULSE_INT_INIT`, `timer_settime(TIMER_ABSTIME)`, `timer_delete` | `src/common/sipc_qnx.c` | `sipc_timer_create`, `sipc_timer_arm_abs`, `sipc_timer_destroy` | per-source deadline timers, ack deadline, supervisor tick: all pulses on the supervisor's channel |
| Resource manager: `dispatch_create`, `resmgr_attach`, `iofunc_func_init`, `iofunc_attr_init`, `iofunc_read_verify`, `iofunc_write_verify`, `_IO_SET_READ_NBYTES`, `SETIOV`, `_RESMGR_NPARTS`, `resmgr_msgget`, `dispatch_context_alloc`, `dispatch_block`, `dispatch_handler` | `src/resmgr/resmgr_qnx.c` | `main`, `io_read`, `io_write` | `/dev/sentinel`: `cat` for status, `echo estop\|reset\|hold >` for commands |
| `pthread_setschedparam(SCHED_FIFO)`, `pthread_attr_setschedpolicy`, `mlockall` | `src/common/srt_util.c` | `srt_rt_self`, `srt_thread_start` | fixed priorities: sentinel 60, armsim loop 50, teleop 30 |
| Message-driven priority inheritance | `src/armsim/armsim.c` | `main` (`ipc_prio = 20` under `__QNXNTO__`), `serve` | armsim's IPC thread runs at a low base priority and handles the sentinel's command pulses at the sentinel's priority |
| `pthread_mutexattr_setprotocol(PTHREAD_PRIO_INHERIT)` | `src/common/srt_util.c` | `srt_mutex_init_pi` | PI mutexes |
| `clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME)` | `src/common/srt_util.c` | `srt_sleep_until` | 1 kHz control loop and 200 Hz teleop loop without drift |
| `kill(pid, SIGKILL)` | `src/sentinel/sentinel_main.c` | `on_ack_deadline` | last-resort stop of a wedged controller |

Also: `Makefile` (`TARGET=qnx`: `qcc -Vgcc_ntox86_64`, `-D_QNX_SOURCE`, `-lsocket`),
`qnx/README.md`, `qnx/deploy.sh`, `qnx/run-target.sh`, `docs/qnx-api-review.md` (each call
against its QNX 8.0 doc page), and the codelab's standalone example
`docs/codelab/minimal/watchdog.c` / `heartbeat.c` (`name_attach`, `ConnectAttach`,
`SIGEV_PULSE_INT_INIT`, `timer_create`, `MsgReceive`, `name_open`, `MsgSendPulse`).

---

## Build and run instructions

```
QNX version: QNX SDP 8.0 (QNX OS 8.0)
Target:      QEMU x86_64 image built with mkqnximage
Toolchain:   qcc -Vgcc_ntox86_64 (from QNX SDP 8.0)
Host:        x86_64 Linux (Ubuntu 22.04 / 24.04 per the QNX QEMU quick-start pages)

# 1. QNX SDP 8.0 (free non-commercial licence: https://www.qnx.com/getqnx), installed at ~/qnx800
source ~/qnx800/qnxsdp-env.sh

# 2. Build for QNX
git clone https://github.com/StardustModulator/sentinel-rt && cd sentinel-rt
make TARGET=qnx                          # -> build/qnx/bin

# 3. QEMU target
mkdir -p ~/qnx-target/sentinel-vm && cd ~/qnx-target/sentinel-vm
mkqnximage --type=qemu --arch=x86_64 --ssh-ident=$HOME/.ssh/id_ed25519.pub --build
mkqnximage --run                         # in a second terminal: mkqnximage --getip

# 4. Deploy and run (back in the repository)
qnx/deploy.sh <target-ip>
ssh root@<target-ip>
cd /data/home/root/sentinel-rt
./run-target.sh 10.0.2.2                 # telemetry to the host dashboard
cat /dev/sentinel
./bin/faultinj stall 300                 # -> HOLD at the 50 ms deadline, then RUN
./scenarios/run.sh --bin ./bin           # all 11 fault scenarios
N=500 ./run-bench.sh ./bin               # reaction-latency benchmark

# Dashboard on the host
python3 host/viz/viz.py --bind 0.0.0.0   # http://127.0.0.1:8080/

# Steps 2-4 plus every captured output, in one command from the build host
scripts/qnx-deploy.sh <target-ip>        # build, deploy, run scripts/qnx-capture.sh as root, fetch

# Linux host build (simulation and tests only, no QNX needed)
make && make test && ./scripts/demo-host.sh
```

Full steps: `qnx/README.md` and the codelab.

---

## Links

| Field | Value |
| --- | --- |
| Repository | `https://github.com/StardustModulator/sentinel-rt` (public; MIT licence) |
| Video (YouTube, public) | `TODO: YouTube URL after upload` |
| Codelab (bonus field) | `https://github.com/StardustModulator/sentinel-rt/blob/main/docs/codelab/CODELAB.md` |

<!-- Shiva: paste the YouTube URL (public) of the final cut; it must show the project running on the QNX 8.0 target (docs/video/SCRIPT.md, SHIVA-STEPS.md). -->

## Built with

```
c, posix, qnx-sdp-8.0, qnx-os-8.0, qcc, qemu, mkqnximage, gnu-make, python, javascript, html, css, svg, github-actions, claude-code
```

(Drop `claude-code` if the AI-assistant sentence is removed.)

---

## Bonus-prize pitch

### Best Codelab / Tutorial

*"Build a deadline-guaranteed safety watchdog on QNX 8.0"* teaches a task on QNX 8.0 that any
reader can reuse without our project: from a free QNX Everywhere licence and a QEMU image to a
watchdog that receives heartbeats as pulses and deadlines as `SIGEV_PULSE` timer pulses in one
`MsgReceive` loop. Step 1 is a standalone example of about 140 lines; steps 2 to 8 take each
idea further (REPLY-blocked trap, priority inheritance, a never-blocking stop path, a resource
manager, measuring the worst case). Every step has the real code with file paths, the
commands, expected output, a "check yourself" question and a "what just happened" summary,
plus diagrams and a troubleshooting table.

### Best use of QNX-specific technologies

Sentinel-RT's design follows from QNX's primitives rather than wrapping POSIX: separate
processes on the microkernel for fault isolation; pulses for heartbeats, commands and acks;
`SIGEV_PULSE` timers so every deadline is a message; `ConnectAttach` so the supervisor's
command path has no blocking state; message-driven priority inheritance so a low-priority
server works at the supervisor's priority; a resource manager as the operator interface; and
a design change forced by `_NTO_CHF_UNBLOCK` semantics that a POSIX-only design would not
have needed. The QNX evidence table above lists every file and function.

---

## Limitations (honest)

- **QNX status:** built with `qcc` (QNX SDP 8.0) and run on QNX 8.0.0 x86pc, emulated QEMU, no KVM on 2026-12-12 04:42 UTC: 6/6 test programs passed, 10/11 scenarios passed in the ci profile (scenario 04 failed) and 1/11 in the strict profile. Raw outputs in `docs/qnx-run/`.
- The arm is simulated (3-DOF PD controller); the brake / safe-torque-off line is a flag, not
  hardware. QEMU timing is not real-hardware timing.
- **Not a medical device.** Research and education only; no compliance with IEC 62304,
  ISO 14971 or any other standard is claimed.
- Runs as root on the target (priorities, path registration); abilities are not dropped yet.
- Telemetry is plain UDP to a dashboard on a trusted network; no authentication.
- Known open questions listed in `docs/qnx-api-review.md`: a possible stale-unblock race,
  whether `ConnectAttach` to a `name_attach` channel needs `PROCMGR_AID_CHANNEL_CONNECT`.
- The Linux shim does not emulate priority inheritance or priority-ordered queues; host
  numbers are a non-real-time baseline, not a QNX prediction.

---

## Pre-submit checklist (keyed to the official rules)

| Rule (qnx.devpost.com, as read Dec 3) | Check | Status |
| --- | --- | --- |
| Project genuinely built for / running on QNX 8.0 (QEMU allowed) | `make TARGET=qnx` builds; scenarios run on the VM | ☑ (QNX run 2026-12-12, emulated QEMU, no KVM: see docs/qnx-run/) |
| Repo contains QNX build files **and proof**, not just a README mention | `Makefile` QNX target, `qnx/`; build log + screenshots from the VM committed | ☑ (`docs/qnx-run/`) |
| Public GitHub repo | Visibility: public | ☑ (public, checked 2026-12-15) |
| OSI licence shown in the repo's About section | MIT, `LICENSE` present; About sidebar shows "MIT license" | ☑ (GitHub detects MIT, checked 2026-12-15; Shiva: glance at the sidebar) |
| Repo created during the submission period (Nov 2 – Dec 15) | created Dec 3 | ☑ |
| Description names the QNX-specific files / functions | "QNX evidence" section above | ☑ (draft) |
| Build / run instructions state QNX version, target, toolchain | "Build and run instructions" above | ☑ (draft) |
| Demo video **under 3:00**, public on YouTube | `docs/video/SCRIPT.md` (target 2:47) | ☐ |
| Video shows the project running on the target | shots 4–9 recorded from a live run on the QNX VM (silent cut done 2026-12-12) | ☐ (Shiva: check the final cut with voiceover) |
| No third-party trademarks or copyrighted music | no music; QNX named accurately only | ☐ (check the final cut) |
| Codelab authored in the submission period, teaches a task on/for QNX 8.0, URL in the bonus field | `docs/codelab/CODELAB.md`, written Dec 3 onward; QNX outputs filled from the 2026-12-12 run | ☐ (Shiva: final read) |
| One category | Robotics & Medical | ☐ |
| Submitted before **Dec 15, 2:00 PM EST = Dec 16, 12:30 AM IST** | target Dec 15, 6:00 PM IST | ☐ |

Also before submitting: `python3 scripts/qnx-fill-docs.py --check` reports no open marker,
links open in a private browser window, video plays logged-out.

## Actions only Shiva can take

Agents do not create accounts, accept licences, publish or submit anything. The exact steps,
with time estimates and do-by times in IST, are in [`SHIVA-STEPS.md`](../../SHIVA-STEPS.md).
Done: licence and SDP install, QEMU image, `make TARGET=qnx`, `scripts/qnx-deploy.sh`,
`scripts/qnx-fill-docs.py`, the QNX video re-record, repository public. Left: voiceover,
YouTube upload (paste the URL above), and the Devpost submission by **Tue Dec 15, 6:00 PM IST**
(hard deadline Wed Dec 16, 12:30 AM IST = Dec 15, 2:00 PM EST).
