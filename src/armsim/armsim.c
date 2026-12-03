/*
 * armsim: simulated 3-DOF arm controller.
 *
 * Threads:
 *   control  (SCHED_FIFO, default prio 50): 1 kHz loop on clock_nanosleep
 *            TIMER_ABSTIME; applies the mode commanded by the sentinel, runs
 *            the PD/dynamics step, sends a heartbeat pulse every tick and
 *            records wake-up jitter and overruns.
 *   ipc      server on channel "armsim": setpoints (teleop, MsgSend), mode
 *            command pulses (sentinel), fault injection (faultinj). On QNX it
 *            runs at a low base priority and inherits each sender's priority.
 *   publish  sends joint state to the sentinel (MsgSend) every N ticks, and
 *            opens the control loop's heartbeat connection for it (so the
 *            1 kHz loop never blocks in name_open()).
 *
 * Command path (sentinel -> arm): SRT_PULSE_ARM_CMD carries (seq, mode). The
 * control loop applies it at its next tick and only then answers with an
 * SRT_PULSE_ARM_ACK pulse: the ack means "in force", not "received". If the
 * ack does not come back in time, the sentinel escalates (see sentinel_main).
 *
 * Fail-safe: starts in HOLD and only moves when the sentinel commands RUN;
 * if the sentinel stops accepting joint state for 250 ms the arm brakes.
 */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "arm_dyn.h"
#include "arm_model.h"
#include "sentinel_ipc.h"
#include "srt_types.h"
#include "srt_util.h"

#define WHO "armsim"

static volatile int g_stop;

static struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    /* inputs from the ipc thread */
    double q_cmd[SRT_NJ];
    int req_mode;
    uint32_t req_seq; /* sentinel's command sequence number */
    bool req_pending; /* a command pulse arrived since the last tick */
    double tau_bias[SRT_NJ];
    int64_t bias_until_ns; /* 0 = until cleared */
    int freeze_ms;
    /* outputs from the control thread */
    int cur_mode;
    srt_joint_state_msg_t js;
    bool js_new;
    /* from the publisher */
    int64_t sentinel_ok_ns;
    sipc_conn_t *hb_offer; /* heartbeat connection handed to the control loop */
    bool hb_want;          /* control loop has no heartbeat connection */
} G;

static sipc_addr_t g_addr; /* our channel, published in every joint state */

static int64_t g_period_ns = SRT_NS_PER_MS;
static int g_pub_div = 2;

/* ------------------------------------------------------------------ */

