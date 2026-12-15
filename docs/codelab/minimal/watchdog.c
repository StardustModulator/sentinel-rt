/*
 * watchdog.c: the smallest useful deadline watchdog on QNX 8.0.
 *
 * Codelab "Build a deadline-guaranteed safety watchdog on QNX 8.0", part A.
 * Standalone: needs nothing from the Sentinel-RT repository.
 *
 *   qcc -Vgcc_ntox86_64 -Wall -o watchdog watchdog.c
 *   ./watchdog &            then run ./heartbeat (heartbeat.c)
 *
 * One channel, one receive loop. Heartbeats arrive as pulses from the client;
 * the deadline arrives as a pulse from a kernel timer (SIGEV_PULSE). Every
 * heartbeat re-arms the one-shot timer; if the timer ever fires, the
 * heartbeat is late and we react. No polling, no sleeping, no signals.
 *
 * Status: written against the QNX SDP 8.0 C library reference and
 * syntax-checked (make qnx-check, stub headers). Built with qcc (-Wall -Wextra,
 * docs/qnx-run/build-qnx.log) and run on QNX 8.0.0 x86pc in an emulated QEMU
 * VM, no KVM, on 2026-12-12 (docs/qnx-run/minimal.txt). Not run on hardware.
 */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>
#include <time.h>

#define WD_NAME "wd_demo"                          /* appears as /dev/name/local/wd_demo */
#define PULSE_HEARTBEAT (_PULSE_CODE_MINAVAIL + 1) /* sent by heartbeat.c */
#define PULSE_DEADLINE (_PULSE_CODE_MINAVAIL + 2)  /* sent by our own timer */
#define DEADLINE_MS 50

static int64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

/* one-shot, relative: "fire DEADLINE_MS from now unless re-armed first" */
static void arm(timer_t t)
{
    struct itimerspec its;
    memset(&its, 0, sizeof its);
    its.it_value.tv_nsec = (long)DEADLINE_MS * 1000000L;
    timer_settime(t, 0, &its, NULL);
}

int main(void)
{
    /* 1. A named channel: ChannelCreate() + a name clients can name_open() */
    name_attach_t *att = name_attach(NULL, WD_NAME, 0);
    if (!att) {
        perror("name_attach");
        return 1;
    }

    /* 2. A timer whose expiry is a pulse on that same channel. The pulse needs
     *    a connection to target: a side-channel connection to ourselves. */
    int self = ConnectAttach(0, 0, att->chid, _NTO_SIDE_CHANNEL, _NTO_COF_CLOEXEC);
    if (self == -1) {
        perror("ConnectAttach");
        return 1;
    }
    struct sched_param sp;
    int policy, prio = 10;
    if (pthread_getschedparam(pthread_self(), &policy, &sp) == 0)
        prio = sp.sched_priority; /* deliver the deadline at our own priority */
    struct sigevent ev;
    SIGEV_PULSE_INT_INIT(&ev, self, prio, PULSE_DEADLINE, 0);
    timer_t timer;
    if (timer_create(CLOCK_MONOTONIC, &ev, &timer) == -1) {
        perror("timer_create");
        return 1;
    }
    printf("watchdog: waiting on '%s', deadline %d ms\n", WD_NAME, DEADLINE_MS);
    fflush(stdout);

    /* 3. One receive loop for everything */
    union {
        struct _pulse pulse;
        uint16_t type;
        char raw[256];
    } msg;
    int64_t last = 0;
    long beats = 0;
    int tripped = 0;
    for (;;) {
        rcvid_t rcvid = MsgReceive(att->chid, &msg, sizeof msg, NULL);
        if (rcvid == -1) {
            perror("MsgReceive");
            break;
        }
        if (rcvid > 0) {
            /* a message, not a pulse: we take none. name_open() may send an
             * _IO_CONNECT (answer EOK); reject everything else. */
            if (msg.type == _IO_CONNECT)
                MsgReply(rcvid, EOK, NULL, 0);
            else
                MsgError(rcvid, ENOSYS);
            continue;
        }
        int64_t t = now_ns();
        switch (msg.pulse.code) {
        case PULSE_HEARTBEAT:
            beats++;
            if (tripped)
                printf("watchdog: heartbeat back after %.1f ms -> recovered\n",
                       (double)(t - last) / 1e6);
            tripped = 0;
            last = t;
            arm(timer); /* push the deadline forward */
            break;
        case PULSE_DEADLINE:
            if (!tripped) {
                /* the reaction: in a real system, command the safe state here */
                printf("watchdog: DEADLINE MISSED after beat %ld: %.3f ms since the last "
                       "heartbeat (deadline %d ms) -> SAFE STATE\n",
                       beats, (double)(t - last) / 1e6, DEADLINE_MS);
                fflush(stdout);
            }
            tripped = 1;
            break;
        case _PULSE_CODE_DISCONNECT: /* a client went away: release its scoid */
            ConnectDetach(msg.pulse.scoid);
            break;
        default: /* other kernel pulses: nothing to do here */
            break;
        }
    }
    timer_delete(timer);
    name_detach(att, 0);
    return 1;
}
