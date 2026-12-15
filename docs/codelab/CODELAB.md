# Build a deadline-guaranteed safety watchdog on QNX 8.0

*A codelab by the Sentinel-RT team, written for the QNX Global Hackathon (December 2026).*

> **QNX 8.0 run included.** Outputs labelled **QNX 8.0 target** were captured on 2026-12-12 04:42 UTC on a QEMU x86_64 VM (QNX 8.0.0 x86pc, emulated QEMU, no KVM) by `scripts/qnx-capture.sh`; the raw files are in [`docs/qnx-run/`](../qnx-run/). Outputs labelled **host** come from the Linux host build (2026-12-03) and are kept for comparison.

Sentinel-RT is research and education software. It is **not a medical device** and has not
been assessed against any medical-device standard.

---

## What you will build

A small **safety supervisor**: a separate, highest-priority process that watches heartbeats
from the rest of a robot system, notices a missed deadline the moment it is missed, and drives
the arm into a safe state without ever waiting on the component that failed. Then you will
break the system on purpose and measure the worst case.

The skills transfer to any QNX 8.0 project that needs a watchdog, a heartbeat monitor or a
bounded reaction time. Step 1 builds a **standalone watchdog of about 140 lines** that needs nothing
from this repository. Steps 2 to 8 take each idea further using the full Sentinel-RT code.

