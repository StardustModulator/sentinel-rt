/*
 * sentinel_ipc: one message-passing API, two implementations.
 *
 *   QNX 8.0 (sipc_qnx.c, __QNXNTO__):
 *     sipc_chan_create  -> name_attach() (creates the channel, ChannelCreate)
 *     sipc_connect      -> name_open()   (ConnectAttach under the hood)
 *     sipc_send         -> MsgSend()     (+ TimerTimeout() for SEND|REPLY)
 *     sipc_receive      -> MsgReceive()  (+ TimerTimeout() for RECEIVE)
 *     sipc_reply        -> MsgReply() / MsgError()
 *     sipc_send_pulse   -> MsgSendPulse()
 *     sipc_timer_*      -> timer_create(CLOCK_MONOTONIC, SIGEV_PULSE_INIT) /
 *                          timer_settime()
 *
 *     sipc_connect_addr -> ConnectAttach() (no message to the server: never
 *                          blocks, even when the server is hung)
 *
 *   Linux host shim (sipc_linux.c): AF_UNIX SOCK_SEQPACKET (abstract
 *   namespace) per connection, timerfd per timer, ppoll() for receive. It keeps
 *   the QNX semantics that matter to the logic: synchronous send/receive/reply
 *   with the client blocked until the reply, non-blocking pulses with a code
 *   and a value, timers that arrive as pulses on the channel, receive and send
 *   timeouts. Send timeouts follow QNX name_attach() channels, which carry
 *   _NTO_CHF_UNBLOCK: a SEND-blocked client (server has not received the
 *   message yet) times out normally, but a REPLY-blocked client only gets
 *   ETIMEDOUT when the server's receive loop handles the unblock request; a
 *   server that received the message and then hangs keeps the client blocked.
 *   That is why the sentinel never MsgSends to armsim (see sentinel_main.c).
 *   Not emulated: priority inheritance, priority-ordered queues, and a timed-
 *   out SEND-blocked message cannot be withdrawn (it is delivered late and its
 *   reply discarded).
 *
 * Threading: one receiving thread per channel. A connection may be shared by
 * several threads (send is serialised per connection; pulses are atomic).
 * Names are scoped by $SENTINEL_NS so concurrent instances (tests) don't clash.
 */
#ifndef SENTINEL_IPC_H
#define SENTINEL_IPC_H

#include <stddef.h>
#include <stdint.h>

typedef struct sipc_chan sipc_chan_t;
typedef struct sipc_conn sipc_conn_t;
typedef struct sipc_timer sipc_timer_t;
typedef int64_t sipc_rcvid_t;

#define SIPC_FOREVER (-1LL)

typedef struct {
    int is_pulse;       /* 1: pulse (code/value valid), 0: message */
    int code;           /* pulse code */
    int value;          /* pulse value */
    sipc_rcvid_t rcvid; /* message: pass to sipc_reply() */
    size_t len;         /* message: bytes received (may exceed buffer) */
    int pid;            /* message: sending process (QNX _msg_info.pid, Linux SO_PEERCRED) */
} sipc_msginfo_t;

/* Where a channel lives, so a client can connect without the server's help. */
typedef struct {
    int32_t pid;  /* owning process */
    int32_t chid; /* QNX channel id (unused on Linux: the name is the address) */
} sipc_addr_t;

/* Server side --------------------------------------------------------- */
int sipc_chan_create(const char *name, sipc_chan_t **out);
/* Like sipc_chan_create(), but while the name is still owned by an exiting
 * predecessor (a restart right after SIGTERM/SIGKILL) keep retrying for up to
 * timeout_ms. A live owner still makes it fail (-EADDRINUSE / -EEXIST). */
int sipc_chan_create_wait(const char *name, int timeout_ms, sipc_chan_t **out);
void sipc_chan_destroy(sipc_chan_t *ch);
/* This channel's address (publish it to clients that must not block on us). */
void sipc_chan_addr(sipc_chan_t *ch, sipc_addr_t *out);
/* Blocks until a message or pulse arrives, or timeout_ns elapses
 * (SIPC_FOREVER = no timeout, 0 = poll). Returns 0 on success, -ETIMEDOUT,
 * -EINTR (signal), or another -errno. */
int sipc_receive(sipc_chan_t *ch, void *buf, size_t len, sipc_msginfo_t *info, int64_t timeout_ns);
/* status >= 0: MsgReply(status, msg, len); status < 0: MsgError(-status). */
int sipc_reply(sipc_chan_t *ch, sipc_rcvid_t rcvid, int status, const void *msg, size_t len);

/* Client side --------------------------------------------------------- */
int sipc_connect(const char *name, sipc_conn_t **out);
/* Retry sipc_connect() until it succeeds or timeout_ms elapses. */
int sipc_connect_wait(const char *name, int timeout_ms, sipc_conn_t **out);
/* Connect to the channel at addr without exchanging any message with its
 * server, so it never blocks however hung the server is (QNX: ConnectAttach;
 * Linux: non-blocking connect to the name, then the peer's pid must equal
 * addr->pid). For pulses to a server that must never be able to stall us. */
int sipc_connect_addr(const char *name, const sipc_addr_t *addr, sipc_conn_t **out);
void sipc_disconnect(sipc_conn_t *c);
/* Send/receive/reply. Returns the server's reply status (>= 0) or -errno
 * (-ETIMEDOUT on timeout, -EPIPE/-ESRCH if the server went away). */
int sipc_send(sipc_conn_t *c, const void *smsg, size_t slen, void *rmsg, size_t rlen,
              int64_t timeout_ns);
/* Non-blocking pulse, code 0..127. Never blocks: returns 0, -EAGAIN when the
 * receiver's queue is full, or another -errno (-EPIPE/-ESRCH: server gone). */
int sipc_send_pulse(sipc_conn_t *c, int code, int value);

/* Timers delivering pulses to a channel -------------------------------- */
int sipc_timer_create(sipc_chan_t *ch, int code, int value, sipc_timer_t **out);
/* Arm: first expiry at absolute CLOCK_MONOTONIC time abs_ns (0 = disarm),
 * then every interval_ns (0 = one-shot). */
int sipc_timer_arm_abs(sipc_timer_t *t, int64_t abs_ns, int64_t interval_ns);
void sipc_timer_destroy(sipc_timer_t *t);

/* Which implementation this binary was built with: "qnx-native" (MsgSend /
 * MsgReceive / MsgSendPulse, SIGEV_PULSE timers) or "linux-shim" (the same
 * semantics emulated over AF_UNIX sockets and timerfds). Reported in the
 * telemetry so the dashboard never has to guess the platform. */
const char *sipc_impl(void);

/* Full scoped name for diagnostics. */
void sipc_scoped_name(const char *name, char *buf, size_t len);

#endif
