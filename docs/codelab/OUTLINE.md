# Codelab outline: Build a deadline-guaranteed safety watchdog on QNX 8.0

**Status: outline / draft (2026-12-03).** Not yet run end to end on QNX: no QNX SDP was
available while writing it. Each step marks its expected output as **host: verified** (copied
from a real run on the Linux host build of this repo) or **QNX: unverified** (what we expect to
see on the target; to be replaced with real captures during the Dec 10 dry run).

- **Audience:** C programmers who know POSIX threads and have never used QNX.
- **Time:** 45–60 minutes.
- **Target:** QNX SDP 8.0, QEMU x86_64 image from `mkqnximage`, toolchain `qcc -Vgcc_ntox86_64`.
- **You build:** a small supervisor that watches two heartbeats, detects a missed deadline
  with a kernel timer that arrives as a message, commands the arm into a safe state without
  ever blocking on it, exposes itself as `/dev/sentinel`, and proves its worst-case reaction
  time under fault injection.
- **Repository:** every snippet is real code in this repo. The codelab walks through it in
  order. Step 8 runs the same scenario scripts the CI uses.

| # | Step | Minutes | Core QNX idea |
| --- | --- | --- | --- |
| 1 | Boot QNX 8.0 in QEMU and run your first binary | 8 | `mkqnximage`, cross-compiling with `qcc` |
| 2 | Channels and synchronous messages | 7 | `name_attach`, `MsgSend` / `MsgReceive` / `MsgReply`, SEND vs REPLY blocked |
| 3 | Pulses as heartbeats | 5 | `MsgSendPulse`: tiny, asynchronous, never blocks |
| 4 | Deadlines that arrive as messages | 8 | `timer_create` + `SIGEV_PULSE`: one receive loop for everything |
| 5 | Priorities, and why priority inheritance matters | 7 | `SCHED_FIFO`, message-driven priority inheritance, PI mutexes |
| 6 | A stop command that can never block | 7 | pulses down, acks up, an ack deadline, escalation |
| 7 | `/dev/sentinel`: a resource manager | 7 | `resmgr_attach`, `io_read` / `io_write`, `cat` and `echo` as the UI |
| 8 | Break it on purpose and measure the worst case | 8 | fault injection, scenarios, p50/p99/max under a CPU hog |

---

## Step 1: Boot QNX 8.0 in QEMU and run your first binary

**Learning goal.** Get from zero to "my program runs on QNX". Know where `qcc`, `mkqnximage`
and the target filesystem are, and how a cross-build differs from a host build (same sources,
one Makefile switch).

**Code.** `qnx/README.md` (sections 1–4), `Makefile` (`TARGET=qnx` block: `qcc -Vgcc_ntox86_64`,
`sipc_qnx.c` instead of the Linux shim), `qnx/deploy.sh`, `qnx/run-target.sh`.

```sh
source ~/qnx800/qnxsdp-env.sh
make TARGET=qnx
mkqnximage --type=qemu --arch=x86_64 --ssh-ident=$HOME/.ssh/id_ed25519.pub --build
mkqnximage --run            # in one terminal
qnx/deploy.sh               # in another
ssh root@<ip> 'cd /data/home/root/sentinel-rt && ./bin/test_core'
```

**Expected output.**
- host: verified: `test_core: 24 tests, 565 checks, 0 failures` (the same unit tests, host build).
- QNX: unverified: the same line from `./bin/test_core` on the target; `uname -a` shows QNX 8.0 x86_64.

**Visual idea.** Two stacks side by side, "Linux host" and "QNX 8.0 guest". The same `.c` files
flow down into two compilers, `gcc` and `qcc`, and land as two binaries. Then zoom into the
guest: the microkernel is a small core, and everything else (filesystems, network, our
programs) is a separate process orbiting it. The camera rests on the core: "only this is the
kernel".

---

## Step 2: Channels and synchronous messages

**Learning goal.** QNX's native IPC: a server creates a channel, clients connect and
`MsgSend`, and the client is **blocked** until the server `MsgReply`s. Learn the two blocked
states and the trap that shapes the whole design: on a channel created by `name_attach()`
(which sets `_NTO_CHF_UNBLOCK`), a client that is **REPLY-blocked** does not leave on its
`TimerTimeout` until the server reacts to the unblock pulse. A hung server holds its client
forever.

