/*
 * faultinj: inject faults into a running Sentinel-RT system.
 *
 *   faultinj stall MS                  teleop sends nothing for MS
 *   faultinj latency US [--for MS]     teleop adds US of delay per cycle
 *   faultinj drop PCT [--for MS]       teleop drops PCT% of cycles
 *   faultinj path figure8|approach     operator switches trajectory (no gap)
 *   faultinj runaway [--joint J] [--torque NM] [--for MS]
 *                                      armsim: constant torque bias on joint J
 *   faultinj freeze MS                 armsim: control loop hangs for MS
 *   faultinj wedge [--for MS]          armsim: IPC thread spins in a busy loop
 *                                      (forever by default): commands are no
 *                                      longer applied, heartbeats continue
 *   faultinj clear                     clear teleop and armsim faults
 *   faultinj hog [--threads N] [--prio P] [--for MS]
 *                                      N busy threads at SCHED_FIFO P (default
 *                                      2 threads, prio 55: above armsim, below
 *                                      the sentinel), for MS (default 3000)
 *   faultinj kill NAME|PID [--term|--stop|--cont] [--nowait] [--wait-ms MS]
 *                                      SIGKILL (or SIGTERM / SIGSTOP / SIGCONT) a
 *                                      process; NAME is armsim, teleop, sentinel
 *                                      or sentinel-dev. KILL/TERM wait until the
 *                                      process is gone and its channel name is
 *                                      free (TERM escalates to KILL after MS).
 */
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

#include "ctl_client.h"
#include "sentinel_ipc.h"
#include "srt_types.h"
#include "srt_util.h"

#define WHO "faultinj"

static int send_to(const char *name, const void *m, size_t len)
{
    sipc_conn_t *c;
    int rc = sipc_connect(name, &c);
    if (rc != 0) {
        fprintf(stderr, "faultinj: cannot reach '%s': %s\n", name, strerror(-rc));
        return 1;
    }
    rc = sipc_send(c, m, len, NULL, 0, 500 * SRT_NS_PER_MS);
    sipc_disconnect(c);
    if (rc < 0) {
        fprintf(stderr, "faultinj: '%s' did not accept the fault: %s\n", name, strerror(-rc));
        return 1;
    }
    return 0;
}

static int teleop_fault_path(int stall_ms, int latency_us, int drop_pct, int clear, int dur_ms,
                             int path)
{
    srt_teleop_fault_msg_t m;
    memset(&m, 0, sizeof m);
    m.hdr.type = SRT_MSG_TELEOP_FAULT;
    m.stall_ms = stall_ms;
    m.latency_us = latency_us;
    m.drop_pct = drop_pct;
    m.clear = clear;
    m.duration_ms = dur_ms;
    m.path = path;
    return send_to(SRT_NAME_TELEOP, &m, sizeof m);
}

static int teleop_fault(int stall_ms, int latency_us, int drop_pct, int clear, int dur_ms)
{
    return teleop_fault_path(stall_ms, latency_us, drop_pct, clear, dur_ms, 0);
}

static int arm_fault(int kind, int joint, double mag, int dur_ms)
{
    srt_arm_fault_msg_t m;
    memset(&m, 0, sizeof m);
    m.hdr.type = SRT_MSG_ARM_FAULT;
    m.kind = kind;
    m.joint = joint;
    m.magnitude = mag;
    m.duration_ms = dur_ms;
    return send_to(SRT_NAME_ARMSIM, &m, sizeof m);
}

static volatile int g_hog_stop;
static int64_t g_hog_end;

static void *hog(void *arg)
{
    (void)arg;
    volatile unsigned long x = 0;
    while (!g_hog_stop && srt_now_ns() < g_hog_end)
        for (int i = 0; i < 10000; i++)
            x += (unsigned long)i;
    return NULL;
}

static const char *opt(int argc, char **argv, const char *name, const char *def)
{
    for (int i = 0; i + 1 < argc; i++)
        if (strcmp(argv[i], name) == 0)
            return argv[i + 1];
    return def;
}

static int has(int argc, char **argv, const char *name)
{
    for (int i = 0; i < argc; i++)
        if (strcmp(argv[i], name) == 0)
            return 1;
    return 0;
}

