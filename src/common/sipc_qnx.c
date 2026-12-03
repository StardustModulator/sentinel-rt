/*
 * QNX 8.0 native implementation of sentinel_ipc.h.
 *
 * Checked call by call against the QNX SDP 8.0 C library reference (see
 * docs/qnx-api-review.md for every signature, URL and decision). Not yet
 * compiled with qcc or run on a target: see qnx/README.md.
 *
 * Channels come from name_attach(NULL, ...), which (per its docs) creates
 * them with _NTO_CHF_COID_DISCONNECT | _NTO_CHF_UNBLOCK | _NTO_CHF_DISCONNECT,
 * so sipc_receive() must service the kernel pulses those flags produce:
 *   _PULSE_CODE_DISCONNECT  a client detached all its connections:
 *                           ConnectDetach(scoid) or the scoid is never reused
 *   _PULSE_CODE_UNBLOCK     a REPLY-blocked client's timeout/signal fired; it
 *                           stays blocked until we MsgReply/MsgError it
 *   _PULSE_CODE_COIDDEATH   a channel one of *our* connections points to was
 *                           destroyed (value = that coid); the owner of the
 *                           sipc_conn_t sees ESRCH/EBADF on its next use
 * The channel is public, which needs PROCMGR_AID_PUBLIC_CHANNEL (root has it).
 */
#ifdef __QNXNTO__

#include "sentinel_ipc.h"
#include "srt_util.h"

#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>
#include <time.h>
#include <unistd.h>

#define SIPC_RXBUF 4096

struct sipc_chan {
    name_attach_t *att;
    int self_coid; /* side-channel connection used as the timer pulse target */
    union {
        struct _pulse pulse;
        uint16_t type;
        unsigned char raw[SIPC_RXBUF];
    } rx;
};

struct sipc_conn {
    int coid;
    int by_addr; /* 1: ConnectAttach (ConnectDetach), 0: name_open (name_close) */
};

struct sipc_timer {
    timer_t id;
};

void sipc_scoped_name(const char *name, char *buf, size_t len)
{
    snprintf(buf, len, "srt.%s.%s", srt_ns(), name);
}

const char *sipc_impl(void)
{
    return "qnx-native";
}

int sipc_chan_create(const char *name, sipc_chan_t **out)
{
    char scoped[100];
    sipc_scoped_name(name, scoped, sizeof scoped);
    sipc_chan_t *ch = calloc(1, sizeof *ch);
    if (!ch)
        return -ENOMEM;
    /* name_attach() does ChannelCreate() and registers /dev/name/local/<name> */
    ch->att = name_attach(NULL, scoped, 0);
    if (!ch->att) {
        int e = errno;
        free(ch);
        return -e;
    }
    ch->self_coid = -1;
    *out = ch;
    return 0;
}

void sipc_chan_addr(sipc_chan_t *ch, sipc_addr_t *out)
{
    out->pid = (int32_t)getpid();
    out->chid = ch->att->chid;
}

void sipc_chan_destroy(sipc_chan_t *ch)
{
    if (!ch)
        return;
    if (ch->self_coid >= 0)
        ConnectDetach(ch->self_coid);
    name_detach(ch->att, 0);
    free(ch);
}

