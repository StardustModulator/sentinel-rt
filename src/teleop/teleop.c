/*
 * teleop: operator input at 200 Hz.
 *
 * Each cycle: compute a Cartesian tip target (scripted trajectory or the
 * latest UDP input), solve IK, MsgSend the joint setpoint to armsim and send
 * a heartbeat pulse to the sentinel. Faults injected by faultinj arrive on
 * the "teleop" channel: stall (send nothing), added per-cycle latency and
 * random cycle drops, i.e. what a bad network link looks like to the arm.
 *
 * UDP mode (--udp PORT): datagrams of text lines on 127.0.0.1:PORT
 *   "x y z"        tip target in metres
 *   "q a b c"      joint target in radians
 * If no input arrives for --udp-stale-ms, teleop stops sending (and stops
 * heartbeating): a dead joystick must look like a dead link.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "arm_model.h"
#include "sentinel_ipc.h"
#include "srt_types.h"
#include "srt_util.h"
#include "trajectory.h"

#define WHO "teleop"

static volatile int g_stop;

typedef struct {
    int64_t stall_until;
    int latency_us;
    int drop_pct;
    int64_t until; /* auto-clear latency/drop */
    int path_req;  /* trajectory to switch to, -1 none */
} faults_t;

static void poll_faults(sipc_chan_t *ch, faults_t *f, int64_t now)
{
    for (int k = 0; k < 4; k++) {
        union {
            srt_hdr_t hdr;
            srt_teleop_fault_msg_t tf;
            unsigned char raw[SRT_MAX_MSG];
        } m;
        sipc_msginfo_t info;
        if (sipc_receive(ch, &m, sizeof m, &info, 0) != 0)
            return;
        if (info.is_pulse)
            continue;
        if (m.hdr.type != SRT_MSG_TELEOP_FAULT) {
            sipc_reply(ch, info.rcvid, -ENOSYS, NULL, 0);
            continue;
        }
        const srt_teleop_fault_msg_t *t = &m.tf;
        if (t->clear) {
            memset(f, 0, sizeof *f);
            f->path_req = -1;
        }
        if (t->path > 0 && t->path <= TRAJ_COUNT)
            f->path_req = t->path - 1;
        if (t->stall_ms > 0)
            f->stall_until = now + (int64_t)t->stall_ms * SRT_NS_PER_MS;
        if (t->latency_us >= 0)
            f->latency_us = t->latency_us;
        if (t->drop_pct >= 0)
            f->drop_pct = t->drop_pct > 100 ? 100 : t->drop_pct;
        f->until = t->duration_ms > 0 ? now + (int64_t)t->duration_ms * SRT_NS_PER_MS : 0;
        srt_log(WHO, "FAULT: stall=%d ms latency=%d us drop=%d%% duration=%d ms%s", t->stall_ms,
                f->latency_us, f->drop_pct, t->duration_ms, t->clear ? " (cleared first)" : "");
        sipc_reply(ch, info.rcvid, 0, NULL, 0);
    }
}

static int open_udp(int port)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
        return -1;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(fd, (struct sockaddr *)&a, sizeof a) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

/* Drain pending UDP input; returns 1 if a new target was parsed. */
static int read_udp(int fd, double xyz[3], double q[SRT_NJ], int *is_joint)
{
    int got = 0;
    char buf[512];
    for (;;) {
        ssize_t n = recv(fd, buf, sizeof buf - 1, MSG_DONTWAIT);
        if (n <= 0)
            return got;
        buf[n] = '\0';
        char *save = NULL;
        for (char *line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
            double a, b, c;
            if (sscanf(line, "q %lf %lf %lf", &a, &b, &c) == 3) {
                q[0] = a;
                q[1] = b;
                q[2] = c;
                *is_joint = 1;
                got = 1;
            } else if (sscanf(line, "%lf %lf %lf", &a, &b, &c) == 3) {
                xyz[0] = a;
                xyz[1] = b;
                xyz[2] = c;
                *is_joint = 0;
                got = 1;
            }
        }
    }
}

