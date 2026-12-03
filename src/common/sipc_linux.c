/*
 * Linux host shim for sentinel_ipc.h.
 *
 * Each connection is an AF_UNIX SOCK_SEQPACKET socket in the abstract
 * namespace ("\0srt.<ns>.<name>"), so message boundaries are preserved and
 * nothing needs cleaning up on disk. Every packet starts with a frame header:
 *
 *   MSG     client -> server, client then waits for a REPLY with the same seq
 *   PULSE   client -> server, fire-and-forget (MSG_DONTWAIT, like MsgSendPulse)
 *   REPLY   server -> client, carries the status (>= 0) or -errno (MsgError)
 *   RCVD    server -> client, "your MSG was received": the client moves from
 *           SEND-blocked to REPLY-blocked, as in the QNX kernel
 *   UNBLOCK client -> server, the client's timeout expired while REPLY-blocked
 *           (QNX: _PULSE_CODE_UNBLOCK on an _NTO_CHF_UNBLOCK channel). The
 *           server's next sipc_receive() answers it with ETIMEDOUT, exactly
 *           what sipc_qnx.c does; a server that never receives again (hung)
 *           leaves the client blocked, as QNX would.
 *
 * Timers are timerfds polled alongside the client sockets; an expiry is
 * delivered by sipc_receive() as a pulse with the code/value given at
 * creation, exactly like a SIGEV_PULSE timer on QNX.
 */
#ifndef __QNXNTO__

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "sentinel_ipc.h"
#include "srt_util.h"

#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/timerfd.h>
#include <sys/un.h>
#include <unistd.h>

#define SIPC_MAX_CLIENTS 64
#define SIPC_MAX_TIMERS 16
#define SIPC_MAX_PAYLOAD 4096

enum { K_MSG = 1, K_PULSE = 2, K_REPLY = 3, K_RCVD = 4, K_UNBLOCK = 5 };

typedef struct {
    uint32_t kind;
    uint32_t seq;
    int32_t code;
    int32_t value;
    int32_t status;
    uint32_t len;
} frame_hdr_t;

struct client {
    int fd;
    int pid; /* peer process (SO_PEERCRED) */
    uint32_t gen;
    int pending;
    uint32_t pending_seq;
};

struct sipc_timer {
    sipc_chan_t *ch;
    int fd;
    int code;
    int value;
};

struct sipc_chan {
    int lfd;
    uint32_t gen;
    int rr;
    struct client cl[SIPC_MAX_CLIENTS];
    sipc_timer_t *timers[SIPC_MAX_TIMERS];
    int ntimers;
    unsigned char rx[sizeof(frame_hdr_t) + SIPC_MAX_PAYLOAD];
};

struct sipc_conn {
    int fd;
    uint32_t seq;
    pthread_mutex_t mu;
    unsigned char rx[sizeof(frame_hdr_t) + SIPC_MAX_PAYLOAD];
};

void sipc_scoped_name(const char *name, char *buf, size_t len)
{
    snprintf(buf, len, "srt.%s.%s", srt_ns(), name);
}

static socklen_t make_addr(const char *name, struct sockaddr_un *sa)
{
    char scoped[100];
    sipc_scoped_name(name, scoped, sizeof scoped);
    memset(sa, 0, sizeof *sa);
    sa->sun_family = AF_UNIX;
    size_t n = strlen(scoped);
    if (n > sizeof(sa->sun_path) - 2)
        n = sizeof(sa->sun_path) - 2;
    memcpy(sa->sun_path + 1, scoped, n); /* sun_path[0] = 0: abstract */
    return (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + n);
}

static int send_frame(int fd, const frame_hdr_t *h, const void *payload, size_t len, int flags)
{
    struct iovec iov[2];
    iov[0].iov_base = (void *)h;
    iov[0].iov_len = sizeof *h;
    iov[1].iov_base = (void *)payload;
    iov[1].iov_len = payload ? len : 0;
    struct msghdr mh;
    memset(&mh, 0, sizeof mh);
    mh.msg_iov = iov;
    mh.msg_iovlen = 2;
    ssize_t r = sendmsg(fd, &mh, flags | MSG_NOSIGNAL);
    return r < 0 ? -errno : 0;
}

static struct timespec *remaining(int64_t deadline, struct timespec *ts)
{
    if (deadline < 0)
        return NULL;
    int64_t rem = deadline - srt_now_ns();
    *ts = srt_ns_to_ts(rem < 0 ? 0 : rem);
    return ts;
}

/* ------------------------------------------------------------------ */
/* server                                                              */

const char *sipc_impl(void)
{
    return "linux-shim";
}

