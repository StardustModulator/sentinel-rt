/*
 * latbench: reaction-latency benchmark for the sentinel.
 *
 * latbench plays the teleop link itself (200 Hz heartbeat pulses), so the
 * fault instant is known exactly: it is the last heartbeat it sent before
 * going silent. For each of N stalls it waits for the sentinel's DEGRADED and
 * HOLD events on the UDP telemetry and records:
 *
 *   detect -> ack     detection until armsim's control loop has the new mode
 *                     in force (command pulse -> applied at the next 1 kHz
 *                     tick -> ack pulse back): the supervisor's reaction path
 *   timer lateness    detection time minus the deadline it was enforcing
 *   fault -> detect   last heartbeat until detection (= deadline + lateness)
 *
 * Requires sentinel (with --telemetry 127.0.0.1:PORT) and armsim running;
 * bench/run-bench.sh sets that up.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "ctl_client.h"
#include "sentinel_core.h"
#include "sentinel_ipc.h"
#include "srt_types.h"
#include "srt_util.h"

#define WHO "latbench"
#define MAXN 10000

typedef struct {
    int iter;
    char to[16];
    double t_fault_ns, t_deadline_ns, t_detect_ns, latency_us, timer_late_us;
    int ack;
} sample_t;

static sample_t S[2 * MAXN + 16];
static int nS;

static void stats(const char *label, const char *to, int which, FILE *out)
{
    static double v[2 * MAXN + 16];
    int n = 0;
    double sum = 0;
    for (int i = 0; i < nS; i++) {
        if (strcmp(S[i].to, to) != 0 || !S[i].ack)
            continue;
        double x = which == 0   ? S[i].latency_us
                   : which == 1 ? S[i].timer_late_us
                                : (S[i].t_detect_ns - S[i].t_fault_ns) / 1e3;
        v[n++] = x;
        sum += x;
    }
    if (!n) {
        fprintf(out, "  %-34s %6d %10s %10s %10s %10s\n", label, 0, "-", "-", "-", "-");
        return;
    }
    double p50 = srt_quantile(v, (size_t)n, 0.5), p99 = srt_quantile(v, (size_t)n, 0.99);
    fprintf(out, "  %-34s %6d %10.1f %10.1f %10.1f %10.1f\n", label, n, p50, p99, v[n - 1],
            sum / n);
}

static void histogram(const char *to)
{
    /* log2 bins from 1 us to ~65 ms */
    int bins[18] = {0};
    int n = 0, mx = 0;
    for (int i = 0; i < nS; i++) {
        if (strcmp(S[i].to, to) != 0 || !S[i].ack)
            continue;
        double us = S[i].latency_us;
        int b = 0;
        while (b < 17 && us >= (double)(2 << b))
            b++;
        bins[b]++;
        n++;
    }
    for (int b = 0; b < 18; b++)
        if (bins[b] > mx)
            mx = bins[b];
    if (!n)
        return;
    printf("\n  detect -> ack latency histogram (%s, n=%d)\n", to, n);
    for (int b = 0; b < 18; b++) {
        if (!bins[b])
            continue;
        double lo = b ? (double)(1 << b) : 0, hi = (double)(2 << b);
        int w = (int)(50.0 * bins[b] / mx + 0.5);
        printf("  %7.0f - %-7.0f us |", lo, hi);
        for (int k = 0; k < w; k++)
            putchar('#');
        printf(" %d\n", bins[b]);
    }
}

