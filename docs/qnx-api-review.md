# QNX 8.0 API review

Every QNX-specific call in `src/` was checked against the official QNX SDP 8.0 documentation
on 2026-12-03. This page lists, for each call, where we use it, what the docs say, and what we
changed.

> **Still no QNX build.** No QNX SDP or `qcc` was available. What exists is `make qnx-check`:
> `gcc -fsyntax-only -D__QNXNTO__` of every source the QNX build compiles, against stub
> headers (`tools/qnxstub/`). Their **prototypes** are transcribed from the pages below;
> since the 2026-12-11 re-check, so are the struct members and header placement where the docs
> give them, but most constant values are still placeholders. It catches signature mismatches
> (it found one, `msglen` signedness). It does **not** replace a `qcc` build against the
> SDP headers, linking, or running on the target.

Base URL for the C library reference:
`https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/` (abbreviated
`lib_ref/` below).

## Summary of changes

| Change | Why (doc) |
| --- | --- |
| **Arm commands are pulses with an ack deadline, not `MsgSend`** (task 4) | `TimerTimeout`: on a channel with `_NTO_CHF_UNBLOCK` (which `name_attach` sets), a REPLY-blocked `MsgSend` does not unblock on its timeout until the server replies. A wedged armsim would have blocked the sentinel forever. |
| Command connection made with `ConnectAttach(0, pid, chid, _NTO_SIDE_CHANNEL, _NTO_COF_CLOEXEC)` from armsim's published address | `ConnectAttach` is a pure kernel call with no blocking state. `name_open` goes through the server, so a hung armsim could block it. |
| `_PULSE_CODE_UNBLOCK` answered with `MsgError(rcvid, -1)` (was hard-coded `ETIMEDOUT`) | `MsgError`: `-1` is valid exactly while handling an unblock pulse, and returns the error the kernel stored (`ETIMEDOUT` or `EINTR`). |
| `_PULSE_CODE_COIDDEATH` handled (ignored, with a comment) | `name_attach(NULL, …)` creates the channel with `_NTO_CHF_COID_DISCONNECT`, so the pulse arrives. |
| All system messages (`type <= _IO_MAX`) rejected with `ENOSYS`; previously only `_IO_BASE < type <= _IO_MAX` | The `name_attach` example rejects `0.._IO_MAX`. `_IO_CONNECT` is still answered `EOK` (older `name_open` sent it; harmless). |
| `MsgReceive` result typed `rcvid_t`; `_msg_info.msglen/srcmsglen` treated as signed | `MsgReceive` returns `rcvid_t`. `_msg_info64` uses `ssize64_t`. |
| Sender pid taken from `_msg_info.pid` | It is documented. The sentinel uses it as the last-resort kill target instead of trusting the payload. |
| `MsgSendPulse` value passed as `long` | The 8.0 prototype is `int MsgSendPulse(int, int, int, long)`. |
| Timer events built with `SIGEV_PULSE_INT_INIT` | `SIGEV_PULSE_INIT` stores the value in `sival_ptr`; the `_INT_` variant stores `sival_int`, which is what we read. |
| `ConnectAttach` first argument documented as `reserved` (0) | QNX 8.0 has no node-descriptor argument; the old `ND_LOCAL_NODE` comment was wrong. |
| resmgr `io_write`: `resmgr_msgget()` instead of `MsgRead()`, returns `_RESMGR_NPARTS(0)`, includes `<sys/resmgr.h>` | Resource Manager guide sample handler; `resmgr_msgget` is recommended because it copies what is already received first. |
| `PTHREAD_PRIO_INHERIT` requested unconditionally on QNX | Supported per `pthread_mutexattr_setprotocol`; the default protocol is not stated, so we don't rely on it. |
| `test_ipc` expected a REPLY-blocked send to time out on its own | That is not what QNX does on a `name_attach` channel, so the test would have failed on the target. The Linux shim now mirrors QNX, and the test asserts the QNX behaviour. |
| Restart: `sipc_chan_create_wait()` retries `EEXIST` | `name_attach`: only one process may attach a name; a restart can race the dying instance. |

## Call by call