static void *control_thread(void *arg)
{
    (void)arg;
    arm_params_t P;
    arm_params_default(&P);
    arm_state_t A;
    arm_init(&A, ARM_HOME);
    const double dt = (double)g_period_ns / 1e9;

    sipc_conn_t *hb = NULL;
    uint32_t applied_seq = 0, overruns = 0;
    int64_t jitter_max = 0, t_applied = 0;
    uint64_t ticks = 0;
    bool watchdog_tripped = false;

    int64_t next = srt_now_ns();
    while (!g_stop) {
        next += g_period_ns;
        if (srt_sleep_until(next, &g_stop) != 0)
            break;
        int64_t wake = srt_now_ns();
        if (wake - next > jitter_max)
            jitter_max = wake - next;

        int freeze_ms;
        bool ack = false;
        pthread_mutex_lock(&G.mu);
        if (G.req_pending) {
            /* re-asserting the current mode (keepalive) must not re-latch
             * the HOLD position, so only a real change goes to the model */
            if (G.req_mode != A.mode || watchdog_tripped)
                arm_set_mode(&A, G.req_mode);
            applied_seq = G.req_seq;
            t_applied = wake;
            watchdog_tripped = false;
            G.req_pending = false;
            ack = true;
        }
        if (!hb && G.hb_offer) { /* take the connection the publisher opened */
            hb = G.hb_offer;
            G.hb_offer = NULL;
        }
        G.hb_want = (hb == NULL);
        memcpy(A.q_cmd, G.q_cmd, sizeof A.q_cmd);
        if (G.bias_until_ns && wake >= G.bias_until_ns) {
            memset(G.tau_bias, 0, sizeof G.tau_bias);
            G.bias_until_ns = 0;
        }
        memcpy(A.tau_bias, G.tau_bias, sizeof A.tau_bias);
        freeze_ms = G.freeze_ms;
        G.freeze_ms = 0;
        /* lost the supervisor: brake on our own */
        if (G.sentinel_ok_ns && wake - G.sentinel_ok_ns > 250 * SRT_NS_PER_MS &&
            A.mode != SRT_ARM_STOP && !watchdog_tripped) {
            arm_set_mode(&A, SRT_ARM_STOP);
            watchdog_tripped = true;
            srt_log(WHO, "sentinel unreachable for 250 ms: braking (local watchdog)");
        }
        G.cur_mode = A.mode;
        pthread_mutex_unlock(&G.mu);

        /* the command is in force: tell the sentinel (a pulse, never blocks) */
        if (ack && hb) {
            int rc = sipc_send_pulse(hb, SRT_PULSE_ARM_ACK, SRT_CMD_PACK(applied_seq, A.mode));
            if (rc != 0 && rc != -EAGAIN) {
                sipc_disconnect(hb);
                hb = NULL;
            }
        }

        if (freeze_ms > 0) {
            srt_log(WHO, "FAULT: control loop frozen for %d ms", freeze_ms);
            srt_sleep_ms(freeze_ms); /* simulated hung controller: no heartbeats */
        }

        arm_step(&A, &P, dt);
        ticks++;

        /* heartbeat from the control loop itself: proves the loop is alive */
        if (hb) {
            int rc = sipc_send_pulse(hb, SRT_PULSE_HB_ARM, (int)(ticks & 0x7fffffff));
            if (rc != 0 && rc != -EAGAIN) {
                sipc_disconnect(hb);
                hb = NULL;
            }
        }

        if (ticks % (uint64_t)g_pub_div == 0) {
            pthread_mutex_lock(&G.mu);
            srt_joint_state_msg_t *js = &G.js;
            js->hdr.type = SRT_MSG_JOINT_STATE;
            js->seq++;
            js->arm_mode = A.mode;
            js->t_ns = wake;
            memcpy(js->q, A.q, sizeof js->q);
            memcpy(js->qd, A.qd, sizeof js->qd);
            js->ticks = ticks;
            js->overruns = overruns;
            js->cmd_seq_applied = applied_seq;
            js->jitter_max_ns = jitter_max;
            js->t_cmd_applied_ns = t_applied;
            js->arm_pid = g_addr.pid;
            js->arm_chid = g_addr.chid;
            G.js_new = true;
            pthread_cond_signal(&G.cv);
            pthread_mutex_unlock(&G.mu);
        }

        /* overrun: work finished after the next release time */
        int64_t end = srt_now_ns();
        if (end > next + g_period_ns) {
            int64_t missed = (end - next) / g_period_ns;
            overruns += (uint32_t)missed;
            next += missed * g_period_ns;
        }
    }
    if (hb)
        sipc_disconnect(hb);
    srt_log(WHO, "control loop: %llu ticks, %u overruns, max wake-up jitter %.1f us",
            (unsigned long long)ticks, overruns, (double)jitter_max / 1e3);
    return NULL;
}

