/*
 * Integration test: launch sentinel + armsim + teleop as real processes,
 * inject faults through the same IPC paths faultinj uses, and check the
 * supervisor's reaction against time bounds using its UDP telemetry.
 *
 *   usage: test_integration BIN_DIR
 *
 * Bounds are deliberately loose (shared CI runners, no SCHED_FIFO): they
 * check the mechanism, the benchmark measures the latency.
 */
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>

#include "ctl_client.h"
#include "minitest.h"
#include "sentinel_core.h"
#include "sentinel_ipc.h"
#include "srt_types.h"
#include "srt_util.h"

#define MS(x) ((int64_t)(x) * 1000000LL)

/* sentinel thresholds used here (relaxed controller deadline for CI) */
#define HOLD_MS 50
#define CTRL_STOP_MS 150
#define SLACK_MS 150

static const char *bindir;
static char rundir[256];
static int udp_fd;
static int udp_port;
static pid_t pid_sentinel, pid_armsim, pid_teleop;

typedef struct {
    char to[16], from[16], cause[32];
    double t_detect_ns, latency_us, timer_late_us;
    int ack;
} event_t;

static char last_state[16] = "?", last_arm_mode[16] = "?";

static pid_t spawn(const char *name, const char *const extra[])
{
    char path[512], log[512];
    snprintf(path, sizeof path, "%s/%s", bindir, name);
    snprintf(log, sizeof log, "%s/%s.log", rundir, name);
    const char *argv[24];
    int n = 0;
    argv[n++] = path;
    for (int i = 0; extra && extra[i] && n < 22; i++)
        argv[n++] = extra[i];
    argv[n] = NULL;
    pid_t pid = fork();
    if (pid == 0) {
        int fd = open(log, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd >= 0) {
            dup2(fd, 1);
            dup2(fd, 2);
            close(fd);
        }
        execv(path, (char *const *)argv);
        _exit(127);
    }
    return pid;
}

static void stop(pid_t *pid, int sig)
{
    if (*pid > 0) {
        kill(*pid, sig);
        waitpid(*pid, NULL, 0);
        *pid = 0;
    }
}

/* Read telemetry until an event matching (to, cause) arrives or timeout.
 * Also tracks the latest state. cause NULL = any. */
