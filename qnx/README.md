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
| feature macros | `-D_GNU_SOURCE` | `-D_QNX_SOURCE` |
| libraries | `-pthread -lm` | `-lsocket -lm` (pthreads are in libc) |

If the first build trips over warnings that are fatal under `-Werror`, `make TARGET=qnx WERROR=`
gets binaries while you fix them.

## 3. Build and boot the QEMU image

```sh
mkdir -p ~/qnx-target/sentinel-vm && cd ~/qnx-target/sentinel-vm
mkqnximage --type=qemu --arch=x86_64 --ssh-ident=$HOME/.ssh/id_ed25519.pub --build
mkqnximage --run                   # boots the VM (console in this terminal)
# in another terminal:
mkqnximage --getip                 # the target's IP address
```

`mkqnximage --help` lists the rest (`--clean`, `--data-size`, `--hostname`, …). QEMU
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
- `-MMD -MP` dependency flags are passed to `qcc`; drop them from `CPPFLAGS` if `qcc` rejects them.
- The resource manager follows the 8.0 guide's sample handlers (`resmgr_msgget`, `_RESMGR_NPARTS(0)`).
- Telemetry to the host relies on QEMU user networking (`10.0.2.2`) or the bridge `mkqnximage` sets up.