int main(int argc, char **argv)
{
    int prio = 30, rate = 200, udp_port = 0, udp_stale_ms = 200;
    double duration_s = 0;
    traj_kind_t path = TRAJ_FIGURE8;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (strcmp(a, "--path") == 0 && v) {
            int k = traj_parse(argv[++i]);
            if (k < 0) {
                fprintf(stderr, "teleop: unknown path '%s' (figure8|approach)\n", argv[i]);
                return 2;
            }
            path = (traj_kind_t)k;
        } else if (strcmp(a, "--rate-hz") == 0 && v) {
            rate = atoi(argv[++i]);
        } else if (strcmp(a, "--prio") == 0 && v) {
            prio = atoi(argv[++i]);
        } else if (strcmp(a, "--udp") == 0 && v) {
            udp_port = atoi(argv[++i]);
        } else if (strcmp(a, "--udp-stale-ms") == 0 && v) {
            udp_stale_ms = atoi(argv[++i]);
        } else if (strcmp(a, "--duration-s") == 0 && v) {
            duration_s = atof(argv[++i]);
        } else if (strcmp(a, "--quiet") == 0) {
            srt_log_quiet = 1;
        } else {
            fprintf(stderr,
                    "usage: teleop [--path figure8|approach] [--rate-hz N(200)] [--prio N(30)]\n"
                    "              [--udp PORT [--udp-stale-ms N(200)]] [--duration-s S] [--quiet]\n");
            return strcmp(a, "--help") == 0 ? 0 : 2;
        }
    }
    if (rate < 1 || rate > 2000)
        rate = 200;
    int64_t period = SRT_NS_PER_S / rate;

    srt_install_stop_handler(&g_stop);
    srt_rt_self(prio, WHO);
    sipc_chan_t *ch;
    int rc = sipc_chan_create_wait(SRT_NAME_TELEOP, 2000, &ch);
    if (rc != 0) {
        srt_log(WHO, "cannot create channel '%s': %s", SRT_NAME_TELEOP, strerror(-rc));
        return 1;
    }
    int udp = -1;
    if (udp_port > 0) {
        udp = open_udp(udp_port);
        if (udp < 0) {
            srt_log(WHO, "cannot bind UDP 127.0.0.1:%d", udp_port);
            return 1;
        }
    }
    srt_pidfile_write("teleop");
    srt_log(WHO, "up: %s at %d Hz%s", udp >= 0 ? "UDP input" : traj_name(path), rate,
            udp >= 0 ? " (stops heartbeating when input goes stale)" : "");

    sipc_conn_t *arm = NULL, *sen = NULL;
    int64_t retry_arm = 0, retry_sen = 0;
    faults_t f;
    memset(&f, 0, sizeof f);
    f.path_req = -1;
    double xyz[3], q[SRT_NJ], udp_xyz[3], udp_q[SRT_NJ];
    int udp_joint = 0;
    int64_t udp_last = 0;
    traj_eval(path, 0, udp_xyz);
    memcpy(udp_q, ARM_HOME, sizeof udp_q);
    uint32_t seq = 0, sent = 0, skipped = 0;
    int last_mode = -1;
    unsigned seed = 12345;

    int64_t t0 = srt_now_ns(), next = t0, next_log = t0 + 5 * SRT_NS_PER_S;
    int64_t end = duration_s > 0 ? t0 + (int64_t)(duration_s * 1e9) : 0;
    while (!g_stop && (!end || next < end)) {
        next += period;
        if (srt_sleep_until(next, &g_stop) != 0)
            break;
        int64_t now = srt_now_ns();
        poll_faults(ch, &f, now);
        if (f.path_req >= 0 && udp < 0) {
            /* operator switches task without a gap in the link */
            path = (traj_kind_t)f.path_req;
            f.path_req = -1;
            t0 = now;
            srt_log(WHO, "path switched to %s", traj_name(path));
        }
        if (f.until && now >= f.until) {
            f.latency_us = 0;
            f.drop_pct = 0;
            f.until = 0;
            srt_log(WHO, "fault window over: latency/drop cleared");
        }

        if (udp >= 0) {
            if (read_udp(udp, udp_xyz, udp_q, &udp_joint))
                udp_last = now;
            if (!udp_last || now - udp_last > (int64_t)udp_stale_ms * SRT_NS_PER_MS) {
                skipped++;
                continue; /* operator input lost: go silent */
            }
            if (udp_joint)
                memcpy(q, udp_q, sizeof q);
            else
                arm_ik(udp_xyz, q);
        } else {
            traj_eval(path, (double)(now - t0) / 1e9, xyz);
            arm_ik(xyz, q);
        }

        if (now < f.stall_until) {
            skipped++;
            continue;
        }
        seed = seed * 1103515245u + 12345u;
        if (f.drop_pct > 0 && (int)((seed >> 16) % 100) < f.drop_pct) {
            skipped++;
            continue;
        }
        if (f.latency_us > 0)
            srt_sleep_until(srt_now_ns() + (int64_t)f.latency_us * SRT_NS_PER_US, &g_stop);

        seq++;
        int64_t t = srt_now_ns();
        if (!arm && t >= retry_arm && sipc_connect(SRT_NAME_ARMSIM, &arm) != 0) {
            arm = NULL;
            retry_arm = t + 100 * SRT_NS_PER_MS;
        }
        if (arm) {
            srt_setpoint_msg_t m;
            memset(&m, 0, sizeof m);
            m.hdr.type = SRT_MSG_SETPOINT;
            m.seq = seq;
            m.t_sent_ns = t;
            memcpy(m.q, q, sizeof m.q);
            srt_setpoint_reply_t r;
            rc = sipc_send(arm, &m, sizeof m, &r, sizeof r, 5 * SRT_NS_PER_MS);
            if (rc >= 0) {
                sent++;
                if (r.arm_mode != last_mode) {
                    srt_log(WHO, "arm mode now %s", srt_arm_mode_name(r.arm_mode));
                    last_mode = r.arm_mode;
                }
            } else if (rc != -ETIMEDOUT) {
                sipc_disconnect(arm);
                arm = NULL;
                retry_arm = t + 100 * SRT_NS_PER_MS;
            }
        }
        if (!sen && t >= retry_sen && sipc_connect(SRT_NAME_SENTINEL, &sen) != 0) {
            sen = NULL;
            retry_sen = t + 100 * SRT_NS_PER_MS;
        }
        if (sen && sipc_send_pulse(sen, SRT_PULSE_HB_TELEOP, (int)(seq & 0x7fffffff)) != 0) {
            sipc_disconnect(sen);
            sen = NULL;
            retry_sen = t + 100 * SRT_NS_PER_MS;
        }
        if (now >= next_log) {
            srt_log(WHO, "%u setpoints sent, %u cycles skipped, arm %s", sent, skipped,
                    srt_arm_mode_name(last_mode));
            next_log = now + 5 * SRT_NS_PER_S;
        }
        /* fell behind (latency fault): don't try to catch up with a burst */
        if (srt_now_ns() > next + period)
            next = srt_now_ns();
    }
    if (arm)
        sipc_disconnect(arm);
    if (sen)
        sipc_disconnect(sen);
    if (udp >= 0)
        close(udp);
    sipc_chan_destroy(ch);
    srt_pidfile_remove("teleop");
    return 0;
}