static void *publish_thread(void *arg)
{
    (void)arg;
    sipc_conn_t *c = NULL;
    int64_t retry = 0, hb_retry = 0;
    srt_joint_state_msg_t js;
    while (!g_stop) {
        pthread_mutex_lock(&G.mu);
        while (!G.js_new && !g_stop) {
            struct timespec ts = srt_ns_to_ts(srt_now_ns() + 100 * SRT_NS_PER_MS);
            pthread_cond_timedwait(&G.cv, &G.mu, &ts);
        }
        js = G.js;
        G.js_new = false;
        pthread_mutex_unlock(&G.mu);
        if (g_stop)
            break;

        int64_t now = srt_now_ns();
        /* the control loop needs a heartbeat connection: open it here, where
         * blocking in name_open() cannot stall the 1 kHz loop */
        pthread_mutex_lock(&G.mu);
        bool want = G.hb_want && !G.hb_offer;
        pthread_mutex_unlock(&G.mu);
        if (want && now >= hb_retry) {
            sipc_conn_t *h;
            if (sipc_connect(SRT_NAME_SENTINEL, &h) == 0) {
                pthread_mutex_lock(&G.mu);
                G.hb_offer = h;
                pthread_mutex_unlock(&G.mu);
            } else {
                hb_retry = now + 100 * SRT_NS_PER_MS;
            }
        }
        if (!c && now >= retry && sipc_connect(SRT_NAME_SENTINEL, &c) != 0) {
            c = NULL;
            retry = now + 100 * SRT_NS_PER_MS;
        }
        if (!c)
            continue;
        int rc = sipc_send(c, &js, sizeof js, NULL, 0, 5 * SRT_NS_PER_MS);
        if (rc >= 0) {
            pthread_mutex_lock(&G.mu);
            G.sentinel_ok_ns = srt_now_ns();
            pthread_mutex_unlock(&G.mu);
        } else if (rc != -ETIMEDOUT) {
            sipc_disconnect(c);
            c = NULL;
            retry = now + 100 * SRT_NS_PER_MS;
        }
    }
    if (c)
        sipc_disconnect(c);
    pthread_mutex_lock(&G.mu);
    if (G.hb_offer)
        sipc_disconnect(G.hb_offer);
    G.hb_offer = NULL;
    pthread_mutex_unlock(&G.mu);
    return NULL;
}

static void serve(sipc_chan_t *ch, int64_t end_ns)
{
    union {
        srt_hdr_t hdr;
        srt_setpoint_msg_t sp;
        srt_arm_fault_msg_t fault;
        unsigned char raw[SRT_MAX_MSG];
    } m;
    while (!g_stop) {
        sipc_msginfo_t info;
        int rc = sipc_receive(ch, &m, sizeof m, &info, 200 * SRT_NS_PER_MS);
        if (end_ns && srt_now_ns() >= end_ns)
            break;
        if (rc != 0)
            continue;
        if (info.is_pulse) {
            if (info.code == SRT_PULSE_ARM_CMD) {
                int mode = SRT_CMD_MODE(info.value);
                if (mode >= SRT_ARM_MODE_COUNT)
                    continue;
                pthread_mutex_lock(&G.mu);
                G.req_mode = mode;
                G.req_seq = SRT_CMD_SEQ(info.value);
                G.req_pending = true; /* applied (and acked) at the next tick */
                pthread_mutex_unlock(&G.mu);
            }
            continue;
        }
        switch (m.hdr.type) {
        case SRT_MSG_SETPOINT: {
            srt_setpoint_reply_t r = {0, 0};
            pthread_mutex_lock(&G.mu);
            memcpy(G.q_cmd, m.sp.q, sizeof G.q_cmd);
            r.arm_mode = G.cur_mode;
            pthread_mutex_unlock(&G.mu);
            sipc_reply(ch, info.rcvid, 0, &r, sizeof r);
            break;
        }
        case SRT_MSG_ARM_FAULT: {
            const srt_arm_fault_msg_t *f = &m.fault;
            pthread_mutex_lock(&G.mu);
            if (f->kind == SRT_ARM_FAULT_CLEAR) {
                memset(G.tau_bias, 0, sizeof G.tau_bias);
                G.bias_until_ns = 0;
            } else if (f->kind == SRT_ARM_FAULT_RUNAWAY && f->joint >= 0 && f->joint < SRT_NJ) {
                memset(G.tau_bias, 0, sizeof G.tau_bias);
                G.tau_bias[f->joint] = f->magnitude;
                G.bias_until_ns =
                    f->duration_ms > 0 ? srt_now_ns() + f->duration_ms * SRT_NS_PER_MS : 0;
            } else if (f->kind == SRT_ARM_FAULT_FREEZE) {
                G.freeze_ms = f->duration_ms;
            }
            pthread_mutex_unlock(&G.mu);
            srt_log(WHO, "FAULT injected: kind=%d joint=%d magnitude=%.2f duration=%d ms", f->kind,
                    f->joint, f->magnitude, f->duration_ms);
            sipc_reply(ch, info.rcvid, 0, NULL, 0);
            if (f->kind == SRT_ARM_FAULT_WEDGE) {
                /* Simulated software fault: the IPC thread spins forever (or
                 * for duration_ms). Command pulses pile up unread, so nothing
                 * the sentinel sends is applied, while the control loop keeps
                 * heartbeating: only an ack deadline can notice this. */
                int64_t until = f->duration_ms > 0 ? srt_now_ns() + f->duration_ms * SRT_NS_PER_MS : 0;
                srt_log(WHO, "FAULT: IPC thread wedged in a busy loop %s", until ? "(bounded)" : "(until killed)");
                volatile unsigned long x = 0;
                while (!g_stop && (!until || srt_now_ns() < until))
                    for (int i = 0; i < 100000; i++)
                        x += (unsigned long)i;
                srt_log(WHO, "IPC thread un-wedged");
            }
            break;
        }
        default:
            sipc_reply(ch, info.rcvid, -ENOSYS, NULL, 0);
        }
    }
}