| # | Step | Minutes | Core QNX idea |
| --- | --- | --- | --- |
| 0 | [Prerequisites: QNX Everywhere, SDP 8.0, QEMU](#step-0-prerequisites) | 30 to 60 (one time) | free licence, QNX Software Center, `mkqnximage` |
| 1 | [Boot QNX 8.0 in QEMU and run your first watchdog](#step-1-boot-qnx-80-in-qemu-and-run-your-first-watchdog) | 10 | cross-compiling with `qcc`; `name_attach`, pulses, `SIGEV_PULSE` timers in ~140 lines |
| 2 | [Channels and synchronous messages](#step-2-channels-and-synchronous-messages) | 7 | `MsgSend` / `MsgReceive` / `MsgReply`, SEND- vs REPLY-blocked |
| 3 | [Pulses as heartbeats](#step-3-pulses-as-heartbeats) | 5 | `MsgSendPulse`: small, asynchronous, never blocks |
| 4 | [Deadlines that arrive as messages](#step-4-deadlines-that-arrive-as-messages) | 8 | `timer_create` + `SIGEV_PULSE`, one receive loop for everything |
| 5 | [Priorities and priority inheritance](#step-5-priorities-and-priority-inheritance) | 7 | `SCHED_FIFO`, message-driven priority inheritance, PI mutexes |
| 6 | [A stop command that can never block](#step-6-a-stop-command-that-can-never-block) | 7 | pulses down, acks up, an ack deadline, escalation |
| 7 | [`/dev/sentinel`: a resource manager](#step-7-devsentinel-a-resource-manager) | 7 | `resmgr_attach`, `io_read` / `io_write`; `cat` and `echo` as the UI |
| 8 | [Break it on purpose and measure the worst case](#step-8-break-it-on-purpose-and-measure-the-worst-case) | 8 | fault injection, scenarios, p50 / p99 / **max** under load |
| | [Wrap-up](#wrap-up) · [Troubleshooting](#troubleshooting) · [Diagram storyboard](#diagram-storyboard-for-the-animated-visuals) | | |

**Audience.** C programmers who know POSIX threads and have never used QNX.
**You need.** An x86_64 Linux machine (the QEMU quick-start pages name Ubuntu 22.04 or 24.04),
about an hour, and a free QNX licence (Step 0).

### How to read the outputs

Each step shows the output it expects in two forms:

- **Host (verified):** copied from a real run of this repository's Linux host build on
  2026-12-03. The host build replaces QNX message passing with a small shim
  ([`src/common/sipc_linux.c`](../../src/common/sipc_linux.c)) that keeps the semantics the
  logic depends on, but not QNX's scheduling. It is how we test the logic, not a substitute for
  QNX.
- **QNX 8.0 target:** captured on 2026-12-12 04:42 UTC on QNX 8.0.0 x86pc in an emulated
  QEMU VM (no KVM) by `scripts/qnx-capture.sh`; the raw files are in
  [`docs/qnx-run/`](../qnx-run/). Timing from an emulated VM shows behaviour, not real-time
  performance on hardware.

---

## Step 0: Prerequisites

**Goal.** A Linux host with QNX SDP 8.0 installed, `qcc` on your `PATH`, and a QNX 8.0 virtual
machine you can `ssh` into.

**Why it matters.** QNX SDP 8.0 is free for non-commercial use through the *QNX Everywhere*
programme. Everything in this codelab runs in QEMU, so you need no target hardware.

The steps below follow the official QNX pages (read 2026-12-03 and 2026-12-11). Where a page
does not state a detail, this codelab says so instead of guessing.

**Which host.** The [SDP 8.0 release notes](https://www.qnx.com/developers/docs/relnotes8.0/com.qnx.doc.release_notes/topic/sdp8_rn.html)
list Windows 11 / 10, Ubuntu 22.04 / 20.04 and RHEL 9 as hosts, and the
[SDP 8.0 quickstart](https://qnx.com/developers/docs/8.0/com.qnx.doc.qnxsdp.quickstart/topic/install_host.html)
says *"QNX SDP 8.0 doesn't support macOS"* and *"isn't supported on host systems that use ARM
processors"*. This codelab uses an **x86_64 Ubuntu 22.04** host, which is also what the QEMU
pages describe.

### 0.1 Account and free licence

1. Create a **myQNX account** (or sign in). The licence page says: *"You must first have a
   myQNX account which will allow you to access your license and associated downloads."*
2. Go to **[qnx.com/getqnx](https://www.qnx.com/getqnx)** ("Free Access to QNX SDP 8.0 for
   Non-Commercial Use"). Signed in, *"you will be able to accept the non-commercial license
   terms and get your free license."* Read those terms: the licence is for personal,
   non-commercial use.
3. **Accept and deploy** the licence (wording from the
   [QNX Everywhere introduction](https://www.qnx.com/developers/docs/qnxeverywhere/introduction.html)
   and the [Quick Start Target Image for QEMU guide](https://www.qnx.com/developers/docs/qnxeverywhere/com.qnx.doc.target_images/topic/qsti_qemu/about.html)).

### 0.2 QNX Software Center and SDP 8.0

4. **Install the QNX Software Center (QSC)**, the installer that *"allows you to install the
   QNX Software Development Platform (SDP) and pre-built packages."* It is linked from your
   myQNX account and the QNX developer pages.
5. In QSC, **install QNX Software Development Platform 8.0**: the
   [QSC user's guide](https://qnx.com/developers/docs/qsc/com.qnx.doc.qsc.user_guide/topic/install_qnx_sdp.html)
   says to *"click Add Installation"* and that *"You need a valid license key to install QNX
   SDP"*, so the licence from 0.1 must be in your account first. The QNX pages give the typical
   install location as `~/qnx800`; this codelab assumes it.
6. *Optional:* the prebuilt Quick Start Target Image for QEMU is the QSC package
   **`com.qnx.qnx800.quickstart.qemu`** (it lands under `~/qnx800/images/qemu`). This codelab
   builds its own image with `mkqnximage` instead (0.4), so you can skip it.


### 0.3 QEMU on the host

From the [QSTI for QEMU getting-started page](https://www.qnx.com/developers/docs/qnxeverywhere/com.qnx.doc.target_images/topic/qsti_qemu/getting_started.html)
(verbatim):

```sh
# Ubuntu 22.04
sudo apt install qemu qemu-system-x86 qemu-kvm libvirt-daemon-system libvirt-clients bridge-utils
# Ubuntu 24.04
sudo apt install qemu-system qemu-utils qemu-user qemu-user-binfmt qemu-block-extra libvirt-daemon-system libvirt-clients libguestfs-tools bridge-utils
```

The same page adds a bridge configuration link for QEMU's bridge helper:

```sh
sudo mkdir -p /usr/local/etc/qemu
# if /etc/qemu/bridge.conf does not exist yet:
sudo mkdir -p /etc/qemu
sudo sh -c 'echo "allow virbr0" >> /etc/qemu/bridge.conf'
# in both cases:
sudo ln -s /etc/qemu/bridge.conf /usr/local/etc/qemu/bridge.conf
```

Check your QEMU version with `qemu-system-x86_64 --version`. The page recommends QEMU 10 for its
graphics options; a headless VM like ours does not need them.

### 0.4 Toolchain and a QEMU image

```sh
source ~/qnx800/qnxsdp-env.sh       # sets QNX_HOST / QNX_TARGET, puts qcc and mkqnximage on PATH
qcc -V                              # lists the configured targets, including gcc_ntox86_64

mkdir -p ~/qnx-target/sentinel-vm && cd ~/qnx-target/sentinel-vm
mkqnximage --type=qemu --arch=x86_64 --ssh-ident=$HOME/.ssh/id_ed25519.pub --build
mkqnximage --run                    # boots the VM; its console is this terminal
```

In a second terminal (same directory, environment sourced):

```sh
mkqnximage --getip                  # waits until the VM is up, prints its IP
ssh root@<ip>                       # --ssh-ident lets root log in without a password
```

Facts from the [`mkqnximage` reference](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/m/mkqnximage.html):
`--type` is mandatory; `--arch` defaults to `x86_64`; mkqnximage *"operates on the image in the
current directory"*, so keep one image per directory; `--run=-h` runs headless; `--stop` stops
it; images include the users `root`, `qnxuser` and `user1`..`user6` *"with deliberately obvious
passwords"* (each password equals the user name), so never expose the VM to an untrusted
network. To leave the QEMU console: `Ctrl+A`, then `x`.

**QNX 8.0 target** (QNX 8.0.0 x86pc, emulated QEMU, no KVM, captured 2026-12-12 04:42 UTC by `scripts/qnx-capture.sh`; raw: [`uname.txt`](../qnx-run/uname.txt)):

```
$ uname -a
QNX noname 8.0.0 2026/10/30-09:10:05EDT x86pc x86_64
```

> [!TIP]
> **Check yourself.** `which qcc mkqnximage` prints two paths inside your SDP installation, and
> `ssh root@<ip> uname -s` prints `QNX`.

> [!NOTE]
> **What just happened.** You installed a cross toolchain (`qcc` drives GCC configured for
> QNX targets) and built a bootable QNX 8.0 image for QEMU. Your programs are compiled on Linux
> and copied to the VM, which is how QNX development normally works.

---

## Step 1: Boot QNX 8.0 in QEMU and run your first watchdog

**Goal.** Cross-compile two tiny programs, copy them to the VM and watch a missed deadline get
caught. This is the whole idea of the codelab in about 140 lines (plus a 60-line client), and it needs nothing else from this
repository.

**Why it matters.** On a general-purpose OS a watchdog usually means a thread that wakes up
periodically, looks at timestamps and decides whether something is late. Its own lateness adds
to the reaction time. On QNX you can let the **kernel** deliver the deadline to you as a
message on the same channel the heartbeats arrive on. One blocking call, no polling.

![Same sources, two builds; on QNX everything but the microkernel is a process](assets/microkernel.svg)

### The code

[`docs/codelab/minimal/watchdog.c`](minimal/watchdog.c), the three moves:

```c
/* 1. A named channel: ChannelCreate() + a name clients can name_open() */
name_attach_t *att = name_attach(NULL, WD_NAME, 0);

/* 2. A timer whose expiry is a pulse on that same channel. The pulse needs
 *    a connection to target: a side-channel connection to ourselves. */
int self = ConnectAttach(0, 0, att->chid, _NTO_SIDE_CHANNEL, _NTO_COF_CLOEXEC);
/* ... */
struct sigevent ev;
SIGEV_PULSE_INT_INIT(&ev, self, prio, PULSE_DEADLINE, 0);
timer_t timer;
if (timer_create(CLOCK_MONOTONIC, &ev, &timer) == -1) {
```

```c
/* 3. One receive loop for everything */
for (;;) {
    rcvid_t rcvid = MsgReceive(att->chid, &msg, sizeof msg, NULL);
    /* ... messages (rcvid > 0) are rejected ... */
    switch (msg.pulse.code) {
    case PULSE_HEARTBEAT:
        /* ... */
        arm(timer); /* push the deadline forward */
        break;
    case PULSE_DEADLINE:
        if (!tripped) {
            /* the reaction: in a real system, command the safe state here */
            printf("watchdog: DEADLINE MISSED after beat %ld: %.3f ms since the last "
```

[`docs/codelab/minimal/heartbeat.c`](minimal/heartbeat.c) opens the name and sends a pulse every
10 ms, then goes silent for a while to simulate a network stall:

```c
int coid = name_open(WD_NAME, 0); /* finds /dev/name/local/wd_demo */
for (long i = 1; i <= beats; i++) {
    /* priority -1: deliver at this thread's priority */
    if (MsgSendPulse(coid, -1, PULSE_HEARTBEAT, i) == -1) {
```

### Run it

On the host:

```sh
source ~/qnx800/qnxsdp-env.sh
cd docs/codelab/minimal
qcc -Vgcc_ntox86_64 -Wall -o watchdog watchdog.c
qcc -Vgcc_ntox86_64 -Wall -o heartbeat heartbeat.c
scp watchdog heartbeat root@<ip>:/data/home/root/
```

On the VM:

```sh
cd /data/home/root
./watchdog &
./heartbeat 300 100 200     # 300 beats every 10 ms; silent for 200 ms after beat 100
```

### Expected output

There is no host run of this example: it uses QNX calls only. It passes the repository's
`make qnx-check` (a syntax and prototype check against stub headers transcribed from the QNX
8.0 docs), which is not a `qcc` build.

**QNX 8.0 target** (QNX 8.0.0 x86pc, emulated QEMU, no KVM, captured 2026-12-12 04:42 UTC by `scripts/qnx-capture.sh`; raw: [`minimal.txt`](../qnx-run/minimal.txt)):

```
$ ./watchdog &
$ ./heartbeat 300 100 200
watchdog: waiting on 'wd_demo', deadline 50 ms
heartbeat: beat 100 sent, now silent for 200 ms
watchdog: DEADLINE MISSED after beat 100: 51.007 ms since the last heartbeat (deadline 50 ms) -> SAFE STATE
heartbeat: 300 beats sent
watchdog: heartbeat back after 202.5 ms -> recovered
watchdog: DEADLINE MISSED after beat 300: 50.930 ms since the last heartbeat (deadline 50 ms) -> SAFE STATE
```

The last line is correct behaviour: when `heartbeat` exits, its heartbeats stop too.

### Then build the real thing

The same toolchain builds all of Sentinel-RT:

```sh
make TARGET=qnx                # qcc -Vgcc_ntox86_64 into build/qnx/bin
qnx/deploy.sh <ip>             # scp binaries + scripts to /data/home/root/sentinel-rt
ssh root@<ip> 'cd /data/home/root/sentinel-rt && ./bin/test_core'
```

What `TARGET=qnx` changes (from the [`Makefile`](../../Makefile) and
[`qnx/README.md`](../../qnx/README.md)): compiler `qcc -Vgcc_ntox86_64` instead of `gcc`;
[`sipc_qnx.c`](../../src/common/sipc_qnx.c) (native message passing) instead of the Linux
shim; [`resmgr_qnx.c`](../../src/resmgr/resmgr_qnx.c) (`/dev/sentinel`) instead of a FIFO;
`-D_QNX_SOURCE`; `-lsocket -lm` (pthreads are in QNX's libc).

Host (verified, same unit tests, Linux build):

```
$ make test
test_core: 24 tests, 565 checks, 0 failures
```

**QNX 8.0 target** (QNX 8.0.0 x86pc, emulated QEMU, no KVM, captured 2026-12-12 04:42 UTC by `scripts/qnx-capture.sh`; raw: [`test_core.txt`](../qnx-run/test_core.txt)):

```
$ ./bin/test_core
test_core: 24 tests, 565 checks, 0 failures
```

> [!TIP]
> **Check yourself.** In `watchdog.c`, what would happen if `heartbeat` sent a pulse every
> 60 ms instead of 10 ms? *(Answer: every heartbeat arrives after the 50 ms timer has fired, so
> the watchdog prints a miss and a recovery on every beat. The deadline is a property of the
> watchdog, not of the client.)*

> [!NOTE]
> **What just happened.** The kernel did the timing. `timer_create` with a `SIGEV_PULSE`
> event means "when this timer expires, queue a pulse on this connection". The watchdog thread
> spent its life blocked in `MsgReceive` and only ran when there was something to decide.

---

## Step 2: Channels and synchronous messages

**Goal.** Understand QNX's native IPC: a server owns a **channel**, clients **connect** to it,
and `MsgSend` blocks the client until the server replies. Learn the trap that shapes the whole
design of Sentinel-RT.

**Why it matters.** Synchronous messages are the backbone of QNX: even `open()` and `read()`
on a file are messages to a resource-manager process. They are simple and fast, but a client
that sends to a server is at that server's mercy until it replies.

```mermaid
sequenceDiagram
    participant C as client
    participant K as kernel
    participant S as server
    C->>K: MsgSend(coid, msg)
    Note over C: SEND-blocked (server not receiving yet)
    S->>K: MsgReceive(chid)
    K-->>S: msg, rcvid
    Note over C: REPLY-blocked (server is working on it)
    S->>K: MsgReply(rcvid, status, reply)
    K-->>C: reply; MsgSend returns
```

A client blocked in `MsgSend` is in one of two states:

- **SEND-blocked**: the server has not received the message yet. A timeout set with
  `TimerTimeout(..., _NTO_TIMEOUT_SEND ...)` frees the client.
- **REPLY-blocked**: the server has received the message and not replied. On a channel created
  with `_NTO_CHF_UNBLOCK` (and `name_attach()` creates its channel with that flag), the client's
  timeout does **not** free it on its own: the kernel sends the server a
  `_PULSE_CODE_UNBLOCK` pulse, and the client stays blocked until the server reacts. **A hung
  server holds its client forever.**

### The code

[`src/common/sipc_qnx.c`](../../src/common/sipc_qnx.c) is the QNX implementation of the small
IPC API every Sentinel-RT program uses. The channel (line 78):

```c
/* name_attach() does ChannelCreate() and registers /dev/name/local/<name> */
ch->att = name_attach(NULL, scoped, 0);
```

The receive loop handles the kernel pulses that `name_attach` channels produce (lines 105-176):

```c
rcvid_t rcvid = MsgReceive(ch->att->chid, &ch->rx, sizeof ch->rx, &mi);
if (rcvid == -1)
    return -errno; /* ETIMEDOUT, EINTR, ... */

if (rcvid == 0) {
    struct _pulse *p = &ch->rx.pulse;
    if (p->code < 0) {
        /* kernel pulses on name_attach channels */
        switch (p->code) {
        case _PULSE_CODE_DISCONNECT:
            ConnectDetach(p->scoid);
            break;
        case _PULSE_CODE_UNBLOCK:
            /* ... */
            MsgError((rcvid_t)(intptr_t)p->value.sival_ptr, -1);
            break;
```

`MsgError(rcvid, -1)` is documented for exactly this case: the client gets the error the
kernel stored (`ETIMEDOUT` or `EINTR`). And the client side (line 262 onwards):

```c
/* applies to the very next blocking kernel call of this thread */
TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &ns, NULL);
/* ... */
/* Note: on a name_attach() channel (_NTO_CHF_UNBLOCK) the REPLY part of
 * this timeout only works if the server is alive to answer the unblock
 * pulse. Never use sipc_send() towards a process that may hang. */
long r = MsgSend(c->coid, smsg, slen, rmsg, rlen);
```

The tests that pin this behaviour down are in [`tests/test_ipc.c`](../../tests/test_ipc.c):
`test_send_receive_reply_pulse` (a server stuck in its handler keeps the client REPLY-blocked
past its 10 ms timeout) and `test_hung_server_never_blocks_sender`. Every call is checked
against its QNX 8.0 doc page in [`docs/qnx-api-review.md`](../qnx-api-review.md).

### Run it

```sh
./bin/test_ipc          # on the VM; on the host: make test
```

### Expected output

Host (verified, 2026-12-03; the Linux shim mirrors the QNX semantics above):

```
  5000 pulses to a hung server: 278 queued, 4722 EAGAIN, worst call 13.1 us
test_ipc: 5 tests, 73 checks, 0 failures
```

**QNX 8.0 target** (QNX 8.0.0 x86pc, emulated QEMU, no KVM, captured 2026-12-12 04:42 UTC by `scripts/qnx-capture.sh`; raw: [`test_ipc.txt`](../qnx-run/test_ipc.txt)):

```
$ ./bin/test_ipc
  5000 pulses to a hung server: 5000 queued, 0 EAGAIN, worst call 88.8 us
test_ipc: 5 tests, 73 checks, 0 failures
```

> [!TIP]
> **Check yourself.** The sentinel's operator clients (`sentinelctl`, `/dev/sentinel`) use
> `MsgSend` to the sentinel. Why is that acceptable, when sending to armsim is not?
> *(Answer: blocking is only dangerous for the one who blocks. A tool blocked on the sentinel
> hurts nobody; the sentinel blocked on armsim would stop supervising.)*

> [!NOTE]
> **What just happened.** You met the rule this codelab is built on: **never `MsgSend` to
> something that can hang**. The next steps show what to use instead.

---

## Step 3: Pulses as heartbeats

**Goal.** Use pulses for "I am alive": an 8-bit code and a value, queued by the kernel, and the
sender never blocks.

**Why it matters.** A heartbeat must cost the sender nothing and must never couple the sender's
fate to the receiver's. `MsgSendPulse` returns immediately (with `EAGAIN` if the kernel cannot
queue it). The receiver cares about *when* each pulse arrived, not what it said.

### The code

The teleop (operator input) loop sends a setpoint to the arm, then a heartbeat to the sentinel
every 5 ms ([`src/teleop/teleop.c`](../../src/teleop/teleop.c), line 279):

```c
if (sen && sipc_send_pulse(sen, SRT_PULSE_HB_TELEOP, (int)(seq & 0x7fffffff)) != 0) {
```

The arm's heartbeat is sent **from inside its 1 kHz control loop**, so it proves that loop
runs, not just that the process exists ([`src/armsim/armsim.c`](../../src/armsim/armsim.c),
line 146):

```c
/* heartbeat from the control loop itself: proves the loop is alive */
if (hb) {
    int rc = sipc_send_pulse(hb, SRT_PULSE_HB_ARM, (int)(ticks & 0x7fffffff));
```

On QNX, `sipc_send_pulse` is one line ([`sipc_qnx.c`](../../src/common/sipc_qnx.c), line 283):

```c
return MsgSendPulse(c->coid, -1, code, (long)value) == -1 ? -errno : 0;
```

The sentinel only records the arrival time and re-arms a timer
([`src/sentinel/sentinel_main.c`](../../src/sentinel/sentinel_main.c), line 391):

```c
static void on_heartbeat(sentinel_t *s, srt_source_t src, int64_t now)
{
    s->seen[src] = true;
    s->last[src] = now;
    arm_deadline(s, src, now);
}
```

### Run it

On the VM (on the host, `./scripts/demo-host.sh` starts the same system):

```sh
cd /data/home/root/sentinel-rt
./run-target.sh 10.0.2.2       # sentinel, armsim, /dev/sentinel, teleop; telemetry to the host
./bin/sentinelctl status
```

### Expected output

Host (verified, 2026-12-03, Linux build started by hand, excerpt):

```
$ sentinelctl status
state: RUN
cause: none
...
teleop_age_ms: 1.11
ctrl_age_ms: 0.65
arm_mode: RUN (acknowledged RUN)
arm_link: connected (pid 2057810)
cmd: #13 RUN acked, last ack rtt 1011.6 us, ack timeout 10 ms, keepalive 100 ms
```

**QNX 8.0 target** (QNX 8.0.0 x86pc, emulated QEMU, no KVM, captured 2026-12-12 04:42 UTC by `scripts/qnx-capture.sh`; raw: [`status.txt`](../qnx-run/status.txt)):

```
$ ./bin/sentinelctl status
state: RUN
cause: none
demand: RUN (none)
latched: RUN (none)
manual_hold: no
reset_grace: no
brake_line: released
uptime_s: 2.6
teleop_age_ms: 1.87
ctrl_age_ms: 1.08
arm_mode: RUN (acknowledged RUN)
arm_link: connected (pid 21585944)
cmd: #26 RUN acked, last ack rtt 2071.9 us, ack timeout 10 ms, keepalive 100 ms
escalations: 0
q_rad: 0.248 0.598 -1.789
tip_m: 0.388 0.098 0.218
nofly_clearance_m: 0.1258
arm_overruns: 1183
arm_jitter_max_us: 7962.5
supervisor_loop_gap_max_ms: 0.0
events: 3
last_event: #3 DEGRADED->RUN cause=none value=0 ack=ok latency_us=1986.8
reaction_latency_us: n=3 p50=2044.2 p99=2228.7 max=2228.7
```

> [!TIP]
> **Check yourself.** Why does armsim send its heartbeat from the control loop and not from a
> separate "heartbeat thread"? *(Answer: a separate thread would keep beating while the control
> loop is frozen. Step 8's "controller hang" scenario is exactly that fault.)*

> [!NOTE]
> **What just happened.** Two producers at different rates (200 Hz and 1 kHz) feed one
> consumer, and neither can be slowed down by it.

---

## Step 4: Deadlines that arrive as messages

**Goal.** Detect a missed heartbeat with a timer whose expiry is a **pulse on the same
channel**, and escalate in stages: warn at 25 ms, hold at 50 ms, stop at 1000 ms (teleop).

**Why it matters.** With every input on one channel (heartbeats, deadlines, operator commands,
joint state) the supervisor is a single thread in a single `MsgReceive` loop at a single
priority. There is no shared state between threads to lock, and the reaction to a deadline
starts as soon as the kernel delivers the pulse.

![Each heartbeat moves the deadline flag; when the heartbeats stop, the flag becomes a pulse](assets/deadline-timeline.svg)

### The code

Creating a timer that delivers a pulse ([`sipc_qnx.c`](../../src/common/sipc_qnx.c), line
286 onwards):

```c
/* SIGEV_PULSE_INT_INIT stores the value in sival_int (and sets
 * SIGEV_FLAG_SIVAL_INT); plain SIGEV_PULSE_INIT would store a pointer.
 * timer_create() events need no MsgRegisterEvent() (timer_create docs). */
struct sigevent ev;
SIGEV_PULSE_INT_INIT(&ev, ch->self_coid, prio, code, value);
if (timer_create(CLOCK_MONOTONIC, &ev, &t->id) == -1) {
```

Arming it at an absolute time (line 328), so the deadline does not drift with the time it
takes to handle the heartbeat:

```c
return timer_settime(t->id, TIMER_ABSTIME, &its, NULL) == -1 ? -errno : 0;
```

Which threshold is next is a pure function, unit-tested on the host
([`src/sentinel/sentinel_core.c`](../../src/sentinel/sentinel_core.c), line 224):

```c
int64_t srt_next_deadline(const srt_cfg_t *cfg, srt_source_t src, int64_t last_ns, int64_t now_ns)
{
    /* ... th[] = warn, hold, stop thresholds for this source ... */
    for (int i = 0; i < 3; i++)
        if (th[i] > 0 && last_ns + th[i] > now_ns)
            return last_ns + th[i];
    return 0;
}
```

And the main loop, where a deadline pulse triggers an evaluation and the next threshold
([`sentinel_main.c`](../../src/sentinel/sentinel_main.c), from line 867):

```c
while (!g_stop) {
    sipc_msginfo_t info;
    rc = sipc_receive(s->ch, &buf, sizeof buf, &info, 200 * SRT_NS_PER_MS);
    /* ... */
    case SRT_PULSE_DEADLINE:
        evaluate(s, now);
        if (info.value >= 0 && info.value < SRT_SRC_COUNT)
            arm_deadline(s, (srt_source_t)info.value, now);
        break;
```

The state machine those evaluations drive:

```mermaid
stateDiagram-v2
    [*] --> HOLD: start (no heartbeats yet)
    HOLD --> RUN: heartbeats fresh
    RUN --> DEGRADED: warn deadline (teleop 25 ms)
    DEGRADED --> HOLD: hold deadline (teleop 50 ms)
    DEGRADED --> RUN: recovered for 100 ms
    HOLD --> RUN: recovered for 250 ms
    HOLD --> SAFE_STOP: stop deadline (latched)
    DEGRADED --> SAFE_STOP: controller stop deadline (latched)
    RUN --> ESTOP: joint velocity, no ack, operator (latched)
    SAFE_STOP --> HOLD: operator reset
    ESTOP --> HOLD: operator reset
```

### Run it

```sh
./bin/faultinj stall 300       # teleop goes silent for 300 ms
tail /tmp/sentinel-rt/sentinel.log
```

### Expected output

Host (verified, 2026-12-03, sentinel log; `value` is the measured silence, `timer_late` how
long after the deadline the pulse was handled):

```
[ 79242.958] sentinel  RUN -> DEGRADED  cause=teleop_stale value=25.02ms  cmd=SLOW ack in 257.8us timer_late=21.4us
[ 79242.983] sentinel  DEGRADED -> HOLD  cause=teleop_stale value=50.03ms  cmd=HOLD ack in 237.7us timer_late=31.5us
[ 79243.489] sentinel  HOLD -> RUN  cause=none value=0  cmd=RUN ack in 947.1us
```

**QNX 8.0 target** (QNX 8.0.0 x86pc, emulated QEMU, no KVM, captured 2026-12-12 04:42 UTC by `scripts/qnx-capture.sh`; raw: [`stall.txt`](../qnx-run/stall.txt)):

```
$ ./bin/faultinj stall 300
$ tail /tmp/sentinel-rt/sentinel.log   # lines written during this step
[  1111.650] sentinel  RUN -> DEGRADED  cause=teleop_stale value=25.74ms  cmd=SLOW ack in 1051.6us timer_late=741.5us
[  1111.676] sentinel  DEGRADED -> HOLD  cause=teleop_stale value=50.67ms  cmd=HOLD ack in 2331.2us timer_late=671.5us
[  1112.187] sentinel  HOLD -> RUN  cause=none value=0  cmd=RUN ack in 1821.1us
```

> [!TIP]
> **Check yourself.** Why `TIMER_ABSTIME` instead of a relative timeout of 25 ms from "now"?
> *(Answer: "now" is when the sentinel got around to handling the heartbeat, which can be later
> than when it arrived. An absolute time computed from the heartbeat's arrival keeps the
> deadline exact.)*

> [!NOTE]
> **What just happened.** The sentinel never asked "is anything late?". The kernel told it,
> through the same mailbox as everything else.

---

## Step 5: Priorities and priority inheritance

**Goal.** Give each thread a fixed `SCHED_FIFO` priority so the supervisor always runs first,
and see how QNX message passing prevents the classic priority inversion.

**Why it matters.** A supervisor that can be starved by a CPU hog is not a supervisor. Fixed
priorities fix that, but create a new problem: a high-priority thread that needs work done by a
low-priority server can be held up by any medium-priority thread. QNX's answer: a server thread
that receives a message (or a pulse) runs at the **sender's priority** until it is done.

![Priority inversion, and how QNX message passing avoids it](assets/priority-inheritance.svg)

| Thread | Priority ([`qnx/README.md`](../../qnx/README.md)) |
| --- | --- |
| sentinel receive loop | 60 |
| `faultinj hog` (default) | 55 |
| armsim control loop (1 kHz) | 50 |
| armsim joint-state publisher | 45 |
| armsim IPC server | 20 base, inherits each sender's priority (command pulses arrive at 60) |
| teleop (200 Hz) | 30 |
| sentinel telemetry thread | 10 |

### The code

Setting the calling thread's priority ([`src/common/srt_util.c`](../../src/common/srt_util.c),
`srt_rt_self`, line 74):

```c
int rc = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
if (rc != 0) {
    srt_log(who, "SCHED_FIFO/%d not permitted (%s); running with default scheduling", prio,
            strerror(rc));
    return -1;
}
```

armsim's IPC thread is deliberately *low* on QNX and relies on inheritance
([`armsim.c`](../../src/armsim/armsim.c), line 372):

```c
#ifdef __QNXNTO__
    int ipc_prio = 20; /* QNX: the server thread inherits each sender's priority */
#else
    int ipc_prio = prio + 5; /* Linux shim: no priority inheritance, so run it high */
#endif
```

Mutexes ask for priority inheritance explicitly (`srt_mutex_init_pi`, line 111):

```c
/* QNX 8.0 supports PTHREAD_PRIO_INHERIT (pthread_mutexattr_setprotocol);
 * its docs do not state the default, so ask for it explicitly. */
pthread_mutexattr_setprotocol(&a, PTHREAD_PRIO_INHERIT);
```

### Run it

As root on the VM, with the system running:

```sh
./bin/faultinj hog --threads 2 --prio 55 --for 3000
./bin/sentinelctl status | grep -E 'state|cause|supervisor_loop_gap_max_ms'
```

### Expected output

The host cannot show this: without root there is no `SCHED_FIFO`, and the programs say so
(host log, verified):

```
sentinel  SCHED_FIFO/60 not permitted (Operation not permitted); running with default scheduling
```

What the host *can* show is the contrast. With two CPU hogs at normal priority, the worst
detect-to-ack latency on the Linux host grew from 1.5 ms to 6.0 ms (200 stalls each,
`bench/run-bench.sh`, see Step 8). The median barely moved. That tail is what priorities are
for.

**QNX 8.0 target** (QNX 8.0.0 x86pc, emulated QEMU, no KVM, captured 2026-12-12 04:42 UTC by `scripts/qnx-capture.sh`; raw: [`hog.txt`](../qnx-run/hog.txt)):

```
$ ./bin/faultinj hog --threads 2 --prio 55 --for 3000
[  1116.553] faultinj  CPU hog: 2 threads at prio 55 for 3000 ms
[  1119.552] faultinj  CPU hog finished
$ tail /tmp/sentinel-rt/sentinel.log   # lines written during this step
$ ./bin/sentinelctl status | grep -E '^(state|cause|brake_line|escalations|supervisor_loop_gap_max_ms|reaction_latency_us):'
state: RUN
cause: none
brake_line: released
escalations: 0
supervisor_loop_gap_max_ms: 0.0
reaction_latency_us: n=1 p50=1225.8 p99=1225.8 max=1225.8
```

> [!TIP]
> **Check yourself.** The hog is *above* the arm controller and *below* the sentinel. Which
> one is the fault being demonstrated, and which one is the guarantee? *(Answer: starving the
> controller is the fault; the sentinel still running on time is the guarantee.)*

> [!NOTE]
> **What just happened.** Priority decides who runs; inheritance makes sure that work done
> *on behalf of* a high-priority thread runs at that priority too, even inside another process.

---

## Step 6: A stop command that can never block

**Goal.** Send safety commands to the arm in a way that cannot block the supervisor, confirm
they took effect, and escalate if they did not.

**Why it matters.** Step 2's trap applied: if the sentinel `MsgSend`s "stop" to a wedged arm
controller, the sentinel is wedged too. Sentinel-RT sends commands **down as pulses** over a
connection made with `ConnectAttach` (a pure kernel call, no message to the server), the arm's
control loop sends an **ack pulse** once the command is *in force*, and an **ack-deadline
timer** bounds the wait. A 100 ms keepalive re-sends the current mode, so a wedge is found even
when nothing changes.

![A stop command that can block versus one that cannot](assets/stop-path.svg)

### The code

Connecting without talking to the server ([`sipc_qnx.c`](../../src/common/sipc_qnx.c),
line 214):

```c
/* A pure kernel call: no message reaches the server, so this cannot
 * block on it (name_open() could, through its connect exchange).
 * QNX 8.0: the first argument is reserved and must be 0 (no node). */
int coid = ConnectAttach(0, (pid_t)addr->pid, addr->chid, _NTO_SIDE_CHANNEL, _NTO_COF_CLOEXEC);
```

Sending a command and arming the ack deadline
([`sentinel_main.c`](../../src/sentinel/sentinel_main.c), `send_cmd`, line 261):

```c
rc = sipc_send_pulse(s->arm, SRT_PULSE_ARM_CMD, SRT_CMD_PACK(seq, mode));
/* ... */
if (rc == 0 || rc == -EAGAIN) {
    /* EAGAIN: armsim's queue is full, i.e. it is not draining it.
     * Treat as sent: the ack deadline will catch it. */
    /* ... */
    if (!s->outstanding) {
        s->outstanding = true;
        s->ack_due_ns = now + s->ack_timeout_ns;
        sipc_timer_arm_abs(s->ack_timer, s->ack_due_ns, 0);
    }
```

armsim applies the mode at its next control tick and only then acks
([`armsim.c`](../../src/armsim/armsim.c), line 129):

```c
/* the command is in force: tell the sentinel (a pulse, never blocks) */
if (ack && hb) {
    int rc = sipc_send_pulse(hb, SRT_PULSE_ARM_ACK, SRT_CMD_PACK(applied_seq, A.mode));
```

When the ack deadline fires, `on_ack_deadline` (line 334) first checks whether armsim exists
at all (a pulse to a dead process fails at once; then the heartbeat rule owns the reaction).
If armsim exists but does not apply commands, it escalates:

```c
s->escalations++;
s->brake = true;
int killed = 0, pid = s->arm_pid;
if (s->kill_on_no_ack && pid > 1 && pid != (int)getpid())
    killed = kill((pid_t)pid, SIGKILL) == 0;
/* ... */
srt_transition_t tr = srt_sm_force(&s->sm, SRT_ST_ESTOP, SRT_RULE_CMD_ACK, waited_ms, now);
```

The brake line is simulated in this project; on real hardware it would be a safe-torque-off
output driven by a separate driver.

### Run it

```sh
./bin/faultinj wedge          # armsim's IPC thread spins forever; its heartbeats continue
./bin/sentinelctl status | grep -E 'state|cause|brake|escal'
```

### Expected output

Host (verified, 2026-12-03, sentinel started with its defaults: ack timeout 10 ms, keepalive
100 ms):

```
sentinel  ESCALATION: armsim (pid 2057810) did not apply command #34 (RUN) within 10.0 ms: brake line asserted, armsim killed (SIGKILL)
sentinel  RUN -> ESTOP  cause=arm_no_ack value=10ms  cmd=STOP (last resort: brake line + kill) timer_late=4.6us
state: ESTOP
cause: arm_no_ack
brake_line: ASSERTED
escalations: 1
```

From `make test` (host integration test, verified): `armsim wedged -> ESTOP (arm_no_ack) after
27.0 ms (bound keepalive 100 + ack 20 ms), worst status round trip meanwhile 0.07 ms`. The
sentinel kept answering queries in well under a millisecond while the controller was wedged.

**QNX 8.0 target** (QNX 8.0.0 x86pc, emulated QEMU, no KVM, captured 2026-12-12 04:42 UTC by `scripts/qnx-capture.sh`; raw: [`wedge.txt`](../qnx-run/wedge.txt)):

```
$ ./bin/faultinj wedge
$ tail /tmp/sentinel-rt/sentinel.log   # lines written during this step
[  1124.610] sentinel  ESCALATION: armsim (pid 22077464) did not apply command #25 (RUN) within 11.0 ms: brake line asserted, armsim killed (SIGKILL)
[  1124.612] sentinel  RUN -> ESTOP  cause=arm_no_ack value=11.03ms  cmd=STOP (last resort: brake line + kill) timer_late=1034.7us
$ ./bin/sentinelctl status | grep -E '^(state|cause|brake_line|escal)'
state: ESTOP
cause: arm_no_ack
brake_line: ASSERTED
escalations: 1
```

> [!TIP]
> **Check yourself.** Why does the ack mean "in force" rather than "received"? *(Answer: in
> the wedge fault, armsim's control loop is healthy but its IPC thread never reads the
> command. A "received" ack would come from the wrong thread and prove nothing about the arm.)*

> [!NOTE]
> **What just happened.** The worst-case reaction to a wedged controller is now a number you
> chose (keepalive + ack timeout), not "until something unblocks".

---

## Step 7: `/dev/sentinel`, a resource manager

**Goal.** Expose the supervisor as a path, so that `cat /dev/sentinel` shows live status and
`echo estop > /dev/sentinel` is an operator E-stop.

**Why it matters.** On QNX a "driver" is an ordinary process that registers a path name. Any
tool that can open a file can now talk to your component: shells, scripts, a maintenance
console. And because the resource manager is a separate process that holds no safety state,
it can crash without touching the supervisor.

```mermaid
flowchart LR
    A["cat /dev/sentinel"] -->|"open() + read(): messages"| B["procnto path manager"]
    B -->|"resolved to"| C["sentinel-dev (resmgr_qnx.c)"]
    C -->|"MsgSend STATUS"| D["sentinel"]
    D -->|"MsgReply: status text"| C
    C -->|"io_read reply"| A
    E["echo estop > /dev/sentinel"] -->|"write(): io_write"| C
    C -->|"MsgSend CTRL estop"| D
```

### The code

[`src/resmgr/resmgr_qnx.c`](../../src/resmgr/resmgr_qnx.c) follows the Resource Manager guide's
sample handlers. Registration (from line 151):

```c
iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
io_funcs.read = io_read;
io_funcs.write = io_write;
iofunc_attr_init(&attr, S_IFCHR | 0666, NULL, NULL);
/* ... */
if (resmgr_attach(dpp, &rattr, DEV_PATH, _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &attr) ==
```

The read handler (line 72), status text in, bytes out:

```c
int status = iofunc_read_verify(ctp, msg, ocb, NULL);
/* ... */
if (ocb->offset == 0)
    refresh_status();
/* ... clamp nbytes to what is left ... */
_IO_SET_READ_NBYTES(ctp, nbytes);
if (nbytes > 0) {
    SETIOV(ctp->iov, status_buf + off, nbytes);
    ocb->offset += (off_t)nbytes;
    ocb->attr->flags |= IOFUNC_ATTR_ATIME;
    return _RESMGR_NPARTS(1);
}
return _RESMGR_NPARTS(0); /* EOF */
```

The write handler (line 100) copies the command with `resmgr_msgget`, forwards it to the
sentinel, and maps a refused reset to `EBUSY`:

```c
if (resmgr_msgget(ctp, buf, n, sizeof(msg->i)) == -1)
    return errno;
/* ... */
int cmd = ctl_parse(buf);
if (cmd <= 0)
    return EINVAL; /* only estop | reset | hold are writable */
```

On the Linux host, [`src/resmgr/devshim_linux.c`](../../src/resmgr/devshim_linux.c) stands in
with a status file and a FIFO.

### Run it

```sh
cat /dev/sentinel
echo estop > /dev/sentinel
head -3 /dev/sentinel
echo reset > /dev/sentinel     # refused (EBUSY) while a stop condition is still active
```

### Expected output

Host (verified, 2026-12-03, with the shim's paths under `$SENTINEL_RUN_DIR/dev/`):

```
$ cat dev/sentinel
state: RUN
cause: none
demand: RUN (none)
latched: RUN (none)
...
$ echo estop > dev/sentinel.ctl
$ head -3 dev/sentinel
state: ESTOP
cause: operator
demand: RUN (none)
```

and in the shim's log: `sentinel-dev 'estop' -> state ESTOP`.

**QNX 8.0 target** (QNX 8.0.0 x86pc, emulated QEMU, no KVM, captured 2026-12-12 04:42 UTC by `scripts/qnx-capture.sh`; raw: [`devsentinel.txt`](../qnx-run/devsentinel.txt)):

```
$ ls -l /dev/sentinel
crw-rw-rw-  1 root root 0,   1 2026-12-12 04:42 /dev/sentinel
$ cat /dev/sentinel
state: RUN
cause: none
demand: RUN (none)
latched: RUN (none)
manual_hold: no
reset_grace: no
brake_line: released
uptime_s: 2.8
teleop_age_ms: 0.38
ctrl_age_ms: 0.49
arm_mode: RUN (acknowledged RUN)
arm_link: connected (pid 22319128)
cmd: #26 RUN acked, last ack rtt 937.3 us, ack timeout 10 ms, keepalive 100 ms
escalations: 0
q_rad: 0.246 0.608 -1.844
tip_m: 0.374 0.094 0.217
nofly_clearance_m: 0.1277
arm_overruns: 1
arm_jitter_max_us: 613.8
supervisor_loop_gap_max_ms: 0.0
events: 3
last_event: #3 DEGRADED->RUN cause=none value=0 ack=ok latency_us=824.7
reaction_latency_us: n=3 p50=1079.0 p99=1149.0 max=1149.0
$ echo estop > /dev/sentinel
$ head -3 /dev/sentinel
state: ESTOP
cause: operator
demand: RUN (none)
$ ./bin/faultinj kill armsim
[  1129.840] faultinj  sent SIGKILL to armsim (pid 22319128): gone after 0.6 ms
$ echo reset > /dev/sentinel || echo "(write refused, exit status $?: expected, the controller is not reporting)"
(write refused, exit status 1: expected, the controller is not reporting)
$ head -3 /dev/sentinel
state: ESTOP
cause: operator
demand: SAFE_STOP (ctrl_heartbeat)
$ tail /tmp/sentinel-rt/sentinel.log   # lines written during this step
[  1129.720] sentinel  RUN -> ESTOP  cause=operator value=0  cmd=STOP ack in 920.3us
[  1130.909] sentinel  operator RESET refused: the controller is not reporting / not reachable
```

> [!TIP]
> **Check yourself.** If `sentinel-dev` crashes, what happens to the arm? *(Answer: nothing.
> It holds no safety state; the sentinel keeps supervising, and the path disappears until the
> resource manager restarts.)*

> [!NOTE]
> **What just happened.** You wrote a device driver without kernel code: a process that
> answers `read` and `write` messages for one path.

---

## Step 8: Break it on purpose and measure the worst case

**Goal.** Run every fault the supervisor is supposed to handle, assert the exact reaction, and
measure reaction latency as a distribution: p50, p99 and **max**, with and without load.

**Why it matters.** A safety claim is not "it usually works". It is a bound that holds in the
worst case you tested, with the faults you care about, under load. Averages hide exactly the
cases that hurt.

### The code

- [`scenarios/`](../../scenarios/README.md): 11 scripted faults, each with its expected state
  sequence and bound; `run.sh` asserts both. The format is a small shell function:

  ```sh
  scenario() {
      inject stall 300
      expect "DEGRADED:teleop_stale@$TELEOP_WARN_MS HOLD:teleop_stale@$TELEOP_HOLD_MS RUN" 3000
      settle RUN
  }
  ```

- [`src/faultinj/faultinj.c`](../../src/faultinj/faultinj.c): stall, latency, drop, runaway,
  freeze, wedge, hog, kill.
- [`bench/latbench.c`](../../bench/latbench.c) and [`bench/run-bench.sh`](../../bench/run-bench.sh):
  N teleop stalls, detection-to-ack latency and timer lateness per stall.
- [`host/viz/viz.py`](../../host/viz/viz.py): the dashboard (state, arm view, deadlines,
  latency histogram with the profile's bound).

### Run it

On the VM, as root, from the deployed directory:

```sh
./run-target.sh stop                                        # the scenarios start their own system
./scenarios/run.sh --bin ./bin                              # all 11, strict profile
N=500 ./run-bench.sh ./bin
N=500 HOG_THREADS=2 HOG_PRIO=45 ./run-bench.sh ./bin
```

On the host: `./scripts/demo-host.sh` (all scenarios with the live dashboard on
`http://127.0.0.1:8080/`) and `N=200 bench/run-bench.sh`.

### Expected output

Host (verified, 2026-12-03, `VIZ=0 ./scripts/demo-host.sh`, strict profile, not root, so no
`SCHED_FIFO`):

```
== Summary: 11 passed, 0 failed, 0 retried (profile strict)
   ...
   reaction_latency_us: n=42 p50=943.8 p99=1349.8 max=1349.8
```

Two of the scenario lines, to show what is being asserted:

```
== 01-network-stall: Network stall: the teleop link goes silent for 300 ms
   $ faultinj stall 300
   ok DEGRADED:teleop_stale@25      #2    RUN       -> DEGRADED  teleop_stale         25.01ms    cmd=SLOW ack=ok          latency=1015.3us t=+23.4ms
   ok HOLD:teleop_stale@50          #3    DEGRADED  -> HOLD      teleop_stale         50.01ms    cmd=HOLD ack=ok          latency=136.9us t=+48.4ms
   ok RUN                           #4    HOLD      -> RUN       none                     0      cmd=RUN  ack=ok          latency=992.7us t=+555.7ms
== 07-controller-crash: Controller crash: armsim is SIGKILLed
   $ faultinj kill armsim
   ok DEGRADED:ctrl_heartbeat@20/noack  #33   RUN       -> DEGRADED  ctrl_heartbeat       20.15ms    cmd=SLOW ack=unreachable t=+20.3ms
   ok SAFE_STOP:ctrl_heartbeat@150/noack  #34   DEGRADED  -> SAFE_STOP ctrl_heartbeat       150.2ms    cmd=STOP ack=unreachable t=+150.4ms
```

(On the host the controller deadlines are 20 / 150 ms; on QNX they are 5 / 25 ms. See
[`scenarios/README.md`](../../scenarios/README.md).)

Benchmark, host (verified, 2026-12-03, `N=200 bench/run-bench.sh`, 200 stalls of 80 ms, 0
missed):

```
  metric (us)                             n        p50        p99        max       mean
  HOLD: detect -> arm ack               200      982.3     1393.6     1539.5      855.0
  DEGRADED: detect -> arm ack           200      881.4     1476.3     1506.1      764.3
  HOLD: timer lateness                  200        8.8      199.0      317.9       27.9
  DEGRADED: timer lateness              200        8.9      254.0      340.0       33.6
  HOLD: last heartbeat -> detect        200    50023.9    50304.8    50326.8    50077.2
```

and with two CPU hogs (`N=200 HOG_THREADS=2 HOG_PRIO=45`, which on a non-root host run at
normal priority):

```
  metric (us)                             n        p50        p99        max       mean
  HOLD: detect -> arm ack               200      974.4     3475.9     6045.9      975.3
  DEGRADED: detect -> arm ack           200      964.6     1643.6     3026.5      904.7
  HOLD: timer lateness                  200        7.9      327.4      342.1       40.6
  DEGRADED: timer lateness              200        9.2      428.4      675.3       44.2
  HOLD: last heartbeat -> detect        200    50026.7    50484.2    53066.0    50114.9
```

How to read it: detection happens at the deadline (50 ms after the last heartbeat, as
designed). "Detect -> arm ack" is about 1 ms at the median because armsim applies a command at
its next 1 kHz control tick and only then acks. The interesting column is **max**: under load
the host's worst case grew about fourfold while its median did not move.

**QNX 8.0 target** (QNX 8.0.0 x86pc, emulated QEMU, no KVM, captured 2026-12-12 04:42 UTC by `scripts/qnx-capture.sh`; raw: [`scenarios-summary.txt`](../qnx-run/scenarios-summary.txt), [`bench.txt`](../qnx-run/bench.txt), [`bench-hog.txt`](../qnx-run/bench-hog.txt)):

Scenarios, ci profile:

```
== Summary: 10 passed, 1 failed, 0 retried (profile ci)
   01-network-stall               PASS
   02-slow-link                   PASS
   03-lossy-link                  PASS
   04-stall-during-approach       FAIL
   05-controller-hang             PASS
   06-wedged-controller           PASS
   07-controller-crash            PASS
   08-joint-velocity-runaway      PASS
   09-nofly-breach                PASS
   10-cpu-hog-storm               PASS
   11-operator-estop              PASS
   escalations: 3
   arm_overruns: 13
   arm_jitter_max_us: 2732.5
   supervisor_loop_gap_max_ms: 0.0
   reaction_latency_us: n=47 p50=1009.6 p99=9283.6 max=9283.6
```

Benchmark, 500 stalls, quiet:

```
Sentinel-RT reaction latency  [qnx]  500 stalls, 0 missed, 0 resets, 0 commands not acked within the sentinel's timeout (excluded below)
  metric (us)                             n        p50        p99        max       mean
  HOLD: detect -> arm ack               500     1017.9     2071.2     2151.7     1187.3
  DEGRADED: detect -> arm ack           500     1007.0     2074.1     2510.8     1201.5
  HOLD: timer lateness                  500      922.7     1125.6     1277.5      693.3
  DEGRADED: timer lateness              500      879.8     1149.6     3533.5      594.9
  HOLD: last heartbeat -> detect        500    50967.9    51174.0    51300.9    50737.0
```

With two CPU hogs (`HOG_THREADS=2 HOG_PRIO=45`), 500 stalls:

```
Sentinel-RT reaction latency  [qnx+hog2@45]  500 stalls, 0 missed, 0 resets, 0 commands not acked within the sentinel's timeout (excluded below)
  metric (us)                             n        p50        p99        max       mean
  HOLD: detect -> arm ack               500      990.6     1227.6     2046.1      968.7
  DEGRADED: detect -> arm ack           500      992.4     1261.0     2167.0      987.3
  HOLD: timer lateness                  500      889.2     1098.0     1272.4      613.2
  DEGRADED: timer lateness              500      860.6     1140.5     8317.0      600.2
  HOLD: last heartbeat -> detect        500    50943.3    51142.8    51329.2    50656.0
```

The claim, checked by `scripts/qnx-fill-docs.py`: the worst HOLD detect -> ack on QNX stays within about one control period plus timer lateness (1100 us): max 2151.7 us quiet, 2046.1 us with the hogs. The claim **does not hold** (the numbers above are what the target measured; this page reports them as they are). Scenarios on QNX (ci profile): 10/11 passed.

The same scenarios in the strict profile on this target: 1/11 passed ([`scenarios-strict.txt`](../qnx-run/scenarios-strict.txt)).

![HOLD detect -> ack latency on QNX 8.0, quiet and with CPU hogs](assets/latency-qnx.svg)

![Dashboard fed live by the QNX 8.0 target](../qnx-run/dashboard-qnx-live.png)

*The dashboard fed live by the QNX target's telemetry (QNX 8.0.0 x86pc, emulated QEMU, no KVM, captured 2026-12-12 04:42 UTC by `scripts/qnx-deploy.sh`).*

> [!TIP]
> **Check yourself.** Why does `run.sh` fail a scenario on an *unexpected* SAFE_STOP even when
> the arm ended up safe? *(Answer: a safety supervisor that stops for the wrong reason has a
> bug too, and on a real robot every false stop is a cost. The assertions check the cause and
> the timing, not just the final state.)*

> [!NOTE]
> **What just happened.** You turned "it is real-time" into numbers with a distribution, and
> recorded the conditions they were measured under.

---

## Wrap-up

What you built maps one to one onto QNX 8.0 features:

| Need | QNX mechanism | Where |
| --- | --- | --- |
| A crashed component cannot take the supervisor down | separate processes on a microkernel | every `src/*` program |
| Heartbeats that cost the sender nothing | `MsgSendPulse` | [`teleop.c`](../../src/teleop/teleop.c), [`armsim.c`](../../src/armsim/armsim.c) |
| Deadlines without polling | `timer_create` + `SIGEV_PULSE`, `TIMER_ABSTIME` | [`sipc_qnx.c`](../../src/common/sipc_qnx.c) |
| One loop, one priority, no locks | everything on one channel, `MsgReceive` | [`sentinel_main.c`](../../src/sentinel/sentinel_main.c) |
| No inversion on the command path | `SCHED_FIFO`, message-driven priority inheritance | [`srt_util.c`](../../src/common/srt_util.c), [`armsim.c`](../../src/armsim/armsim.c) |
| Commands that cannot block the supervisor | pulses over `ConnectAttach`, ack deadline | [`sentinel_main.c`](../../src/sentinel/sentinel_main.c) |
| A scriptable operator interface | resource manager at `/dev/sentinel` | [`resmgr_qnx.c`](../../src/resmgr/resmgr_qnx.c) |

**The pattern, for your own project.** (1) `name_attach` a channel; (2) `ConnectAttach` to it
and create one `SIGEV_PULSE` timer per thing you watch; (3) have every watched component send
`MsgSendPulse` heartbeats from the loop you actually care about; (4) re-arm the timer on each
heartbeat with `TIMER_ABSTIME`; (5) react in the one `MsgReceive` loop; (6) command outputs with
pulses and confirm them with acks under a second deadline. [`minimal/watchdog.c`](minimal/watchdog.c)
is steps 1 to 5 in about 140 lines.

**Next steps.** Measure on real hardware; drop abilities with `procmgr_ability` after start-up
instead of running as root; drive a real brake / safe-torque-off line from a GPIO resource
manager.

---

## Troubleshooting

| Symptom | Likely cause and fix |
| --- | --- |
| `qcc: command not found` | The SDP environment is per shell: `source ~/qnx800/qnxsdp-env.sh`. |
| `qcc` rejects `-MMD -MP` | Drop them from `CPPFLAGS` in the `Makefile` (listed as a known risk in [`qnx/README.md`](../../qnx/README.md)). |
| First QNX build stops on a warning | Everything builds with `-Werror`. `make TARGET=qnx WERROR=` gets binaries while you fix the warning, then fix it. |
| `mkqnximage: --type is required` (or similar) | `--type` is mandatory; use `--type=qemu --arch=x86_64`, in an empty directory. |
| `mkqnximage --run` fails on networking / bridge | Re-check the `bridge.conf` steps in [0.3](#03-qemu-on-the-host) (they need `sudo`). |
| `mkqnximage --getip` seems to hang | It waits until the VM is up; check the console in the `--run` terminal. |
| `ssh` asks for a password | The image was built without `--ssh-ident`; rebuild with it, or use the documented default credentials on a private network only. |
| `name_attach: File exists` / `EEXIST` | Another instance owns the name (only one process may attach a name). Stop it (`./run-target.sh stop`); restarts retry for 2 s (`sipc_chan_create_wait`). |
| `resmgr_attach /dev/sentinel: Operation not permitted` | Registering a path needs `PROCMGR_AID_PATHSPACE`: run `sentinel-dev` as root. |
| `SCHED_FIFO/60 not permitted` | On Linux without root this is expected and harmless for the logic; on QNX run as root (priorities above 63 would also need `PROCMGR_AID_PRIORITY`). |
| `ConnectAttach ... EPERM` to armsim | Possible if `name_attach` channels carry a type ID; root has `PROCMGR_AID_CHANNEL_CONNECT`. Listed as unverified in [`qnx-api-review.md`](../qnx-api-review.md). |
| Dashboard on the host shows nothing from the VM | Start it with `python3 host/viz/viz.py --bind 0.0.0.0` and give `run-target.sh` the host address the VM can reach (QEMU user networking: `10.0.2.2`). |
| Port 8080 or 47000 already in use | `viz.py --http-port 8081 --udp-port 47001` and pass the same port to `sentinel --telemetry`. |
| A strict scenario fails with a huge `supervisor_loop_gap_max_ms` on Linux | The whole host stalled (other load). Re-run on a quiet machine, or use `--profile ci`, which reports such runs as INCONCLUSIVE and retries once. |

From the first QNX run (2026-12-12 04:42 UTC): `make TARGET=qnx` (`-Werror`) succeeded with 0 compiler warnings. On the target every captured step passed except the two scenario runs (`docs/qnx-run/MANIFEST`): the `ci` profile passed 10/11 (scenario 04 failed) and the `strict` profile 1/11.

Noted during that run:

- **Emulated, not real time:** the target is a QEMU x86_64 VM (4 vCPUs, 2 GB) on a host without `/dev/kvm`, so QEMU runs in pure emulation (TCG). Every timing on this page is from that emulated VM, not from QNX on real hardware or under KVM; expect real hardware to be tighter.
- **Profile:** the scenarios were run in the `ci` timing profile (wider detection and ack tolerances, the same thresholds, sequences, acks and latching). In the `strict` profile the emulated VM misses the tight windows (1/11 passed in this run); that output is kept in `docs/qnx-run/scenarios-strict.txt`.
- **Flaky under emulation:** scenario 04 (stall during approach) failed in this run (did not settle back to RUN in time) and passed in the previous full run on the same VM image the same day.
- **Networking:** the VM uses QEMU user-mode networking (ssh forwarded to host port 2222, telemetry to 10.0.2.2) instead of the `virbr0` bridge that `mkqnximage --run` expects.
- **Install:** QNX Software Center CLI `qnxsoftwarecenter_clt`: `-syncLicenseKeys` returned nothing; the licence key had to be activated with `-addLicenseKey` before `-installBaseline com.qnx.qnx800` would run.

---

## Diagram storyboard for the animated visuals

The SVGs above are the static versions. For the video and a future animated version
(3Blue1Brown-style: dark background, one idea per scene, objects that move rather than cut):

1. **Two builds, one microkernel** ([`microkernel.svg`](assets/microkernel.svg)). The same
   `.c` files flow down into two compilers, `gcc` and `qcc`, and land as two binaries. Zoom
   into the QNX guest: a small glowing core labelled `procnto`, and around it every other
   piece (drivers, our processes) as separate bodies in orbit. The camera rests on the core:
   "only this is the kernel".
2. **Three lanes** (Step 2). Client, kernel, server. An envelope leaves the client, whose lane
   turns grey: "SEND-blocked". The server picks it up: "REPLY-blocked". A clock above the
   client runs out. Left half: the server is alive, a small unblock pulse flies to it, it
   answers, the client is freed. Right half: the server is frozen, the pulse waits in its
   inbox, the client stays grey. Caption: "never MsgSend to something that can hang".
3. **Metronomes** (Step 3). Teleop ticks at 200 Hz, the controller at 1 kHz. Each tick sends a
   dot along a wire into the sentinel, where a bar labelled "age" snaps back to zero. The
   teleop metronome stops; its bar grows.
4. **Deadline flags** ([`deadline-timeline.svg`](assets/deadline-timeline.svg)). A heartbeat
   dot every 5 ms, each one dragging a flag 25 ms ahead of it. The dots stop; the flag stays
   put. When time reaches it, the flag folds into a pulse that drops into the sentinel's
   mailbox among the other envelopes, and the state wheel turns to DEGRADED; a second flag at
   50 ms turns it to HOLD. A magnifier on the gap between flag and handling: "timer late: µs".
5. **The elevator** ([`priority-inheritance.svg`](assets/priority-inheritance.svg)). Three
   lanes on a CPU timeline. The low server is preempted by the hog while the high client
   waits, painted red. Rewind; on QNX, the moment the message arrives, the server's lane is
   lifted to the client's height and finishes before the hog can run.
6. **Envelope vs paper plane** ([`stop-path.svg`](assets/stop-path.svg)). Left: the sentinel
   hands armsim a sealed envelope and waits with its hand out; armsim freezes, a padlock
   appears on both. Right: the sentinel throws a paper plane and starts a stopwatch; no plane
   comes back; at 10 ms the stopwatch rings and the sentinel pulls the big red lever (ESTOP,
   brake line) without ever having waited.
7. **The path tree** (Step 7). The QNX path space as a tree (`/`, `/dev`, `/dev/name/local`).
   Our process plants a new leaf, `/dev/sentinel`. `cat` walks to the leaf; the camera follows
   its read request into our process and back out as text. `echo estop` goes down the same road
   and the state wheel snaps to ESTOP.
8. **Two histograms** (Step 8). Linux host on top, QNX below, same log-scale x axis, growing
   live as stalls are injected. The bodies sit close together; the camera pans right to the
   tail. A vertical line marks the bound. Only real data from both runs is used; until the QNX
   run exists, the lower histogram is an empty frame labelled "QNX 8.0: pending".

The QNX CSVs for this scene are in [`docs/qnx-run/bench/`](../qnx-run/bench) (captured 2026-12-12 04:42 UTC).

---

## References

- QNX Everywhere: [introduction](https://www.qnx.com/developers/docs/qnxeverywhere/introduction.html),
  [free licence](https://www.qnx.com/getqnx),
  [Quick Start Target Image for QEMU](https://www.qnx.com/developers/docs/qnxeverywhere/com.qnx.doc.target_images/topic/qsti_qemu/getting_started.html)
- [`mkqnximage` reference (SDP 8.0)](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/m/mkqnximage.html)
- QNX 8.0 C library reference, base
  `https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/`:
  [`name_attach`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/n/name_attach.html),
  [`MsgReceive`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreceive.html),
  [`MsgSend`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgsend.html),
  [`MsgSendPulse`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgsendpulse.html),
  [`TimerTimeout`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/t/timertimeout.html),
  [`ConnectAttach`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/c/connectattach.html),
  [`timer_create`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/t/timer_create.html),
  [`sigevent`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/s/sigevent.html),
  [`resmgr_attach`](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/r/resmgr_attach.html)
- This repository: [`docs/qnx-api-review.md`](../qnx-api-review.md) (every QNX call checked
  against its doc page), [`qnx/README.md`](../../qnx/README.md),
  [`scenarios/README.md`](../../scenarios/README.md), [outline](OUTLINE.md).