int sipc_chan_create(const char *name, sipc_chan_t **out)
{
    sipc_chan_t *ch = calloc(1, sizeof *ch);
    if (!ch)
        return -ENOMEM;
    for (int i = 0; i < SIPC_MAX_CLIENTS; i++)
        ch->cl[i].fd = -1;
    ch->lfd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (ch->lfd < 0) {
        int e = errno;
        free(ch);
        return -e;
    }
    struct sockaddr_un sa;
    socklen_t sl = make_addr(name, &sa);
    if (bind(ch->lfd, (struct sockaddr *)&sa, sl) != 0 || listen(ch->lfd, 32) != 0) {
        int e = errno;
        close(ch->lfd);
        free(ch);
        return -e; /* EADDRINUSE: another instance owns the name */
    }
    *out = ch;
    return 0;
}

static void drop_client(sipc_chan_t *ch, int i)
{
    if (ch->cl[i].fd >= 0)
        close(ch->cl[i].fd);
    ch->cl[i].fd = -1;
    ch->cl[i].pending = 0;
}

void sipc_chan_destroy(sipc_chan_t *ch)
{
    if (!ch)
        return;
    for (int i = 0; i < SIPC_MAX_CLIENTS; i++)
        drop_client(ch, i);
    for (int i = 0; i < ch->ntimers; i++)
        if (ch->timers[i])
            ch->timers[i]->ch = NULL;
    close(ch->lfd);
    free(ch);
}

static int peer_pid(int fd)
{
    struct ucred cr;
    socklen_t l = sizeof cr;
    return getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cr, &l) == 0 ? (int)cr.pid : -1;
}

void sipc_chan_addr(sipc_chan_t *ch, sipc_addr_t *out)
{
    (void)ch;
    out->pid = (int32_t)getpid();
    out->chid = 0; /* the scoped name is the address */
}