static int wait_event(const char *to, const char *cause, int timeout_ms, event_t *out)
{
    int64_t end = srt_now_ns() + MS(timeout_ms);
    char buf[4096];
    while (srt_now_ns() < end) {
        struct timeval tv = {0, 20000};
        setsockopt(udp_fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        ssize_t n = recv(udp_fd, buf, sizeof buf - 1, 0);
        if (n <= 0)
            continue;
        buf[n] = '\0';
        char type[16];
        if (srt_json_str(buf, "type", type, sizeof type) != 0)
            continue;
        if (strcmp(type, "state") == 0) {
            srt_json_str(buf, "state", last_state, sizeof last_state);
            srt_json_str(buf, "arm_mode", last_arm_mode, sizeof last_arm_mode);
            continue;
        }
        event_t e;
        memset(&e, 0, sizeof e);
        srt_json_str(buf, "to", e.to, sizeof e.to);
        srt_json_str(buf, "from", e.from, sizeof e.from);
        srt_json_str(buf, "cause", e.cause, sizeof e.cause);
        srt_json_num(buf, "t_detect_ns", &e.t_detect_ns);
        srt_json_num(buf, "latency_us", &e.latency_us);
        srt_json_num(buf, "timer_late_us", &e.timer_late_us);
        e.ack = strstr(buf, "\"ack\":true") != NULL;
        snprintf(last_state, sizeof last_state, "%s", e.to);
        if (strcmp(e.to, to) == 0 && (!cause || strcmp(e.cause, cause) == 0)) {
            *out = e;
            return 0;
        }
    }
    return -1;
}

static int wait_state(const char *state, int timeout_ms)
{
    int64_t end = srt_now_ns() + MS(timeout_ms);
    srt_status_reply_t r;
    while (srt_now_ns() < end) {
        if (ctl_request(SRT_CMD_NONE, &r, 200) == 0 &&
            strcmp(srt_state_name((srt_state_t)r.state), state) == 0)
            return 0;
        srt_sleep_ms(5);
    }
    return -1;
}

static void drain_udp(void)
{
    char buf[4096];
    while (recv(udp_fd, buf, sizeof buf, MSG_DONTWAIT) > 0) {
    }
}

static int teleop_stall(int ms)
{
    srt_teleop_fault_msg_t m;
    memset(&m, 0, sizeof m);
    m.hdr.type = SRT_MSG_TELEOP_FAULT;
    m.stall_ms = ms;
    m.latency_us = -1;
    m.drop_pct = -1;
    sipc_conn_t *c;
    if (sipc_connect(SRT_NAME_TELEOP, &c) != 0)
        return -1;
    int rc = sipc_send(c, &m, sizeof m, NULL, 0, MS(500));
    sipc_disconnect(c);
    return rc;
}

static void start_armsim(void)
{
    const char *a[] = {"--prio", "50", NULL};
    pid_armsim = spawn("armsim", a);
}

/* ------------------------------------------------------------------ */

static void test_system_arms_to_run(void)
{
    char tel[64];
    snprintf(tel, sizeof tel, "127.0.0.1:%d", udp_port);
    char ctrl_stop[16];
    snprintf(ctrl_stop, sizeof ctrl_stop, "%d", CTRL_STOP_MS);
    const char *sa[] = {"--telemetry", tel, "--ctrl-warn-ms", "20", "--ctrl-stop-ms", ctrl_stop,
                        NULL};
    pid_sentinel = spawn("sentinel", sa);
    sipc_conn_t *c;
    CHECK_EQ_INT(sipc_connect_wait(SRT_NAME_SENTINEL, 3000, &c), 0);
    sipc_disconnect(c);
    start_armsim();
    const char *ta[] = {"--path", "figure8", NULL};
    pid_teleop = spawn("teleop", ta);
    event_t e;
    CHECK_EQ_INT(wait_event("RUN", NULL, 5000, &e), 0);
    CHECK(strcmp(e.from, "HOLD") == 0 || strcmp(e.from, "DEGRADED") == 0);
}

static void test_teleop_stall_holds_within_bound(void)
{
    CHECK_EQ_INT(wait_state("RUN", 3000), 0);
    srt_sleep_ms(300); /* let it settle in RUN */
    drain_udp();
    int64_t t_inject = srt_now_ns();
    CHECK_EQ_INT(teleop_stall(400), 0);
    event_t e;
    int rc = wait_event("HOLD", "teleop_stale", 2000, &e);
    CHECK_EQ_INT(rc, 0);
    if (rc != 0)
        return;
    double inject_to_detect_ms = (e.t_detect_ns - (double)t_inject) / 1e6;
    printf("  stall -> HOLD: detected %.1f ms after injection (deadline %d ms), "
           "timer late %.1f us, command ack %.1f us\n",
           inject_to_detect_ms, HOLD_MS, e.timer_late_us, e.latency_us);
    /* the stall starts at teleop's next cycle (<= 5 ms after injection) */
    CHECK(inject_to_detect_ms >= HOLD_MS - 6);
    CHECK(inject_to_detect_ms <= HOLD_MS + 5 + SLACK_MS);
    CHECK(e.ack);
    CHECK(e.latency_us >= 0 && e.latency_us < 20000);
    CHECK(e.timer_late_us >= 0 && e.timer_late_us < 1000.0 * SLACK_MS);

    /* the arm is really holding */
    int64_t end = srt_now_ns() + MS(500);
    while (strcmp(last_arm_mode, "HOLD") != 0 && srt_now_ns() < end) {
        event_t dummy;
        wait_event("__none__", NULL, 30, &dummy);
    }
    CHECK(strcmp(last_arm_mode, "HOLD") == 0);

    /* link comes back: recovers on its own (not latched) */
    CHECK_EQ_INT(wait_state("RUN", 3000), 0);
}

static void test_controller_crash_safe_stops(void)
{
    drain_udp();
    int64_t t_kill = srt_now_ns();
    stop(&pid_armsim, SIGKILL);
    event_t e;
    int rc = wait_event("SAFE_STOP", "ctrl_heartbeat", 2000, &e);
    CHECK_EQ_INT(rc, 0);
    if (rc == 0) {
        double ms = (e.t_detect_ns - (double)t_kill) / 1e6;
        printf("  armsim killed -> SAFE_STOP detected after %.1f ms (deadline %d ms)\n", ms,
               CTRL_STOP_MS);
        CHECK(ms <= CTRL_STOP_MS + SLACK_MS);
        CHECK(!e.ack); /* nobody left to acknowledge: brake line (simulated) */
    }
    /* latched: stays in SAFE_STOP after the controller is back */
    start_armsim();
    srt_sleep_ms(500);
    srt_status_reply_t r;
    CHECK_EQ_INT(ctl_request(SRT_CMD_NONE, &r, 500), 0);
    CHECK_EQ_INT(r.state, SRT_ST_SAFE_STOP);
    /* operator reset -> HOLD -> RUN */
    CHECK_EQ_INT(ctl_request(SRT_CMD_RESET, &r, 500), 0);
    CHECK_EQ_INT(r.result, 0);
    CHECK_EQ_INT(wait_state("RUN", 3000), 0);
}

static void test_operator_estop_latched(void)
{
    drain_udp();
    srt_status_reply_t r;
    CHECK_EQ_INT(ctl_request(SRT_CMD_ESTOP, &r, 500), 0);
    CHECK_EQ_INT(r.state, SRT_ST_ESTOP);
    event_t e;
    CHECK_EQ_INT(wait_event("ESTOP", "operator", 1000, &e), 0);
    CHECK(e.ack);
    srt_sleep_ms(400);
    CHECK_EQ_INT(ctl_request(SRT_CMD_NONE, &r, 500), 0);
    CHECK_EQ_INT(r.state, SRT_ST_ESTOP);
    CHECK_EQ_INT(ctl_request(SRT_CMD_RESET, &r, 500), 0);
    CHECK_EQ_INT(wait_state("RUN", 3000), 0);
}

static void dump_logs(void)
{
    const char *names[] = {"sentinel", "armsim", "teleop"};
    for (int i = 0; i < 3; i++) {
        char path[512], line[512];
        snprintf(path, sizeof path, "%s/%s.log", rundir, names[i]);
        FILE *f = fopen(path, "r");
        if (!f)
            continue;
        fprintf(stderr, "---- %s ----\n", path);
        while (fgets(line, sizeof line, f))
            fputs(line, stderr);
        fclose(f);
    }
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: test_integration BIN_DIR\n");
        return 2;
    }
    bindir = argv[1];
    char ns[64];
    snprintf(ns, sizeof ns, "itest-%d", (int)getpid());
    setenv("SENTINEL_NS", ns, 1);
    snprintf(rundir, sizeof rundir, "/tmp/sentinel-rt-%s", ns);
    mkdir(rundir, 0775);
    setenv("SENTINEL_RUN_DIR", rundir, 1);
    signal(SIGPIPE, SIG_IGN);

    udp_fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t al = sizeof a;
    if (bind(udp_fd, (struct sockaddr *)&a, sizeof a) != 0 ||
        getsockname(udp_fd, (struct sockaddr *)&a, &al) != 0) {
        perror("udp");
        return 1;
    }
    udp_port = ntohs(a.sin_port);

    RUN_TEST(test_system_arms_to_run);
    if (!mt_failures)
        RUN_TEST(test_teleop_stall_holds_within_bound);
    if (!mt_failures)
        RUN_TEST(test_controller_crash_safe_stops);
    if (!mt_failures)
        RUN_TEST(test_operator_estop_latched);

    stop(&pid_teleop, SIGTERM);
    stop(&pid_armsim, SIGTERM);
    stop(&pid_sentinel, SIGTERM);
    if (mt_failures)
        dump_logs();
    else {
        const char *names[] = {"sentinel", "armsim", "teleop"};
        char path[512];
        for (int i = 0; i < 3; i++) {
            snprintf(path, sizeof path, "%s/%s.log", rundir, names[i]);
            unlink(path);
        }
        rmdir(rundir);
    }
    TEST_MAIN_END("test_integration");
}