**Code.**
- `src/common/sipc_qnx.c`: `sipc_chan_create` (`name_attach`), `sipc_receive` (`MsgReceive`, the
  kernel pulses `_PULSE_CODE_DISCONNECT` / `_PULSE_CODE_UNBLOCK` / `_PULSE_CODE_COIDDEATH`,
  rejecting system messages), `sipc_reply` (`MsgReply` / `MsgError`), `sipc_send`
  (`TimerTimeout` + `MsgSend`).
- `tests/test_ipc.c`: `test_send_receive_reply_pulse` (the REPLY-blocked case) and
  `test_hung_server_never_blocks_sender`.
- `docs/qnx-api-review.md` for the doc references.

**Expected output.**
- host: verified (the Linux shim mirrors the QNX semantics):
  ```
  5000 pulses to a hung server: 278 queued, 4722 EAGAIN, worst call 51.7 us
  test_ipc: 5 tests, 73 checks, 0 failures
  ```
- QNX: unverified: the same test passes on the target; the pulse counts differ (kernel queue).

**Visual idea.** Three lanes: client, kernel, server. A message envelope leaves the client,
whose lane turns grey and gets a label: "SEND-blocked". When the server picks it up, the label
changes to "REPLY-blocked". A clock above the client runs out. On the left half the server is
alive: a small "unblock" pulse flies to it, it answers, and the client is freed. On the right
half the server is frozen: the pulse waits in its inbox and the client stays grey. Caption:
"never MsgSend to something that can hang".

---

## Step 3: Pulses as heartbeats

**Learning goal.** A pulse is an 8-bit code plus a value, delivered to a channel without
blocking the sender (`EAGAIN` if the kernel cannot queue it). It is the right tool for "I am
alive". The receiver tracks *when* each heartbeat arrived, not what it said.

**Code.** `src/teleop/teleop.c` (200 Hz loop: setpoint by `MsgSend`, then
`SRT_PULSE_HB_TELEOP`), `src/armsim/armsim.c` `control_thread` (1 kHz `SRT_PULSE_HB_ARM`,
sent from the control loop itself, so it proves the loop runs), `src/sentinel/sentinel_main.c`
`on_heartbeat`.

**Expected output.** `sentinelctl status` while everything runs.
- host: verified:
  ```
  state: RUN
  teleop_age_ms: 2.31
  ctrl_age_ms: 0.42
  ```
- QNX: unverified: the same fields; `ctrl_age_ms` should stay below 1 ms.

**Visual idea.** Two metronomes: teleop ticking at 200 Hz, the controller at 1 kHz. Each tick
sends a small dot along a wire into the sentinel, where a bar labelled "age" snaps back to
zero. Then the teleop metronome stops and its bar grows. We keep the bar on screen for the
next step.

---

## Step 4: Deadlines that arrive as messages

**Learning goal.** Instead of polling, arm a POSIX timer whose expiry is a **pulse on the same
channel** (`timer_create` with `SIGEV_PULSE_INT_INIT`). Every input (heartbeats, deadlines,
operator commands, joint state) then lands in one `MsgReceive` loop at one priority, and each
heartbeat simply re-arms its timer to the next threshold (warn 25 ms → hold 50 ms → stop
1000 ms).

**Code.** `src/common/sipc_qnx.c` `sipc_timer_create` / `sipc_timer_arm_abs`
(`timer_settime(TIMER_ABSTIME)`); `src/sentinel/sentinel_core.c` `srt_next_deadline` and the
pure rule engine; `src/sentinel/sentinel_main.c` `arm_deadline`, main receive loop.

**Expected output.** `faultinj stall 300` (teleop goes silent).
- host: verified (sentinel log):
  ```
  sentinel  RUN -> DEGRADED  cause=teleop_stale value=25.01ms  cmd=SLOW ack in 822.8us timer_late=12.8us
  sentinel  DEGRADED -> HOLD  cause=teleop_stale value=50.01ms  cmd=HOLD ack in 837.5us timer_late=9.0us
  sentinel  HOLD -> RUN  cause=none value=0  cmd=RUN ack in 990.0us
  ```
- QNX: unverified: the same sequence; `timer_late` should stay in the low microseconds even under
  load (that is the claim to verify).

