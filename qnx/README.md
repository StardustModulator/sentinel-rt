# Sentinel-RT on QNX 8.0 (QEMU x86_64)

> **Status:** the QNX code paths (`src/common/sipc_qnx.c`, `src/resmgr/resmgr_qnx.c`) were
> checked call by call against the QNX SDP 8.0 documentation
> ([docs/qnx-api-review.md](../docs/qnx-api-review.md)), and `make qnx-check` syntax-checks
> every QNX source against stub prototypes transcribed from those docs. They **have not been
> compiled with `qcc` or run on a target yet**. Expect a round of small portability fixes on
> the first build. Everything else is exercised on the Linux host by `make test`.

- QNX version: QNX SDP 8.0 (QNX OS 8.0)
- Target: QEMU x86_64 image built with `mkqnximage`
- Toolchain: `qcc -Vgcc_ntox86_64` (GCC 12 based)
- Development host: x86_64 Windows or Linux. The SDP 8.0 release notes say "QNX SDP isn't
  supported on macOS anymore" and not on ARM hosts
  ([release notes](https://www.qnx.com/developers/docs/relnotes8.0/com.qnx.doc.release_notes/topic/sdp8_rn.html)).
  `mkqnximage --type=qemu` is documented for Ubuntu hosts only
  ([mkqnximage](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/m/mkqnximage.html)).

## 1. Install the SDP

Get the free non-commercial licence (QNX Everywhere), install QNX SDP 8.0 with the QNX
Software Center into `~/qnx800`, then in every shell you build from:

```sh
source ~/qnx800/qnxsdp-env.sh      # sets QNX_HOST / QNX_TARGET, puts qcc and mkqnximage on PATH
qcc -V                             # should list gcc_ntox86_64
```

## 2. Cross-compile

```sh
make TARGET=qnx                    # -> build/qnx/bin/{sentinel,armsim,teleop,faultinj,
                                   #    sentinelctl,sentinel-dev,latbench,test_*}
```

What changes for `TARGET=qnx` (see the top of the `Makefile`):

| | host | qnx |
| --- | --- | --- |
| compiler | `gcc` | `qcc -Vgcc_ntox86_64` |
| IPC | `sipc_linux.c` (AF_UNIX + timerfd shim) | `sipc_qnx.c` (native message passing) |
| `sentinel-dev` | `devshim_linux.c` (status file + FIFO) | `resmgr_qnx.c` (`/dev/sentinel`) |
| feature macros | `-D_GNU_SOURCE` | `-D_QNX_SOURCE` (needed with `-std=c11`, which otherwise hides POSIX symbols: qcc page) |
| dependency files | `-MMD -MP` | none (for qcc `-M` means "generate a mapfile"); rebuild from clean after header edits |
| libraries | `-pthread -lm` | `-lsocket -lm`: `libsocket.so` (io-sock has no static `libsocket.a`), `libm`; pthreads, `Msg*`, `name_*`, `dispatch_*`, `resmgr_*`, `iofunc_*` are in libc, and qcc ignores `-pthread` |

Sources for each row: the [qcc page](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/q/qcc.html),
the [io-pkt to io-sock migration notes](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.qnxsdp.migration/topic/migrate_app.html)
and the "Library:" line of each C library reference page (see
[docs/qnx-api-review.md](../docs/qnx-api-review.md#re-check-2026-12-11)).

If the first build trips over warnings that are fatal under `-Werror`, `make TARGET=qnx WERROR=`
gets binaries while you fix them.

## 3. Build and boot the QEMU image

```sh
mkdir -p ~/qnx-target/sentinel-vm && cd ~/qnx-target/sentinel-vm
mkqnximage --type=qemu --arch=x86_64 --ssh-ident=$HOME/.ssh/id_ed25519.pub --build
mkqnximage --run                   # boots the VM (console in this terminal); --run=-h: headless
# in another terminal:
mkqnximage --getip                 # the target's IP address
```

All of these options are on the
[mkqnximage page](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.utilities/topic/m/mkqnximage.html).
It has no QEMU example (its one example is `--type=vmware`), so the command above is assembled
from the synopsis. `--ssh-ident` is described as "the path to an ssh identity file": whether it
wants the public or the private key is not stated. Try the `.pub` file first. `--getip` relies on
multicast DNS. If it fails, read the address from `ifconfig` on the console and pass
`--assumed-ip=<ip>`. Images have the users `root`, `qnxuser` and `user1`..`user6`, each with its
own name as password. sshd permits root logins, and `/data` is always read-write.
`mkqnximage --help` lists the rest (`--clean`, `--hostname`, `--stop`, `--wipe`, …). QEMU
networking on the host may need a bridge/tap set up with `sudo` the first time; follow
what `mkqnximage --run` prints.

## 4. Deploy and run

```sh
cd /path/to/qnx-sentinel-rt
qnx/deploy.sh                      # or: qnx/deploy.sh <target-ip>
ssh root@<target-ip>
cd /data/home/root/sentinel-rt
./run-target.sh 10.0.2.2           # telemetry to the host (QEMU's view of it) + localhost
cat /dev/sentinel
./bin/faultinj stall 300           # -> HOLD within the 50 ms deadline, then back to RUN
./bin/faultinj hog --threads 2 --prio 55 --for 3000
                                   # starves armsim (prio 50); sentinel (prio 60) still
                                   # detects the missing heartbeats -> SAFE_STOP
echo reset > /dev/sentinel
slay armsim                        # controller crash -> SAFE_STOP
./run-target.sh stop
```

On the host, run the dashboard bound to an address the VM can reach:

```sh
python3 host/viz/viz.py --bind 0.0.0.0 --udp-port 47000 --http-port 8080
```

Run the tests and the benchmark on the target as root (SCHED_FIFO and path registration
need it):

```sh
./bin/test_core && ./bin/test_ipc && ./bin/test_kin && ./bin/test_arm
./bin/test_integration ./bin
./scenarios/run.sh --bin ./bin       # the 11 fault scenarios, strict profile
N=500 ./run-bench.sh ./bin
N=500 HOG_THREADS=2 HOG_PRIO=45 ./run-bench.sh ./bin
```

`run-bench.sh` writes CSVs to `build/bench/` on the target; `scp` them back for the
histograms.

## QNX APIs used, and where

| API | File |
| --- | --- |
| `name_attach`, `name_detach`, `name_open`, `name_close` | `src/common/sipc_qnx.c` |
| `MsgReceive`, `MsgReply`, `MsgError`, `MsgSend`, `MsgSendPulse` | `src/common/sipc_qnx.c` |
| `TimerTimeout` (receive timeout; send+reply timeout) | `src/common/sipc_qnx.c` |
| `ConnectAttach(0, pid, chid, _NTO_SIDE_CHANNEL, _NTO_COF_CLOEXEC)`: the sentinel's never-blocking command connection to armsim, and timer self-connections | `src/common/sipc_qnx.c` (`sipc_connect_addr`, `sipc_timer_create`) |
| `MsgSendPulse` for **stop/hold commands and their acks** (never blocks) + `timer_create` ack deadline | `src/sentinel/sentinel_main.c`, `src/armsim/armsim.c` |
| `timer_create` + `SIGEV_PULSE_INT_INIT`, `timer_settime(TIMER_ABSTIME)` | `src/common/sipc_qnx.c` |
| `_IO_CONNECT` / system-message rejection, `_PULSE_CODE_DISCONNECT` / `_PULSE_CODE_UNBLOCK` (`MsgError(rcvid, -1)`) / `_PULSE_CODE_COIDDEATH` handling, `_msg_info.pid` | `src/common/sipc_qnx.c` |
| `dispatch_create`, `resmgr_attach`, `iofunc_func_init`, `iofunc_attr_init`, `iofunc_read_verify`, `iofunc_write_verify`, `resmgr_msgget`, `dispatch_block`/`dispatch_handler` | `src/resmgr/resmgr_qnx.c` |
| `clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME)`, `pthread_setschedparam(SCHED_FIFO)`, `PTHREAD_PRIO_INHERIT`, `mlockall` | `src/common/srt_util.c`, `src/armsim/armsim.c` |

## Priorities (defaults)

| Thread | Priority |
| --- | --- |
| sentinel receive loop | 60 |
| `faultinj hog` (default) | 55 |
| armsim control loop (1 kHz) | 50 |
| armsim joint-state publisher | 45 |
| armsim IPC server | 20 base, inherits each sender's priority (command pulses arrive at 60) |
| teleop (200 Hz) | 30 |
| sentinel telemetry thread | 10 |

## Known risks on first target run

- ~~`name_attach()` channels are created with `_NTO_CHF_UNBLOCK`, so a sentinel `MsgSend` to a
  wedged armsim could block past its timeout.~~ Fixed by design: arm commands are pulses over a
  `ConnectAttach` connection, acked by pulses, with an ack deadline that escalates to ESTOP,
  the brake line and `SIGKILL` of armsim (see the top of `src/sentinel/sentinel_main.c`).
- `ConnectAttach` to armsim's channel: if `name_attach` channels carry a non-zero type ID,
  `PROCMGR_AID_CHANNEL_CONNECT` is needed (root has it; unverified).
- The QNX build writes no dependency files (the qcc page gives `-M` another meaning and does not
  list `-MMD`/`-MP`), so after editing a header run `rm -rf build/qnx` before `make TARGET=qnx`
  (`scripts/qnx-deploy.sh` always builds from clean).
- The resource manager follows the 8.0 guide's sample handlers (`resmgr_msgget`,
  `_RESMGR_NPARTS(0)`, `io_funcs.read64 = io_read`, the `srcmsglen` length check in `io_write`).
- `run-target.sh` and `scenarios/run.sh` run under QNX's `sh`, a public-domain Korn shell (pdksh).
  `sleep` with a fraction (`sleep 0.1`) needs the image's `sleep`, a toybox command, to accept
  fractions. Upstream toybox's does, but the QNX docs don't say so. `run-target.sh` falls back to
  `sleep 1`. `slay` is a documented QNX utility.
- Telemetry to the host relies on QEMU user networking (`10.0.2.2`) or the bridge `mkqnximage` sets up.