int sipc_receive(sipc_chan_t *ch, void *buf, size_t len, sipc_msginfo_t *info, int64_t timeout_ns)
{
    int64_t deadline = timeout_ns < 0 ? -1 : srt_now_ns() + timeout_ns;
    for (;;) {
        if (deadline >= 0) {
            int64_t rem = deadline - srt_now_ns();
            uint64_t ns = rem > 0 ? (uint64_t)rem : 0;
            /* one-shot: applies to the very next kernel call, MsgReceive */
            TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &ns, NULL);
        }
        struct _msg_info mi;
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
                    /* A client's TimerTimeout (or a signal) fired while it was
                     * REPLY-blocked on us; value = its rcvid. MsgError(-1) is
                     * documented for exactly this case: the client gets the
                     * error the kernel stored (ETIMEDOUT or EINTR). Our servers
                     * reply before receiving again, so this only finds a
                     * message still unreplied if a handler deferred it; a
                     * stale rcvid fails harmlessly with ESRCH. */
                    MsgError((rcvid_t)(intptr_t)p->value.sival_ptr, -1);
                    break;
                case _PULSE_CODE_COIDDEATH:
                    /* value = our coid whose server channel went away; the
                     * sipc_conn_t owner notices on its next send/pulse */
                    break;
                default:
                    break;
                }
                continue;
            }
            memset(info, 0, sizeof *info);
            info->is_pulse = 1;
            info->code = p->code;
            info->value = p->value.sival_int;
            return 0;
        }

        /* System messages (types 0.._IO_MAX) are not ours: the QNX 8.0
         * name_attach() example rejects them with ENOSYS. Older releases'
         * name_open() sent an _IO_CONNECT that had to be answered EOK; the
         * 8.0 docs no longer mention it, but answering it is harmless. */
        if (ch->rx.type == _IO_CONNECT) {
            MsgReply(rcvid, EOK, NULL, 0);
            continue;
        }
        if (ch->rx.type <= _IO_MAX) {
            MsgError(rcvid, ENOSYS);
            continue;
        }
        /* msglen/srcmsglen are signed (ssize64_t in _msg_info64) */
        int64_t ml = (int64_t)mi.msglen;
        size_t got = ml <= 0 ? 0 : (size_t)ml < sizeof ch->rx ? (size_t)ml : sizeof ch->rx;
        memcpy(buf, ch->rx.raw, got < len ? got : len);
        memset(info, 0, sizeof *info);
        info->rcvid = (sipc_rcvid_t)rcvid;
        info->len = mi.srcmsglen > 0 ? (size_t)mi.srcmsglen : 0;
        info->pid = (int)mi.pid;
        return 0;
    }
}

int sipc_reply(sipc_chan_t *ch, sipc_rcvid_t rcvid, int status, const void *msg, size_t len)
{
    (void)ch;
    /* MsgReply's status must not be negative (MsgSend_r would read it as an
     * error): errors go through MsgError. */
    int rc = status < 0 ? MsgError((rcvid_t)rcvid, -status)
                        : MsgReply((rcvid_t)rcvid, (long)status, msg, len);
    return rc == -1 ? -errno : 0;
}

int sipc_connect(const char *name, sipc_conn_t **out)
{
    char scoped[100];
    sipc_scoped_name(name, scoped, sizeof scoped);
    int coid = name_open(scoped, 0);
    if (coid == -1)
        return -errno;
    sipc_conn_t *c = calloc(1, sizeof *c);
    if (!c) {
        name_close(coid);
        return -ENOMEM;
    }
    c->coid = coid;
    c->by_addr = 0;
    *out = c;
    return 0;
}

int sipc_connect_addr(const char *name, const sipc_addr_t *addr, sipc_conn_t **out)
{
    (void)name;
    if (!addr || addr->pid <= 0 || addr->chid < 0)
        return -EINVAL;
    /* A pure kernel call: no message reaches the server, so this cannot
     * block on it (name_open() could, through its connect exchange).
     * QNX 8.0: the first argument is reserved and must be 0 (no node). */
    int coid = ConnectAttach(0, (pid_t)addr->pid, addr->chid, _NTO_SIDE_CHANNEL, _NTO_COF_CLOEXEC);
    if (coid == -1)
        return -errno;
    sipc_conn_t *c = calloc(1, sizeof *c);
    if (!c) {
        ConnectDetach(coid);
        return -ENOMEM;
    }
    c->coid = coid;
    c->by_addr = 1;
    *out = c;
    return 0;
}

int sipc_chan_create_wait(const char *name, int timeout_ms, sipc_chan_t **out)
{
    int64_t deadline = srt_now_ns() + (int64_t)timeout_ms * SRT_NS_PER_MS;
    for (;;) {
        int rc = sipc_chan_create(name, out);
        if (rc == 0 || (rc != -EADDRINUSE && rc != -EEXIST && rc != -EBUSY) ||
            srt_now_ns() >= deadline)
            return rc;
        srt_sleep_ms(10);
    }
}