int main(int argc, char **argv)
{
    int prio = 50, rate = 1000;
    double duration_s = 0;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (strcmp(a, "--prio") == 0 && v) {
            prio = atoi(argv[++i]);
        } else if (strcmp(a, "--rate-hz") == 0 && v) {
            rate = atoi(argv[++i]);
        } else if (strcmp(a, "--pub-div") == 0 && v) {
            g_pub_div = atoi(argv[++i]) > 0 ? atoi(argv[i]) : 2;
        } else if (strcmp(a, "--duration-s") == 0 && v) {
            duration_s = atof(argv[++i]);
        } else if (strcmp(a, "--quiet") == 0) {
            srt_log_quiet = 1;
        } else {
            fprintf(stderr, "usage: armsim [--prio N(50)] [--rate-hz N(1000)] [--pub-div N(2)]\n"
                            "              [--duration-s S] [--quiet]\n");
            return strcmp(a, "--help") == 0 ? 0 : 2;
        }
    }
    if (rate < 10 || rate > 10000)
        rate = 1000;
    g_period_ns = SRT_NS_PER_S / rate;

    srt_install_stop_handler(&g_stop);
    srt_mutex_init_pi(&G.mu);
    pthread_condattr_t ca;
    pthread_condattr_init(&ca);
    pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
    pthread_cond_init(&G.cv, &ca);
    memcpy(G.q_cmd, ARM_HOME, sizeof G.q_cmd);
    G.req_mode = SRT_ARM_HOLD;
    G.cur_mode = SRT_ARM_HOLD;

    sipc_chan_t *ch;
    int rc = sipc_chan_create_wait(SRT_NAME_ARMSIM, 2000, &ch);
    if (rc != 0) {
        srt_log(WHO, "cannot create channel '%s': %s", SRT_NAME_ARMSIM, strerror(-rc));
        return 1;
    }
    sipc_chan_addr(ch, &g_addr);
#ifdef __QNXNTO__
    int ipc_prio = 20; /* QNX: the server thread inherits each sender's priority */
#else
    int ipc_prio = prio + 5; /* Linux shim: no priority inheritance, so run it high */
#endif
    srt_rt_self(ipc_prio, WHO);

    pthread_t ctl, pub;
    if (srt_thread_start(&ctl, prio, control_thread, NULL, WHO) != 0 ||
        srt_thread_start(&pub, prio - 5, publish_thread, NULL, WHO) != 0) {
        srt_log(WHO, "cannot start threads");
        return 1;
    }
    srt_pidfile_write("armsim");
    srt_log(WHO, "up: %d Hz control loop, prio %d, starting in HOLD", rate, prio);

    int64_t end = duration_s > 0 ? srt_now_ns() + (int64_t)(duration_s * 1e9) : 0;
    serve(ch, end);

    g_stop = 1;
    pthread_cond_broadcast(&G.cv);
    pthread_join(ctl, NULL);
    pthread_join(pub, NULL);
    sipc_chan_destroy(ch);
    srt_pidfile_remove("armsim");
    return 0;
}