**Visual idea.** A timeline with a heartbeat dot every 5 ms. Above each dot, a "deadline
flag" planted 25 ms ahead. Each new dot pulls the flag forward. The dots stop and the flag
stays put. When time reaches it, the flag becomes a pulse that drops into the sentinel's
mailbox, among the other envelopes, and the state wheel turns to DEGRADED. Then a second flag
at 50 ms turns it to HOLD. The "timer late" gap between the flag and the moment it is handled
is shown with a magnifier: microseconds.

---

## Step 5: Priorities, and why priority inheritance matters

**Learning goal.** `SCHED_FIFO` priorities (sentinel 60 > CPU hog 55 > arm loop 50 > teleop 30
> telemetry 10) and the problem they create: a high-priority thread waiting on a low-priority
server (priority inversion). Then QNX's answer: a server thread **inherits the priority of the
client it is working for**, through `MsgSend` and through pulses. On top of that, mutexes are
created with `PTHREAD_PRIO_INHERIT`.

**Code.** `src/common/srt_util.c` `srt_rt_self`, `srt_thread_start`, `srt_mutex_init_pi`;
`src/armsim/armsim.c` (IPC thread at base priority 20 on QNX, raised per message; command
pulses arrive at the sentinel's 60); `qnx/README.md` priority table.

**Expected output.** `faultinj hog --threads 2 --prio 55 --for 3000`: the controller is starved,
the sentinel is not.
- QNX: unverified: the sentinel reacts to the starved controller (`DEGRADED:ctrl_heartbeat`,
  then `ESTOP:arm_no_ack` within ctrl_warn + ack deadline = 15 ms) while
  `supervisor_loop_gap_max_ms` stays ≈ its 5 ms tick.
- host: verified for the non-RT contrast only (no `SCHED_FIFO` without root): the hog changes
  nothing that is latched. That is exactly the point: on a general-purpose OS you get no
  ordering guarantee.

**Visual idea.** The classic three-thread inversion, drawn as lanes on a CPU timeline. A
low-priority server holds the work the high-priority sentinel needs, and a medium hog
preempts the server; the sentinel's lane waits, painted red. Rewind and replay on QNX: the
moment the message arrives, the server's lane is lifted to the client's height (an elevator
animation) and finishes before the hog can interfere.

---

## Step 6: A stop command that can never block

**Learning goal.** Put step 2's trap into practice. The sentinel sends commands *down* as
**pulses** over a `ConnectAttach` connection (no message to the server, not even to connect).
armsim's control loop answers with an **ack pulse** once the command is in force. An
**ack-deadline timer** (10 ms) bounds the wait. If armsim exists but does not apply commands,
the sentinel escalates: latch ESTOP (`arm_no_ack`), assert the brake line, `SIGKILL` the
controller. A 100 ms keepalive catches a wedge even when nothing changes.

**Code.** `src/sentinel/sentinel_main.c` `send_cmd`, `on_ack`, `on_ack_deadline` (the file's
header comment explains the design); `src/armsim/armsim.c` command pulse handling and the ack in
`control_thread`; `src/common/sipc_qnx.c` `sipc_connect_addr`;
`tests/test_integration.c` `test_wedged_armsim_escalates`, `test_sigstopped_armsim_escalates`.

**Expected output.** `scenarios/run.sh 06` (armsim's IPC thread spins forever).
- host: verified:
  ```
  $ faultinj wedge
  ok ESTOP:arm_no_ack<120/noack   #6  RUN -> ESTOP  arm_no_ack  20ms  cmd=STOP ack=none  t=+117.3ms
     brake_line: ASSERTED
     escalations: 1
  ```
  and from the integration test: `armsim SIGSTOPped -> ESTOP (arm_no_ack) after 21.1 ms ...,
  worst status round trip meanwhile 0.41 ms`.
- QNX: unverified: the same sequence with the QNX bound (keepalive 100 + ack 10 ms).

**Visual idea.** Two designs side by side. Left: the sentinel hands armsim a sealed envelope
and waits with its hand out; armsim freezes; the sentinel freezes with it (a padlock appears
on both). Right: the sentinel throws a paper plane (a pulse) and starts a stopwatch; no plane
comes back; at 10 ms the stopwatch rings, and the sentinel pulls a big red lever (ESTOP, brake
line) without ever having waited on anyone.

---

## Step 7: `/dev/sentinel`, a resource manager

**Learning goal.** On QNX a "driver" is an ordinary process that owns a path. With
`dispatch_create`, `resmgr_attach`, `iofunc_func_init` and overridden `io_read` / `io_write`
handlers, `cat /dev/sentinel` shows live status and `echo estop > /dev/sentinel` is an
operator E-stop. The resource manager holds no safety state, so it can crash without affecting
the supervisor.

**Code.** `src/resmgr/resmgr_qnx.c` (handlers follow the Resource Manager guide's samples:
`iofunc_read_verify`, `_IO_SET_READ_NBYTES`, `SETIOV`, `_RESMGR_NPARTS`, `resmgr_msgget`);
`src/resmgr/devshim_linux.c` (the host stand-in: a status file and a FIFO).

**Expected output.**
- QNX: unverified:
  ```
  # cat /dev/sentinel
  state: RUN
  cause: none
  ...
  # echo estop > /dev/sentinel
  # cat /dev/sentinel | head -1
  state: ESTOP
  # echo reset > /dev/sentinel      # refused (EBUSY) while a stop condition is active
  ```
- host: verified with the shim (`echo estop > /tmp/sentinel-rt-<ns>/dev/sentinel.ctl`,
  scenario 11: `ESTOP:operator` then `HOLD:operator` → `RUN`).

**Visual idea.** The QNX path space as a tree (`/`, `/dev`, `/dev/name/local`, …). Our process
plants a new leaf, `/dev/sentinel`. `cat` walks to the leaf, and the camera follows its read
request as a message into our process and back out as text. `echo estop` goes down the same
road and the state wheel snaps to ESTOP.

---

## Step 8: Break it on purpose and measure the worst case

**Learning goal.** A safety claim is a number with a distribution: report p50, p99 and **max**,
under load, with the faults you care about. Run the scenario suite (stall, slow and lossy link,
controller hang, wedge, crash, runaway, no-fly breach, CPU hog storm, operator E-stop), each
with its expected state sequence and bound, then the latency benchmark with and without a hog.

**Code.** `scenarios/` (README, `run.sh`, 11 scenario files, `profiles/`); `src/faultinj/faultinj.c`;
`bench/latbench.c`, `bench/run-bench.sh`; `host/viz/` (the dashboard).

**Expected output.**
- host: verified (`scenarios/run.sh`, strict profile):
  ```
  == Summary: 11 passed, 0 failed, 0 retried (profile strict)
  ```
  `N=50 bench/run-bench.sh` (Linux host, no `SCHED_FIFO`):
  ```
  metric (us)                             n        p50        p99        max
  HOLD: detect -> arm ack                50     1021.0     4985.0     4985.0
  HOLD: timer lateness                   50        8.3     6129.5     6129.5
  ```
- QNX: unverified: the same tables from the target, with and without
  `HOG_THREADS=2 HOG_PRIO=45`. The claim to verify: on QNX the **max** stays within about one
  control period (1 ms) plus microseconds of timer lateness, while the Linux max reaches
  milliseconds.

**Visual idea.** Two histograms grow live as stalls are injected: Linux on top, QNX below,
same log-scale x axis. The bodies (p50) sit close together; the camera then pans right to the
tail, where Linux has outliers far out and QNX has none. A vertical line marks "deadline"; a
counter for "times we would have hit the vessel" stays at 0 on QNX.

---

## Wrap-up (2 minutes)

What you built maps one-to-one onto the QNX features: separate processes (isolation), message
passing with priority inheritance (a command path that cannot be inverted), pulses and pulse
timers (asynchronous heartbeats and deadlines in one loop), and a resource manager (the
operator interface). Next steps: measure on real hardware, lock abilities with
`procmgr_ability` after start-up, and drive a real brake/STO line from a GPIO resource
manager.

## To do before publishing

- [ ] Dry run every step on a clean QEMU image; replace each **QNX: unverified** output with a
  real capture.
- [ ] Time each step with a first-time QNX user.
- [ ] Render the visual ideas (Manim or SVG) and embed them per step.
- [ ] Decide where it is hosted (repo `docs/codelab` and/or a docs site) for the Devpost
  bonus field.