/* 1 if pid no longer runs (gone, or a zombie waiting to be reaped). */
static int pid_dead(int pid)
{
    if (kill((pid_t)pid, 0) != 0)
        return errno == ESRCH;
#ifdef __linux__
    char path[64], buf[256];
    snprintf(path, sizeof path, "/proc/%d/stat", pid);
    FILE *f = fopen(path, "r");
    if (!f)
        return 1;
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = '\0';
    const char *p = strrchr(buf, ')'); /* "pid (comm) S ..." */
    return p && p[1] == ' ' && (p[2] == 'Z' || p[2] == 'X');
#else
    return 0;
#endif
}

/* Wait until the process is gone; for our servers, until the channel name is
 * free (that is what a restart needs). 0 = gone, -ETIMEDOUT otherwise. */
static int wait_gone(int pid, const char *chan, int timeout_ms)
{
    int64_t end = srt_now_ns() + (int64_t)timeout_ms * SRT_NS_PER_MS;
    for (;;) {
        int gone = pid_dead(pid);
        if (!gone && chan) {
            sipc_conn_t *c;
            if (sipc_connect(chan, &c) == 0)
                sipc_disconnect(c);
            else
                gone = 1; /* name released: the process has closed its channel */
        }
        if (gone)
            return 0;
        if (srt_now_ns() >= end)
            return -ETIMEDOUT;
        srt_sleep_ms(2);
    }
}