### Message passing (`src/common/sipc_qnx.c`)

| Call | Doc | Used in | Checked | Change |
| --- | --- | --- | --- | --- |
| `ChannelCreate` | `lib_ref/c/channelcreate.html` | not called directly (`name_attach(NULL, …)` creates the channel) | flags and their kernel pulses: `_NTO_CHF_DISCONNECT` → `_PULSE_CODE_DISCONNECT` (must `ConnectDetach(scoid)`), `_NTO_CHF_UNBLOCK` → `_PULSE_CODE_UNBLOCK` (value = rcvid), `_NTO_CHF_COID_DISCONNECT` → `_PULSE_CODE_COIDDEATH` (value = coid); a public channel (no `_NTO_CHF_PRIVATE`) needs `PROCMGR_AID_PUBLIC_CHANNEL` | handle COIDDEATH; documented in the file header |
| `name_attach` / `name_detach` | `lib_ref/n/name_attach.html` | `sipc_chan_create` | `name_attach_t *name_attach(dispatch_t *, const char *, unsigned)`, headers `<sys/iofunc.h>` `<sys/dispatch.h>`; flags "currently not used"; with `dpp == NULL` the channel gets COID_DISCONNECT, UNBLOCK, DISCONNECT; `EEXIST` for a duplicate; reject system messages `0.._IO_MAX`; receive buffer ≥ `struct _pulse` (ours is 4096 bytes) | system-message range; COIDDEATH; `sipc_chan_create_wait` |
| `name_open` / `name_close` | `lib_ref/n/name_open.html`, `lib_ref/n/name_close.html` | `sipc_connect` (teleop → armsim, armsim → sentinel, tools → sentinel) | `int name_open(const char *, int)` returns a side-channel coid; `name_close(coid)` is for those coids only | `ConnectAttach` coids are now closed with `ConnectDetach`; `name_open` is no longer on the safety path, and armsim's 1 kHz loop no longer calls it (its publisher thread opens the heartbeat connection) |
| `ConnectAttach` / `ConnectDetach` | `lib_ref/c/connectattach.html` | timer self-connection; **`sipc_connect_addr`** (sentinel → armsim command pulses) | `int ConnectAttach(uint32_t reserved, pid_t pid, int chid, unsigned index, int flags)`; `reserved` = 0; `pid` 0 = this process; `_NTO_SIDE_CHANNEL` in `index`; `_NTO_COF_CLOEXEC`; no blocking states; `EPERM` for a private channel or a typed channel without `PROCMGR_AID_CHANNEL_CONNECT` | new non-blocking connect; `_NTO_COF_CLOEXEC`; comment fixed |
| `MsgSend` | `lib_ref/m/msgsend.html` | `sipc_send` (setpoints, joint state, operator/tool requests) | `long MsgSend(int, const void *, size_t, void *, size_t)`; `ESRCH` if the server dies while SEND- or REPLY-blocked; SEND vs REPLY blocked states | no longer used towards a process that may hang: the sentinel never sends to armsim. Remaining uses block only clients (teleop, armsim's publisher, tools), which is acceptable: a blocked teleop stops heartbeating and the sentinel reacts |
| `MsgReceive` | `lib_ref/m/msgreceive.html`, `lib_ref/m/_msg_info.html` | `sipc_receive` | `rcvid_t MsgReceive(int, void *, size_t, struct _msg_info *)`; returns 0 for a pulse (and does not fill `info`); `_msg_info` has `pid`, `tid`, `msglen`, `srcmsglen`, `flags` (`_NTO_MI_UNBLOCK_REQ`); `msglen` is `ssize64_t` on 64-bit | `rcvid_t`; signedness fix; `info->pid` |
| `MsgReply` | `lib_ref/m/msgreply.html` | `sipc_reply` | `int MsgReply(rcvid_t, long status, const void *, size_t)`; status must not be negative (use `MsgError`) | explicit `long`; comment |
| `MsgError` | `lib_ref/m/msgerror.html` | `sipc_reply`, unblock handling | `int MsgError(rcvid_t, int)`; `-1` only while handling an unblock pulse (client gets the stored `ETIMEDOUT`/`EINTR`); `EOK` makes `MsgSend` succeed | unblock → `MsgError(rcvid, -1)` |
| `MsgSendPulse` | `lib_ref/m/msgsendpulse.html` | `sipc_send_pulse`: heartbeats, **arm commands and acks** | `int MsgSendPulse(int coid, int priority, int code, long value)`; never blocks; `EAGAIN` when the kernel cannot queue it; priority `-1` = caller's; codes `_PULSE_CODE_MINAVAIL.._PULSE_CODE_MAXAVAIL` (ours are 1..7); cross-UID needs `PROCMGR_AID_CONNECTION` | `long` value; it now carries the safety-critical path. `EAGAIN` is treated as sent, and the ack deadline catches it |
| `MsgReceivePulse` | `lib_ref/m/msgreceivepulse.html` | not used | `int MsgReceivePulse(int, void *, size_t, struct _msg_info *)`; returns `int` and leaves messages queued | none. Our channels take messages and pulses on one receive loop. A pulse-only command channel in armsim could use it (noted as an option) |
| `TimerTimeout` | `lib_ref/t/timertimeout.html` | `sipc_receive` (receive timeout), `sipc_send` (send+reply timeout) | `int TimerTimeout(clockid_t, uint32_t flags, const struct sigevent *, const uint64_t *ntime, uint64_t *otime)`; one-shot, applies to the **next kernel call** (we make no call between it and `MsgReceive`/`MsgSend`); `NULL` notify = `SIGEV_UNBLOCK`; the `_NTO_CHF_UNBLOCK` caveat above | none to the call; the stop-path redesign follows from it |

### Timers and scheduling

| Call | Doc | Used in | Checked | Change |
| --- | --- | --- | --- | --- |
| `timer_create` / `timer_settime` / `timer_delete` | `lib_ref/t/timer_create.html` | `sipc_timer_*` (deadline, tick, ack-deadline timers) | `int timer_create(clockid_t, struct sigevent *, timer_t *)`; `CLOCK_MONOTONIC` allowed; `SIGEV_PULSE` recommended; "the event doesn't need to be registered"; cross-UID pulse needs `PROCMGR_AID_CONNECTION`; ≤ 50 timer events fire per clock tick | none |
| `SIGEV_PULSE_INIT` | `lib_ref/s/sigevent.html` (`s/sigev_pulse_init.html` is a 404) | `sipc_timer_create` | `SIGEV_PULSE_INIT(&event, coid, priority, code, value)` stores `sival_ptr`; `SIGEV_PULSE_INT_INIT` stores `sival_int` and sets `SIGEV_FLAG_SIVAL_INT`; priority must be in range (or `SIGEV_PULSE_PRIO_INHERIT`); "by default, you can use only registered events" (`procnto -U`), which the `timer_create` page exempts | `SIGEV_PULSE_INT_INIT` |
| `pthread_setschedparam` | `lib_ref/p/pthread_setschedparam.html` | `srt_rt_self` | returns the error number (not -1/errno), which the code handles; priorities above the unprivileged maximum (usually 63, `procnto -P`) need `PROCMGR_AID_PRIORITY`. Ours top out at 60 | none |
| `clock_nanosleep` | `lib_ref/c/clock_nanosleep.html` | `srt_sleep_until` (armsim 1 kHz loop, teleop 200 Hz) | `int clock_nanosleep(clockid_t, int, const struct timespec *, struct timespec *)`; `TIMER_ABSTIME`; returns the error number directly, and the code compares it with `EINTR` | none |
| `pthread_mutexattr_setprotocol` | `lib_ref/p/pthread_mutexattr_setprotocol.html` | `srt_mutex_init_pi` | `PTHREAD_PRIO_INHERIT` supported; default not stated | requested unconditionally on QNX |
| `mlockall` | `lib_ref/m/mlockall.html` | `srt_rt_self` | in 8.0 all memory is locked anyway; the call "does nothing" and returns 0 | none |
| `ThreadCtl` | `lib_ref/t/threadctl.html` | not used | `_NTO_TCTL_IO` / `_IO_PRIV` are "no longer recommended" (use `_NTO_TCTL_IO_LEVEL`); needs `PROCMGR_AID_IO` | none (no I/O privileges needed; a real brake GPIO driver would need it) |
| `procmgr_ability` | `lib_ref/p/procmgr_ability.html`, abilities reference `com.qnx.doc.security.system/topic/manual/abilities_reference.html` | not called | variadic `int procmgr_ability(pid_t, unsigned, ...)`. Abilities we rely on: `PUBLIC_CHANNEL` (name_attach, dispatch_create), `PATHSPACE` (resmgr_attach), `PRIORITY` (only above 63), `SIGNAL`/`CONNECTION` (only across UIDs) | none. We run as root. Locking abilities after start-up is future hardening |
| `kill` (sentinel's last resort) | `lib_ref/k/kill.html` | `on_ack_deadline` | other process needs the same real/saved UID or `PROCMGR_AID_SIGNAL` (`EPERM` otherwise) | none (same UID). SIGKILL of a SIGSTOPped process is not stated for QNX, but is POSIX |

### `/dev/sentinel` resource manager (`src/resmgr/resmgr_qnx.c`)

| Call | Doc | Checked | Change |
| --- | --- | --- | --- |
| `dispatch_create` | `lib_ref/d/dispatch_create.html` | `dispatch_t *dispatch_create(void)`; creates a public channel (`PROCMGR_AID_PUBLIC_CHANNEL`) | none |
| `resmgr_attach` | `lib_ref/r/resmgr_attach.html` | `int resmgr_attach(dispatch_t *, resmgr_attr_t *, const char *, enum _file_type, unsigned, const resmgr_connect_funcs_t *, const resmgr_io_funcs_t *, RESMGR_HANDLE_T *)`; headers include `<sys/resmgr.h>`; the function tables are stored, not copied (ours are static); `_FTYPE_ANY`; needs `PROCMGR_AID_PATHSPACE` | `#include <sys/resmgr.h>` |
| `iofunc_func_init` | `lib_ref/i/iofunc_func_init.html` | `void iofunc_func_init(unsigned, resmgr_connect_funcs_t *, unsigned, resmgr_io_funcs_t *)` with `_RESMGR_CONNECT_NFUNCS` / `_RESMGR_IO_NFUNCS`; the defaults act like /dev/null, so we override read and write | none |
| `iofunc_attr_init` | `lib_ref/i/iofunc_attr_init.html` | a macro over `iofunc_attr_init_sized(attr, mode, dattr, info, size)` | none |
| `dispatch_context_alloc` (= `resmgr_context_alloc`) | `lib_ref/r/resmgr_context_alloc.html` | `resmgr_context_alloc` "simply calls `dispatch_context_alloc()`" | none |
| `dispatch_block` / `dispatch_handler` | `lib_ref/d/dispatch_block.html`, `lib_ref/d/dispatch_handler.html` | the loop must handle `dispatch_block() == NULL` (we retry on `EINTR`); on timeout `rcvid` is -1 | none |
| `iofunc_read_verify` / `iofunc_write_verify` | `lib_ref/i/iofunc_read_verify.html`, `lib_ref/i/iofunc_write_verify.html` | `int …(resmgr_context_t *, io_read_t *|io_write_t *, iofunc_ocb_t *, int *nonblock)`; handlers start with them and continue only on `EOK` | none |
| `_IO_READ_GET_NBYTES` / `_IO_SET_READ_NBYTES`, `SETIOV`, `_RESMGR_NPARTS` | Resource Manager guide, sample `io_read` (`com.qnx.doc.neutrino.resmgr/topic/read_write_Sample_IO_READ.html`); `lib_ref/r/_resmgr_nparts.html` (`i/_io_set_read_nbytes.html` is a 404) | the sample's sequence: verify, reject `xtype`, clamp to what is left, `SETIOV(ctp->iov, …)`, `_IO_SET_READ_NBYTES`, advance `ocb->offset`, set `IOFUNC_ATTR_ATIME` only if bytes > 0, `return _RESMGR_NPARTS(nparts)` with `nparts_max = 1` | none (it already matched) |
| `_IO_WRITE_GET_NBYTES` / `_IO_SET_WRITE_NBYTES`, `resmgr_msgget` | sample `io_write` (`read_write_Sample_IO_WRITE.html`), `lib_ref/r/resmgr_msgget.html` | `ssize_t resmgr_msgget(resmgr_context_t *, void *, size_t, size_t offset)` with offset `sizeof(msg->i)`; `return _RESMGR_NPARTS(0)` | `resmgr_msgget` instead of `MsgRead`; return value |
| `resmgr_msgwrite` | `lib_ref/r/resmgr_msgwrite.html` | `ssize_t resmgr_msgwrite(resmgr_context_t *, const void *, size_t, size_t)` | not used: read replies go out through `ctp->iov` |

## What is still unverified on QNX

- A `qcc -Vgcc_ntox86_64` build with `-Werror` against the real headers. Struct layouts,
  `rcvid_t`'s real width, whether `sigval` has `sival_long`/`sival_ulong`, and the exact header
  that declares each symbol are all unchecked.
- Runtime behaviour on the target: `name_attach` name clashes on restart (`EEXIST` timing), the
  unblock-pulse path, `ConnectAttach` to armsim's channel (if `name_attach` channels have a
  non-zero type ID, `PROCMGR_AID_CHANNEL_CONNECT` would be needed), `SIGEV_PULSE` delivery
  priority, and the resource manager under `cat` / `echo`.
- Whether a known stale-unblock race matters in practice. If a client's timeout fires while the
  server is already replying, a stale `_PULSE_CODE_UNBLOCK` can arrive after the reply. If that
  client has meanwhile sent a new message with the same rcvid, `MsgError(rcvid, -1)` could fail
  that message spuriously. Our clients treat `ETIMEDOUT` as retryable.
- The bounded-reaction claims (ack deadline 10 ms, controller 5/25 ms) need measuring on the
  target under `faultinj hog`, which is what `bench/run-bench.sh` and `scenarios/run.sh` are for.

## Re-check, 2026-12-11

Every page was fetched again from the public QNX 8.0 docs, and again **without a QNX SDP or
`qcc`**. Nothing here was compiled or run on QNX. This pass looked at three things: what the
Dec 3 review left unverified, the header that declares each symbol, and each page's "Library:"
line. These pages are 404s: `m/_pulse.html` (the real page is `p/_pulse.html`),
`s/sigev_pulse_init.html`, `s/sigev_pulse_int_init.html`, `i/iofunc_attr_init_sized.html`,
`i/io_read_t.html`, `i/io_write_t.html`, `i/_io_set_read_nbytes.html`, `i/iov_t.html`,
`d/dispatch_context_t.html`, `r/resmgr_attr_t.html`, and `s/socket.html` / `s/sendto.html` /
`g/getaddrinfo.html` / `s/setsockopt.html`. The socket calls are documented in the io-sock guide,
which points to the FreeBSD man pages.

### Changes

| Change | Why (doc) |
| --- | --- |
| `resmgr_qnx.c`: `io_funcs.read64 = io_read` | 8.0 `resmgr_io_funcs_t` has `read64` ("Handle _IO_READ64 messages", default none). The guide's 8.0 sample `io_read` sets it (`com.qnx.doc.neutrino.resmgr/topic/read_write_Sample_IO_READ.html`). `write64` is left unset because the `io_write` sample doesn't set it. |
| `resmgr_qnx.c` `io_write`: returns `EBADMSG` if `nbytes` exceeds `ctp->info.srcmsglen - ctp->offset - sizeof(io_write_t)` | The guide's sample `io_write` ("Filter out malicious write requests…"). We do the same test in signed arithmetic, so a short message cannot wrap. |
| `resmgr_qnx.c` `io_write`: the string is terminated at what `resmgr_msgget()` returned | `r/resmgr_msgget.html`: "The number of bytes read, or -1". |
| Stubs: each symbol moved to the header its page names; convenience includes removed | See the table below. A missing `#include` now fails `qnx-check`, and so does `<sys/resmgr.h>` before `<sys/iofunc.h>` (the note on `r/resmgr_attach.html` and `r/resmgr_io_funcs_t.html`). |
| Stubs: `EOK` moved out of `<sys/neutrino.h>` into `<errno.h>` | `e/errno.html` lists `EOK 0`. |
| Stubs: struct members, types and order transcribed | `p/_pulse.html`, `m/_msg_info.html`, `n/name_attach.html`, `r/resmgr_attach.html` (`resmgr_attr_t`), `r/resmgr_context_t.html`, `r/resmgr_io_funcs_t.html`, `r/resmgr_connect_funcs_t.html`, `i/iofunc_attr_t.html`, `i/iofunc_ocb_t.html`. |
| Stubs: `SIGEV_PULSE_INT_INIT` / `SIGEV_PULSE_INIT` / `SIGEV_PULSE_PTR_INIT` check their arguments | `s/sigevent.html`: `int sigev_coid`, `short sigev_priority`, `short sigev_code`, `sival_int` (INT) or `sival_ptr` (plain/PTR). The stub rejects an integer passed to the pointer variants. |
| `qnx-check`: `-D_QNX_SOURCE -D_XOPEN_SOURCE=700 -D_DEFAULT_SOURCE` instead of `-D_GNU_SOURCE` | Uses the same `-D_QNX_SOURCE` as `TARGET=qnx`. glibc ignores `_QNX_SOURCE`, so POSIX/XSI plus glibc's default set (`usleep`) is requested explicitly. The new flags also stop GNU-only extensions from passing the check unnoticed. All 23 files pass. |
| `TARGET=qnx`: no dependency flags (`override CPPFLAGS` drops `-MMD -MP`); `scripts/qnx-deploy.sh` builds from clean | qcc page (`com.qnx.doc.neutrino.utilities/topic/q/qcc.html`): `-M` means "Generate a mapfile". `-MMD` and `-MP` are not listed. Preprocessor options would go through `-Wp`; untested, so the first build does without them. |
| `qnx/run-target.sh`: `${0%/*}` instead of `dirname`, and `sleep 0.2 \|\| sleep 1` | QNX `sh` is "a public-domain version of the Korn shell" (`utilities/topic/s/sh.html`). `sleep` and `dirname` are toybox commands (`utilities/topic/t/toybox.html`), which may not be in the image, and the page says nothing about fractional seconds. |

### Headers and libraries (from each page's Synopsis and "Library:" line)

| Symbols | Header(s) in the synopsis | Library |
| --- | --- | --- |
| `MsgReceive`, `MsgReceivePulse`, `MsgReply`, `MsgError`, `MsgSend`, `MsgSendPulse`, `MsgRead`, `TimerTimeout`, `ConnectAttach`, `ConnectDetach`, `ChannelCreate`, `struct _pulse`, `struct _msg_info` | `<sys/neutrino.h>` | libc |
| `name_attach`, `name_detach`, `name_open`, `name_close` | `<sys/iofunc.h>` + `<sys/dispatch.h>` (the page's example includes only `<sys/dispatch.h>`) | libc |
| `dispatch_create`, `dispatch_context_alloc`, `dispatch_block`, `dispatch_handler`, `resmgr_context_alloc` | `<sys/iofunc.h>` + `<sys/dispatch.h>` | libc |
| `resmgr_attach` | `<sys/iofunc.h>` + `<sys/resmgr.h>` + `<sys/dispatch.h>` (iofunc **before** resmgr) | libc |
| `resmgr_msgget` | `<sys/resmgr.h>` | libc |
| `resmgr_msgread`, `resmgr_msgwrite`, `resmgr_context_t`, `resmgr_io_funcs_t`, `resmgr_connect_funcs_t` | `<sys/iofunc.h>` + `<sys/resmgr.h>` | libc |
| `_RESMGR_NPARTS` | `<sys/resmgr.h>` | (macro) |
| `iofunc_func_init`, `iofunc_attr_init(_sized)`, `iofunc_read_verify`, `iofunc_write_verify`, `iofunc_attr_t`, `iofunc_ocb_t` | `<sys/iofunc.h>` | libc |
| `struct sigevent`, `union sigval`, `SIGEV_PULSE_INIT` / `_INT_INIT` / `_PTR_INIT`, `SIGEV_PULSE_PRIO_INHERIT` | `<sys/siginfo.h>` | (types/macros) |
| `timer_create` | `<signal.h>` + `<time.h>` | libc |
| `timer_settime`, `timer_delete`, `clock_nanosleep` | `<time.h>` | libc |
| `SETIOV`, `SETIOV_CONST` | `<sys/types.h>` + `<unistd.h>` | (macros) |
| `EOK` | `<errno.h>` | |
| `pthread_setschedparam`, `pthread_mutexattr_setprotocol` | `<pthread.h>` | libc (so no `-pthread` needed: qcc "Ignoring '-pthread' as it is unnecessary for QNX") |
| `mlockall` | `<sys/mman.h>` | libc |
| `kill` | `<sys/types.h>` + `<signal.h>` | libc |
| `usleep` | `<unistd.h>` | libc |
| `uname` | `<sys/utsname.h>` | libc |
| `sin`, `atan2` (all of `<math.h>`) | `<math.h>` | **libm** → `-lm` |
| `socket`, `sendto`, `setsockopt`, `getaddrinfo` | (no 8.0 lib_ref page; io-sock guide `com.qnx.doc.neutrino.io_sock/topic/socket_api.html` points to FreeBSD man pages) | **libsocket.so**: "There is no io-sock version of the libsocket.a static library … link against the libsocket.so shared library" (`com.qnx.doc.qnxsdp.migration/topic/migrate_app.html`) → `-lsocket` |

Notes on items the Dec 3 review left open:

- **`union sigval`.** It has `sival_long` on both `s/sigevent.html` and `p/_pulse.html`. Only
  `p/_pulse.html` also lists `sival_ulong`. One section of `s/sigevent.html` (SIGEV_THREAD) shows
  the union with only `sival_int` and `sival_ptr`. `sipc_qnx.c` reads the unblock pulse's rcvid
  through `sival_ptr` → `intptr_t`, which works for any rcvid that fits in a pointer.
  `sival_long` would also work. We made no change.
- **`_msg_info64` member order.** `priority` and `flags` come *before* `msglen`, unlike in
  `_msg_info32`. The page names a second, trailing member `reserved` as well, which looks like a
  typo in the doc.
- **`resmgr_context_t.status` is a `long`.** `iov` is `iov_t iov[1]`. `info` (a
  `struct _msg_info`) and `offset` are members, and the write sample uses both.
- **qcc `-std`.** The default is `gnu17`. A `gnu*` standard defines `_QNX_SOURCE` automatically.
  With `-std=c11` (ours), `-D_QNX_SOURCE` is required to see POSIX functions, and `TARGET=qnx`
  passes it. `-Vgcc_ntox86_64` is the documented x86_64 target, marked "(default)".
- **Symbols that only reach code through transitive includes.** The guide's own samples use
  `SETIOV`, `_IO_XTYPE_*` and `_RESMGR_NPARTS` with only `<sys/iofunc.h>` and `<sys/dispatch.h>`,
  so those two headers bring them in. Our `resmgr_qnx.c` includes `<sys/resmgr.h>` explicitly
  anyway.

### Still unverified after this pass

- **A `qcc` build against the real headers.** This covers the real `rcvid_t` width, all constant values, and the layouts of
  `io_read_t`, `io_write_t` and `dispatch_context_t`. It also covers the real definitions and
  headers of `_IO_SET_*_NBYTES` and `_IO_*_GET_NBYTES`, and whether the real headers have
  convenience includes the stubs don't model. That last one can only make the real build *more*
  permissive than `qnx-check`.
- **Whether `read()` on 8.0 sends `_IO_READ` or `_IO_READ64`.** Both now go to `io_read`. On the
  write side, whether `echo` ever sends `_IO_WRITE64`: `write64` is unset, as in the guide.
- **Target behaviour:**
  - whether the mkqnximage image ships toybox `sleep` with fractional seconds (`scenarios/run.sh`
    uses `sleep 0.1`);
  - whether `/tmp` is writable;
  - the runtime items listed in the Dec 3 section above.