int main(int argc, char **argv)
{
    int N = 200, port = 47100, prio = 52, stall_ms = 80;
    const char *csv = NULL, *label = "host";
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (strcmp(a, "-n") == 0 && v)
            N = atoi(argv[++i]);
        else if (strcmp(a, "--port") == 0 && v)
            port = atoi(argv[++i]);
        else if (strcmp(a, "--csv") == 0 && v)
            csv = argv[++i];
        else if (strcmp(a, "--prio") == 0 && v)
            prio = atoi(argv[++i]);
        else if (strcmp(a, "--stall-ms") == 0 && v)
            stall_ms = atoi(argv[++i]);
        else if (strcmp(a, "--label") == 0 && v)
            label = argv[++i];
        else {
            fprintf(stderr, "usage: latbench [-n N(200)] [--port P(47100)] [--csv PATH]\n"
                            "                [--prio P(52)] [--stall-ms MS(80)] [--label TEXT]\n");
            return 2;
        }
    }
    if (N < 1 || N > MAXN)
        N = 200;
    srt_rt_self(prio, WHO);

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(fd, (struct sockaddr *)&a, sizeof a) != 0) {
        fprintf(stderr, "latbench: cannot bind UDP 127.0.0.1:%d: %s\n", port, strerror(errno));
        return 1;
    }
    sipc_conn_t *sen;
    if (sipc_connect_wait(SRT_NAME_SENTINEL, 5000, &sen) != 0) {
        fprintf(stderr, "latbench: sentinel not reachable\n");
        return 1;
    }

    enum { WAIT_RUN, STALL, RECOVER } phase = WAIT_RUN;
    const int64_t period = 5 * SRT_NS_PER_MS;
    int iter = 0, misses = 0, resets = 0;
    int64_t next = srt_now_ns(), t_last_hb = 0, run_since = 0, stall_start = 0;
    int64_t t_begin = next;
    bool got_hold = false;
    char state[16] = "?";
    uint32_t seq = 0;

    printf("latbench: %d teleop stalls of %d ms (label %s)\n", N, stall_ms, label);
    while (iter < N) {
        next += period;
        srt_sleep_until(next, NULL);
        int64_t now = srt_now_ns();

        if (phase != STALL) {
            if (sipc_send_pulse(sen, SRT_PULSE_HB_TELEOP, (int)(++seq & 0x7fffffff)) == 0)
                t_last_hb = srt_now_ns();
        }

        char buf[4096];
        ssize_t n;
        while ((n = recv(fd, buf, sizeof buf - 1, MSG_DONTWAIT)) > 0) {
            buf[n] = '\0';
            char type[16];
            if (srt_json_str(buf, "type", type, sizeof type) != 0)
                continue;
            if (strcmp(type, "state") == 0) {
                srt_json_str(buf, "state", state, sizeof state);
                continue;
            }
            char to[16] = "", cause[32] = "";
            srt_json_str(buf, "to", to, sizeof to);
            srt_json_str(buf, "cause", cause, sizeof cause);
            snprintf(state, sizeof state, "%s", to);
            if (phase != STALL || strcmp(cause, "teleop_stale") != 0)
                continue;
            if (strcmp(to, "DEGRADED") != 0 && strcmp(to, "HOLD") != 0)
                continue;
            sample_t *s = &S[nS++];
            s->iter = iter;
            snprintf(s->to, sizeof s->to, "%s", to);
            s->t_fault_ns = (double)stall_start;
            srt_json_num(buf, "t_deadline_ns", &s->t_deadline_ns);
            srt_json_num(buf, "t_detect_ns", &s->t_detect_ns);
            srt_json_num(buf, "latency_us", &s->latency_us);
            srt_json_num(buf, "timer_late_us", &s->timer_late_us);
            s->ack = strstr(buf, "\"ack\":true") != NULL;
            if (strcmp(to, "HOLD") == 0)
                got_hold = true;
        }

        if (strcmp(state, "SAFE_STOP") == 0 || strcmp(state, "ESTOP") == 0) {
            /* e.g. armsim starved under load: count it, reset, carry on */
            srt_status_reply_t r;
            if (ctl_request(SRT_CMD_RESET, &r, 200) == 0 && r.result == 0) {
                resets++;
                snprintf(state, sizeof state, "HOLD");
            }
            phase = RECOVER;
            continue;
        }

        switch (phase) {
        case WAIT_RUN:
        case RECOVER:
            if (strcmp(state, "RUN") == 0) {
                if (!run_since)
                    run_since = now;
                if (now - run_since >= 100 * SRT_NS_PER_MS) {
                    phase = STALL;
                    stall_start = t_last_hb;
                    got_hold = false;
                    run_since = 0;
                }
            } else {
                run_since = 0;
            }
            break;
        case STALL:
            if (now - stall_start >= (int64_t)stall_ms * SRT_NS_PER_MS) {
                if (!got_hold) {
                    /* give late telemetry another 500 ms before calling it a miss */
                    if (now - stall_start < (int64_t)(stall_ms + 500) * SRT_NS_PER_MS)
                        break;
                    misses++;
                }
                iter++;
                phase = RECOVER;
                if (iter % 20 == 0 || iter == N)
                    fprintf(stderr, "\r  %d/%d stalls", iter, N);
            }
            break;
        }
        if (now - t_begin > (int64_t)(N * 2 + 30) * SRT_NS_PER_S) {
            fprintf(stderr, "\nlatbench: giving up (system not returning to RUN; state %s)\n",
                    state);
            break;
        }
    }
    fprintf(stderr, "\n");
    sipc_disconnect(sen);

    int unacked = 0;
    for (int i = 0; i < nS; i++)
        unacked += !S[i].ack;
    printf("\nSentinel-RT reaction latency  [%s]  %d stalls, %d missed, %d resets, "
           "%d commands not acked within the sentinel's timeout (excluded below)\n",
           label, iter, misses, resets, unacked);
    printf("  %-34s %6s %10s %10s %10s %10s\n", "metric (us)", "n", "p50", "p99", "max", "mean");
    stats("HOLD: detect -> arm ack", "HOLD", 0, stdout);
    stats("DEGRADED: detect -> arm ack", "DEGRADED", 0, stdout);
    stats("HOLD: timer lateness", "HOLD", 1, stdout);
    stats("DEGRADED: timer lateness", "DEGRADED", 1, stdout);
    stats("HOLD: last heartbeat -> detect", "HOLD", 2, stdout);
    histogram("HOLD");

    if (csv) {
        FILE *f = fopen(csv, "w");
        if (!f) {
            fprintf(stderr, "latbench: cannot write %s: %s\n", csv, strerror(errno));
            return 1;
        }
        fprintf(f, "label,iter,to,t_fault_ns,t_deadline_ns,t_detect_ns,fault_to_detect_us,"
                   "timer_late_us,latency_us,ack\n");
        for (int i = 0; i < nS; i++)
            fprintf(f, "%s,%d,%s,%.0f,%.0f,%.0f,%.3f,%.3f,%.3f,%d\n", label, S[i].iter, S[i].to,
                    S[i].t_fault_ns, S[i].t_deadline_ns, S[i].t_detect_ns,
                    (S[i].t_detect_ns - S[i].t_fault_ns) / 1e3, S[i].timer_late_us,
                    S[i].latency_us, S[i].ack);
        fclose(f);
        printf("\n  wrote %d samples to %s\n", nS, csv);
    }
    return misses ? 1 : 0;
}
