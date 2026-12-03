/*
 * QNX 8.0 native implementation of sentinel_ipc.h.
 *
 * Written against the QNX OS 8.0 C library reference (name_attach, name_open,
 * MsgReceive, MsgReply, MsgError, MsgSend, MsgSendPulse, TimerTimeout,
 * ConnectAttach, timer_create with SIGEV_PULSE_INIT). Not yet compiled with
 * qcc on this branch: see qnx/README.md.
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
};

struct sipc_timer {
    timer_t id;
};

void sipc_scoped_name(const char *name, char *buf, size_t len)
{
    snprintf(buf, len, "srt.%s.%s", srt_ns(), name);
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
            TimerTimeout(CLOCK_MONOTONIC, _NTO_TIMEOUT_RECEIVE, NULL, &ns, NULL);
        }
        struct _msg_info mi;
        int64_t rcvid = MsgReceive(ch->att->chid, &ch->rx, sizeof ch->rx, &mi);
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
                    /* a client's TimerTimeout expired while reply-blocked on
                     * us: release it with ETIMEDOUT (rcvid in the value) */
                    MsgError((intptr_t)p->value.sival_ptr, ETIMEDOUT);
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

        /* name_open() sends _IO_CONNECT; other io messages are not ours */
        if (ch->rx.type == _IO_CONNECT) {
            MsgReply(rcvid, EOK, NULL, 0);
            continue;
        }
        if (ch->rx.type > _IO_BASE && ch->rx.type <= _IO_MAX) {
            MsgError(rcvid, ENOSYS);
            continue;
        }
        size_t got = mi.msglen < sizeof ch->rx ? (size_t)mi.msglen : sizeof ch->rx;
        memcpy(buf, ch->rx.raw, got < len ? got : len);
        memset(info, 0, sizeof *info);
        info->rcvid = rcvid;
        info->len = (size_t)mi.srcmsglen;
        return 0;
    }
}

int sipc_reply(sipc_chan_t *ch, sipc_rcvid_t rcvid, int status, const void *msg, size_t len)
{
    (void)ch;
    int rc = status < 0 ? MsgError(rcvid, -status) : MsgReply(rcvid, status, msg, len);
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
    long r = MsgSend(c->coid, smsg, slen, rmsg, rlen);
    if (r == -1)
        return -errno;
    return (int)r;
}

int sipc_send_pulse(sipc_conn_t *c, int code, int value)
{
    /* priority -1: deliver at the sending thread's priority */
    return MsgSendPulse(c->coid, -1, code, value) == -1 ? -errno : 0;
}

int sipc_timer_create(sipc_chan_t *ch, int code, int value, sipc_timer_t **out)
{
    if (ch->self_coid < 0) {
        ch->self_coid = ConnectAttach(0 /* ND_LOCAL_NODE */, 0 /* this process */, ch->att->chid,
                                      _NTO_SIDE_CHANNEL, 0);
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
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, ch->self_coid, prio, code, value);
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