static void usage(void)
{
    fprintf(stderr,
            "usage: faultinj stall MS | latency US [--for MS] | drop PCT [--for MS]\n"
            "       faultinj path figure8|approach\n"
            "       faultinj runaway [--joint J(0)] [--torque NM(12)] [--for MS(0=until clear)]\n"
            "       faultinj freeze MS | wedge [--for MS(0=forever)] | clear\n"
            "       faultinj hog [--threads N(2)] [--prio P(55)] [--for MS(3000)]\n"
            "       faultinj kill armsim|teleop|sentinel|sentinel-dev|PID\n"
            "                [--term | --stop | --cont] [--nowait] [--wait-ms MS(3000)]\n"
            "  Every command but 'clear' first tells the sentinel what is being injected\n"
            "  (a marker for its telemetry / the dashboard; best effort, 50 ms max).\n"
            "  --no-mark skips that.\n");
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        usage();
        return 2;
    }
    const char *cmd = argv[1];
    const char *arg = argc > 2 ? argv[2] : NULL;
    int dur = atoi(opt(argc, argv, "--for", "0"));

    /* fault marker for the dashboard timeline: best effort, never blocks long */
    bool mark = strcmp(cmd, "clear") != 0;
    char what[240] = "";
    size_t off = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--no-mark") == 0) {
            mark = false;
            continue;
        }
        int w = snprintf(what + off, sizeof what - off, "%s%s", off ? " " : "", argv[i]);
        if (w < 0 || (size_t)w >= sizeof what - off)
            break;
        off += (size_t)w;
    }
    if (mark)
        (void)ctl_note_fault(what, 50);

    if (strcmp(cmd, "stall") == 0 && arg)
        return teleop_fault(atoi(arg), -1, -1, 0, 0);
    if (strcmp(cmd, "latency") == 0 && arg)
        return teleop_fault(0, atoi(arg), -1, 0, dur);
    if (strcmp(cmd, "drop") == 0 && arg)
        return teleop_fault(0, -1, atoi(arg), 0, dur);
    if (strcmp(cmd, "path") == 0 && arg) {
        int k = strcmp(arg, "figure8") == 0 ? 1 : strcmp(arg, "approach") == 0 ? 2 : 0;
        if (!k) {
            fprintf(stderr, "faultinj: unknown path '%s' (figure8|approach)\n", arg);
            return 2;
        }
        return teleop_fault_path(0, -1, -1, 0, 0, k);
    }
    if (strcmp(cmd, "runaway") == 0)
        return arm_fault(SRT_ARM_FAULT_RUNAWAY, atoi(opt(argc, argv, "--joint", "0")),
                         atof(opt(argc, argv, "--torque", "12")), dur);
    if (strcmp(cmd, "freeze") == 0 && arg)
        return arm_fault(SRT_ARM_FAULT_FREEZE, 0, 0, atoi(arg));
    if (strcmp(cmd, "wedge") == 0)
        return arm_fault(SRT_ARM_FAULT_WEDGE, 0, 0, dur);
    if (strcmp(cmd, "clear") == 0) {
        int a = teleop_fault(0, 0, 0, 1, 0);
        int b = arm_fault(SRT_ARM_FAULT_CLEAR, 0, 0, 0);
        return a || b;
    }
    if (strcmp(cmd, "hog") == 0) {
        int n = atoi(opt(argc, argv, "--threads", "2"));
        int prio = atoi(opt(argc, argv, "--prio", "55"));
        int ms = atoi(opt(argc, argv, "--for", "3000"));
        if (n < 1 || n > 64)
            n = 2;
        if (ms < 1 || ms > 60000)
            ms = 3000; /* bounded: a FIFO busy loop must always end */
        g_hog_end = srt_now_ns() + (int64_t)ms * SRT_NS_PER_MS;
        pthread_t th[64];
        int started = 0;
        for (int i = 0; i < n; i++)
            if (srt_thread_start(&th[i], prio, hog, NULL, WHO) == 0)
                started++;
            else
                break;
        srt_log(WHO, "CPU hog: %d threads at prio %d for %d ms", started, prio, ms);
        for (int i = 0; i < started; i++)
            pthread_join(th[i], NULL);
        srt_log(WHO, "CPU hog finished");
        return 0;
    }
    if (strcmp(cmd, "kill") == 0 && arg) {
        int pid = 0;
        char *end = NULL;
        long v = strtol(arg, &end, 10);
        const char *chan = NULL; /* channel the victim serves, if it is one of ours */
        if (end && *end == '\0' && v > 1)
            pid = (int)v;
        else if (srt_pidfile_read(arg, &pid) != 0) {
            fprintf(stderr, "faultinj: no pid file for '%s' in %s\n", arg, srt_run_dir());
            return 1;
        }
        if (strcmp(arg, "armsim") == 0)
            chan = SRT_NAME_ARMSIM;
        else if (strcmp(arg, "teleop") == 0)
            chan = SRT_NAME_TELEOP;
        else if (strcmp(arg, "sentinel") == 0)
            chan = SRT_NAME_SENTINEL;
        int sig = has(argc, argv, "--term")   ? SIGTERM
                  : has(argc, argv, "--stop") ? SIGSTOP
                  : has(argc, argv, "--cont") ? SIGCONT
                                              : SIGKILL;
        const char *signame = sig == SIGKILL   ? "SIGKILL"
                              : sig == SIGTERM ? "SIGTERM"
                              : sig == SIGSTOP ? "SIGSTOP"
                                               : "SIGCONT";
        int64_t t0 = srt_now_ns();
        if (kill((pid_t)pid, sig) != 0) {
            fprintf(stderr, "faultinj: kill %d: %s\n", pid, strerror(errno));
            return 1;
        }
        if (sig == SIGSTOP || sig == SIGCONT || has(argc, argv, "--nowait")) {
            srt_log(WHO, "sent %s to %s (pid %d)", signame, arg, pid);
            return 0;
        }
        /* Signals are asynchronous: wait until the victim is really gone (its
         * channel name released), so whoever restarts it next cannot race the
         * dying instance for the name. SIGTERM escalates to SIGKILL. */
        int wait_ms = atoi(opt(argc, argv, "--wait-ms", "3000"));
        int rc = wait_gone(pid, chan, wait_ms);
        if (rc != 0 && sig == SIGTERM) {
            srt_log(WHO, "%s (pid %d) ignored SIGTERM for %d ms: SIGKILL", arg, pid, wait_ms);
            kill((pid_t)pid, SIGKILL);
            rc = wait_gone(pid, chan, wait_ms);
        }
        srt_log(WHO, "sent %s to %s (pid %d): %s after %.1f ms", signame, arg, pid,
                rc == 0 ? "gone" : "STILL PRESENT", (double)(srt_now_ns() - t0) / 1e6);
        return rc == 0 ? 0 : 1;
    }
    usage();
    return 2;
}