static void accept_clients(sipc_chan_t *ch)
{
    for (;;) {
        int fd = accept4(ch->lfd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
        if (fd < 0)
            return;
        int slot = -1;
        for (int i = 0; i < SIPC_MAX_CLIENTS; i++)
            if (ch->cl[i].fd < 0) {
                slot = i;
                break;
            }
        if (slot < 0) {
            close(fd);
            continue;
        }
        ch->cl[slot].fd = fd;
        ch->cl[slot].pid = peer_pid(fd);
        ch->cl[slot].gen = ++ch->gen & 0x7fffffff;
        ch->cl[slot].pending = 0;
    }
}

int sipc_receive(sipc_chan_t *ch, void *buf, size_t len, sipc_msginfo_t *info, int64_t timeout_ns)
{
    int64_t deadline = timeout_ns < 0 ? -1 : srt_now_ns() + timeout_ns;
    struct pollfd pfd[1 + SIPC_MAX_TIMERS + SIPC_MAX_CLIENTS];
    int who[1 + SIPC_MAX_TIMERS + SIPC_MAX_CLIENTS]; /* <0: timer -(i+1), >=0 client */

    for (;;) {
        int n = 0;
        pfd[n].fd = ch->lfd;
        pfd[n].events = POLLIN;
        who[n++] = 1 << 30;
        for (int i = 0; i < ch->ntimers; i++) {
            if (!ch->timers[i])
                continue;
            pfd[n].fd = ch->timers[i]->fd;
            pfd[n].events = POLLIN;
            who[n++] = -(i + 1);
        }
        for (int k = 0; k < SIPC_MAX_CLIENTS; k++) {
            int i = (ch->rr + k) % SIPC_MAX_CLIENTS;
            if (ch->cl[i].fd < 0)
                continue;
            pfd[n].fd = ch->cl[i].fd;
            pfd[n].events = POLLIN;
            who[n++] = i;
        }
        struct timespec ts;
        int rc = ppoll(pfd, (nfds_t)n, remaining(deadline, &ts), NULL);
        if (rc < 0)
            return -errno;
        if (rc == 0)
            return -ETIMEDOUT;

        /* timer expiries first: they are the deadline pulses */
        for (int j = 0; j < n; j++) {
            if (who[j] >= 0 || !(pfd[j].revents & POLLIN))
                continue;
            sipc_timer_t *t = ch->timers[-who[j] - 1];
            uint64_t cnt;
            if (read(t->fd, &cnt, sizeof cnt) == (ssize_t)sizeof cnt) {
                memset(info, 0, sizeof *info);
                info->is_pulse = 1;
                info->code = t->code;
                info->value = t->value;
                return 0;
            }
        }
        if (pfd[0].revents & POLLIN)
            accept_clients(ch);

        for (int j = 1; j < n; j++) {
            int i = who[j];
            if (i < 0 || i >= SIPC_MAX_CLIENTS || !pfd[j].revents)
                continue;
            ssize_t r = recv(ch->cl[i].fd, ch->rx, sizeof ch->rx, MSG_DONTWAIT);
            if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
                continue;
            if (r <= 0) {
                drop_client(ch, i); /* peer closed: like a disconnect pulse */
                continue;
            }
            if ((size_t)r < sizeof(frame_hdr_t))
                continue;
            frame_hdr_t h;
            memcpy(&h, ch->rx, sizeof h);
            ch->rr = (i + 1) % SIPC_MAX_CLIENTS;
            memset(info, 0, sizeof *info);
            if (h.kind == K_PULSE) {
                info->is_pulse = 1;
                info->code = h.code;
                info->value = h.value;
                return 0;
            }
            if (h.kind == K_UNBLOCK) {
                /* QNX: _PULSE_CODE_UNBLOCK -> MsgError(rcvid, ETIMEDOUT) */
                if (ch->cl[i].pending && ch->cl[i].pending_seq == h.seq)
                    sipc_reply(ch, ((sipc_rcvid_t)ch->cl[i].gen << 16) | (sipc_rcvid_t)i,
                               -ETIMEDOUT, NULL, 0);
                continue;
            }
            if (h.kind == K_MSG) {
                size_t plen = (size_t)r - sizeof h;
                if (plen > h.len)
                    plen = h.len;
                memcpy(buf, ch->rx + sizeof h, plen < len ? plen : len);
                ch->cl[i].pending = 1;
                ch->cl[i].pending_seq = h.seq;
                /* the client is REPLY-blocked from now on */
                frame_hdr_t rh = {K_RCVD, h.seq, 0, 0, 0, 0};
                send_frame(ch->cl[i].fd, &rh, NULL, 0, MSG_DONTWAIT);
                info->len = h.len;
                info->pid = ch->cl[i].pid;
                info->rcvid = ((sipc_rcvid_t)ch->cl[i].gen << 16) | (sipc_rcvid_t)i;
                return 0;
            }
        }
    }
}

int sipc_reply(sipc_chan_t *ch, sipc_rcvid_t rcvid, int status, const void *msg, size_t len)
{
    int i = (int)(rcvid & 0xffff);
    uint32_t gen = (uint32_t)(rcvid >> 16);
    if (i < 0 || i >= SIPC_MAX_CLIENTS || ch->cl[i].fd < 0 || ch->cl[i].gen != gen ||
        !ch->cl[i].pending)
        return -ESRCH;
    if (len > SIPC_MAX_PAYLOAD)
        len = SIPC_MAX_PAYLOAD;
    frame_hdr_t h = {K_REPLY, ch->cl[i].pending_seq, 0, 0, status, (uint32_t)(status < 0 ? 0 : len)};
    ch->cl[i].pending = 0;
    int rc = send_frame(ch->cl[i].fd, &h, status < 0 ? NULL : msg, status < 0 ? 0 : len,
                        MSG_DONTWAIT);
    if (rc != 0)
        drop_client(ch, i);
    return rc;
}

/* ------------------------------------------------------------------ */
/* client                                                              */

int sipc_connect(const char *name, sipc_conn_t **out)
{
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -errno;
    struct sockaddr_un sa;
    socklen_t sl = make_addr(name, &sa);
    if (connect(fd, (struct sockaddr *)&sa, sl) != 0) {
        int e = errno;
        close(fd);
        return e == ECONNREFUSED ? -ENOENT : -e;
    }
    sipc_conn_t *c = calloc(1, sizeof *c);
    if (!c) {
        close(fd);
        return -ENOMEM;
    }
    c->fd = fd;
    pthread_mutex_init(&c->mu, NULL);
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

int sipc_connect_addr(const char *name, const sipc_addr_t *addr, sipc_conn_t **out)
{
    /* Non-blocking connect: completes in the kernel without the server
     * running (AF_UNIX), or fails with EAGAIN when its backlog is full. */
    int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0)
        return -errno;
    struct sockaddr_un sa;
    socklen_t sl = make_addr(name, &sa);
    if (connect(fd, (struct sockaddr *)&sa, sl) != 0) {
        int e = errno;
        close(fd);
        if (e == EINPROGRESS || e == EWOULDBLOCK)
            return -EAGAIN;
        return e == ECONNREFUSED ? -ENOENT : -e;
    }
    if (addr && addr->pid > 0 && peer_pid(fd) != addr->pid) {
        close(fd); /* the name now belongs to another process: stale address */
        return -ESRCH;
    }
    sipc_conn_t *c = calloc(1, sizeof *c);
    if (!c) {
        close(fd);
        return -ENOMEM;
    }
    c->fd = fd;
    pthread_mutex_init(&c->mu, NULL);
    *out = c;
    return 0;
}

void sipc_disconnect(sipc_conn_t *c)
{
    if (!c)
        return;
    close(c->fd);
    pthread_mutex_destroy(&c->mu);
    free(c);
}

int sipc_send(sipc_conn_t *c, const void *smsg, size_t slen, void *rmsg, size_t rlen,
              int64_t timeout_ns)
{
    if (slen > SIPC_MAX_PAYLOAD)
        return -EMSGSIZE;
    int64_t deadline = timeout_ns < 0 ? -1 : srt_now_ns() + timeout_ns;
    pthread_mutex_lock(&c->mu);
    uint32_t seq = ++c->seq;
    frame_hdr_t h = {K_MSG, seq, 0, 0, 0, (uint32_t)slen};
    int rc;
    struct timespec ts;
    struct pollfd p = {c->fd, POLLOUT, 0};

    /* send-blocked phase */
    for (;;) {
        rc = send_frame(c->fd, &h, smsg, slen, MSG_DONTWAIT);
        if (rc != -EAGAIN && rc != -EWOULDBLOCK)
            break;
        p.events = POLLOUT;
        int pr = ppoll(&p, 1, remaining(deadline, &ts), NULL);
        if (pr == 0) {
            rc = -ETIMEDOUT;
            break;
        }
        if (pr < 0 && errno != EINTR) {
            rc = -errno;
            break;
        }
    }
    if (rc != 0)
        goto out;

    /* SEND-blocked until the server's RCVD, then REPLY-blocked */
    int received = 0, unblock_sent = 0;
    for (;;) {
        p.events = POLLIN;
        int pr = ppoll(&p, 1, remaining(deadline, &ts), NULL);
        if (pr == 0) {
            if (!received) {
                rc = -ETIMEDOUT; /* SEND-blocked: the timeout simply applies */
                break;
            }
            /* REPLY-blocked on an _NTO_CHF_UNBLOCK channel: ask the server to
             * unblock us and keep waiting for its answer (QNX semantics). */
            if (!unblock_sent) {
                frame_hdr_t uh = {K_UNBLOCK, seq, 0, 0, 0, 0};
                send_frame(c->fd, &uh, NULL, 0, MSG_DONTWAIT);
                unblock_sent = 1;
            }
            deadline = -1;
            continue;
        }
        if (pr < 0) {
            if (errno == EINTR)
                continue;
            rc = -errno;
            break;
        }
        ssize_t r = recv(c->fd, c->rx, sizeof c->rx, MSG_DONTWAIT);
        if (r < 0 && (errno == EAGAIN || errno == EINTR))
            continue;
        if (r <= 0) {
            rc = -EPIPE; /* server died while we were blocked on it */
            break;
        }
        frame_hdr_t rh;
        if ((size_t)r < sizeof rh)
            continue;
        memcpy(&rh, c->rx, sizeof rh);
        if (rh.seq != seq)
            continue; /* stale RCVD/REPLY of an earlier, timed-out send */
        if (rh.kind == K_RCVD) {
            received = 1;
            continue;
        }
        if (rh.kind != K_REPLY)
            continue;
        if (rh.status >= 0 && rmsg && rlen) {
            size_t plen = (size_t)r - sizeof rh;
            memcpy(rmsg, c->rx + sizeof rh, plen < rlen ? plen : rlen);
        }
        rc = rh.status;
        break;
    }
out:
    pthread_mutex_unlock(&c->mu);
    return rc;
}

int sipc_send_pulse(sipc_conn_t *c, int code, int value)
{
    frame_hdr_t h = {K_PULSE, 0, code, value, 0, 0};
    return send_frame(c->fd, &h, NULL, 0, MSG_DONTWAIT);
}

/* ------------------------------------------------------------------ */
/* timers                                                              */

int sipc_timer_create(sipc_chan_t *ch, int code, int value, sipc_timer_t **out)
{
    if (ch->ntimers >= SIPC_MAX_TIMERS)
        return -ENOSPC;
    sipc_timer_t *t = calloc(1, sizeof *t);
    if (!t)
        return -ENOMEM;
    t->fd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    if (t->fd < 0) {
        int e = errno;
        free(t);
        return -e;
    }
    t->ch = ch;
    t->code = code;
    t->value = value;
    ch->timers[ch->ntimers++] = t;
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
    return timerfd_settime(t->fd, TFD_TIMER_ABSTIME, &its, NULL) == 0 ? 0 : -errno;
}

void sipc_timer_destroy(sipc_timer_t *t)
{
    if (!t)
        return;
    if (t->ch) {
        sipc_chan_t *ch = t->ch;
        for (int i = 0; i < ch->ntimers; i++)
            if (ch->timers[i] == t) {
                ch->timers[i] = ch->timers[--ch->ntimers];
                ch->timers[ch->ntimers] = NULL;
                break;
            }
    }
    close(t->fd);
    free(t);
}

#else
typedef int sipc_linux_unused_t;
#endif /* !__QNXNTO__ */