int sipc_connect_wait(const char *name, int timeout_ms, sipc_conn_t **out)
{
    int64_t deadline = srt_now_ns() + (int64_t)timeout_ms * SRT_NS_PER_MS;
    for (;;) {
        int rc = sipc_connect(name, out);
        if (rc == 0 || srt_now_ns() >= deadline)
            return rc;
        srt_sleep_ms(10);
    }
}

void sipc_disconnect(sipc_conn_t *c)
{
    if (!c)
        return;
    if (c->by_addr)
        ConnectDetach(c->coid);
    else
        name_close(c->coid);
    free(c);
}

int sipc_send(sipc_conn_t *c, const void *smsg, size_t slen, void *rmsg, size_t rlen,
              int64_t timeout_ns)
{
    if (timeout_ns >= 0) {
        uint64_t ns = (uint64_t)timeout_ns;
        /* applies to the very next blocking kernel call of this thread */
        TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_SEND | _NTO_TIMEOUT_REPLY, NULL, &ns, NULL);
    }
    /* Note: on a name_attach() channel (_NTO_CHF_UNBLOCK) the REPLY part of
     * this timeout only works if the server is alive to answer the unblock
     * pulse. Never use sipc_send() towards a process that may hang. */
    long r = MsgSend(c->coid, smsg, slen, rmsg, rlen);
    if (r == -1)
        return -errno;
    return (int)r;
}

int sipc_send_pulse(sipc_conn_t *c, int code, int value)
{
    /* priority -1: deliver at the sending thread's priority. Never blocks;
     * EAGAIN if the kernel cannot queue it. value is a long in QNX 8.0. */
    return MsgSendPulse(c->coid, -1, code, (long)value) == -1 ? -errno : 0;
}

int sipc_timer_create(sipc_chan_t *ch, int code, int value, sipc_timer_t **out)
{
    if (ch->self_coid < 0) {
        /* reserved = 0 (QNX 8.0 has no node argument), pid 0 = this process */
        ch->self_coid = ConnectAttach(0, 0, ch->att->chid, _NTO_SIDE_CHANNEL, _NTO_COF_CLOEXEC);
        if (ch->self_coid == -1) {
            ch->self_coid = -1;
            return -errno;
        }
    }
    /* deliver timer pulses at the creating (receiving) thread's priority */
    int policy;
    struct sched_param sp;
    int prio = 10;
    if (pthread_getschedparam(pthread_self(), &policy, &sp) == 0)
        prio = sp.sched_priority;

    sipc_timer_t *t = calloc(1, sizeof *t);
    if (!t)
        return -ENOMEM;
    /* SIGEV_PULSE_INT_INIT stores the value in sival_int (and sets
     * SIGEV_FLAG_SIVAL_INT); plain SIGEV_PULSE_INIT would store a pointer.
     * timer_create() events need no MsgRegisterEvent() (timer_create docs). */
    struct sigevent ev;
    SIGEV_PULSE_INT_INIT(&ev, ch->self_coid, prio, code, value);
    if (timer_create(CLOCK_MONOTONIC, &ev, &t->id) == -1) {
        int e = errno;
        free(t);
        return -e;
    }
    *out = t;
    return 0;
}

int sipc_timer_arm_abs(sipc_timer_t *t, int64_t abs_ns, int64_t interval_ns)
{
    struct itimerspec its;
    memset(&its, 0, sizeof its);
    if (abs_ns > 0) {
        its.it_value = srt_ns_to_ts(abs_ns);
        its.it_interval = srt_ns_to_ts(interval_ns > 0 ? interval_ns : 0);
    }
    return timer_settime(t->id, TIMER_ABSTIME, &its, NULL) == -1 ? -errno : 0;
}

void sipc_timer_destroy(sipc_timer_t *t)
{
    if (!t)
        return;
    timer_delete(t->id);
    free(t);
}

#else
typedef int sipc_qnx_unused_t;
#endif /* __QNXNTO__ */
