# QNX 8.0 stub headers (syntax check only)

**These are not the QNX headers, and `make qnx-check` is not a QNX build.** The stubs let
`make qnx-check` run `gcc -fsyntax-only -std=c11 -Wall -Wextra -Werror -D__QNXNTO__ -D_QNX_SOURCE`
over every source file that `make TARGET=qnx` compiles, on a machine without the QNX SDP.
The check catches:

- typos;
- calls that don't match the documented signature (argument count and types, and return types
  such as `rcvid_t` or `long`);
- uses of struct members the docs don't list;
- a missing `#include`, because each symbol lives in the header its QNX 8.0 page names;
- `<sys/resmgr.h>` included before `<sys/iofunc.h>`.

Every declaration cites its page under
`https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/`. The full
review is in `docs/qnx-api-review.md` (re-check 2026-12-11).

## What the stubs reproduce from the docs

- **Function prototypes** are transcribed. All the pages say "Library: libc", except the math
  functions (libm) and sockets (libsocket).
- **Header placement** follows each page's synopsis:
  - `<sys/neutrino.h>`: `Msg*`, `Connect*`, `ChannelCreate`, `TimerTimeout`, `struct _pulse`,
    `struct _msg_info`, `_NTO_*`, `_PULSE_CODE_*`.
  - `<sys/dispatch.h>`: `name_*`, `dispatch_*`, `resmgr_attr_t`, `resmgr_context_alloc`.
  - `<sys/resmgr.h>`: `resmgr_attach`, `resmgr_msg*`, `_RESMGR_NPARTS`, `resmgr_context_t`,
    the `resmgr_*_funcs_t` tables.
  - `<sys/iofunc.h>`: `iofunc_*`, `iofunc_attr_t`, `iofunc_ocb_t`.
  - `<sys/siginfo.h>`: `SIGEV_PULSE_*INIT`, `SIGEV_PULSE_PRIO_INHERIT`.
  - `<errno.h>`: `EOK`.
  - `<sys/types.h>` and `<unistd.h>`: `iov_t`, `SETIOV`.
- **Cross-includes the docs imply.** The `name_attach()` example uses `MsgReceive` and `_IO_MAX`
  with only `<sys/dispatch.h>`, so `<sys/dispatch.h>` includes `<sys/neutrino.h>` and
  `<sys/iomsg.h>`. `timer_create()` takes a `struct sigevent *` with only `<signal.h>`, so
  `<signal.h>` includes `<sys/siginfo.h>`. Nothing else is cross-included: for example,
  `<sys/neutrino.h>` does not give you `EOK`, `SIGEV_*` or `name_attach()`.
- **Struct members, types and order** come from the pages for these types:
  - `_pulse`: `p/_pulse.html`. Its `value` has `sival_int`, `sival_ptr`, `sival_long` and
    `sival_ulong`.
  - `_msg_info64`: `msglen`, `srcmsglen` and `dstmsglen` are `ssize64_t`.
  - `name_attach_t`.
  - `resmgr_attr_t`.
  - `resmgr_context_t`: `status` is `long`, and it has `info`, `offset` and `iov[1]`.
  - `resmgr_connect_funcs_t`.
  - `resmgr_io_funcs_t`: includes `read64`, `write64`, `notify64` and `utime64`.
  - `iofunc_attr_t` and `iofunc_ocb_t`: the 64-bit offset variant.
- **Macro arguments are type-checked** against the documented member types:
  - `SIGEV_PULSE_INT_INIT(&ev, int coid, short prio, short code, int value)`.
  - `SIGEV_PULSE_INIT`: the value must be a pointer, because it is stored in `sival_ptr`. This
    is stricter than the real macro, on purpose.
  - `SETIOV(iov_t *, void *, size_t)`.
  - `_IO_SET_*_NBYTES(resmgr_context_t *, n)`.
  - `_RESMGR_NPARTS(int)`.
- **Constant values the docs state:**

  | Constant | Value | Page |
  | --- | --- | --- |
  | `_IO_MAX` | 511 | `n/name_attach.html` |
  | `_IO_DUP` | 0x115 | `c/connectattach.html` |
  | `_PULSE_TYPE` | 0 | `p/_pulse.html` |
  | `_PULSE_SUBTYPE` | 0 | `p/_pulse.html` |
  | `EOK` | 0 | `e/errno.html` |

## What is still a placeholder

The following are labelled `PLACEHOLDER` in the headers:

- **All other constant values.** This covers `_NTO_*`, `_PULSE_CODE_*`, `_IO_CONNECT`,
  `_IO_XTYPE_*`, `IOFUNC_ATTR_*`, `SIGEV_*`, `_RESMGR_*_NFUNCS` and `_FTYPE_ANY`.
- **Types whose pages are 404s or that no page defines:**
  - `rcvid_t`: its width.
  - `io_read_t` and `io_write_t`: their layouts.
  - `dispatch_context_t`: opaque here.
  - `iov_t`: the host `struct iovec` stands in for it.
- **The real `struct sigevent` / `union sigval`.** The host glibc ones are used, so code that
  touches `sigev_*` members directly is not checked. Ours only uses the macros.
- **Headers of these symbols**, because their pages are 404s:
  - `_IO_SET_READ_NBYTES` and `_IO_SET_WRITE_NBYTES`, placed in `<sys/resmgr.h>`.
  - `_IO_READ_GET_NBYTES` and `_IO_WRITE_GET_NBYTES`, placed in `<sys/iomsg.h>`.

## How the stubs work

The wrappers `errno.h`, `signal.h`, `unistd.h` and `sys/types.h` use `#include_next` to pull in
the host header and then add the QNX symbols. The system headers underneath the stubs are glibc's,
and glibc ignores `_QNX_SOURCE`, so `qnx-check` also passes `-D_XOPEN_SOURCE=700 -D_DEFAULT_SOURCE`.
It does not pass `-D_GNU_SOURCE`, which would hide uses of GNU-only extensions.

A real `qcc -Vgcc_ntox86_64` build against the SDP's `$QNX_TARGET/usr/include` is still required,
and has not been done yet.
