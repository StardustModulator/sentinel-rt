/* Unit tests: sentinel_ipc semantics (Linux shim on the host; same test runs on QNX). */
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "minitest.h"
#include "sentinel_ipc.h"
#include "srt_util.h"

#define MS(x) ((int64_t)(x) * 1000000LL)

enum { T_ECHO = 0x5400, T_ERR, T_SLOW, T_QUIT, T_DEFER };

typedef struct {
    uint16_t type, sub;
    int32_t x;
    char text[32];
} tmsg_t;

static volatile int pulses_seen, last_pulse_value;
static volatile sipc_rcvid_t deferred = -1;
static volatile int deferred_pid;

static void *server(void *arg)
{
    sipc_chan_t *ch = arg;
    for (;;) {
        tmsg_t m;
        sipc_msginfo_t info;
        int rc = sipc_receive(ch, &m, sizeof m, &info, MS(5000));
        if (rc != 0)
            return NULL;
        if (info.is_pulse) {
            if (info.code == 5) {
                last_pulse_value = info.value;
                pulses_seen++;
            }
            continue;
        }
        switch (m.type) {
        case T_ECHO:
            m.x *= 2;
            sipc_reply(ch, info.rcvid, 7, &m, sizeof m);
            break;
        case T_ERR:
            sipc_reply(ch, info.rcvid, -EPERM, NULL, 0);
            break;
        case T_SLOW:
            srt_sleep_ms(60);
            sipc_reply(ch, info.rcvid, 1, &m, sizeof m);
            break;
        case T_DEFER: /* hold the message unreplied; keep receiving */
            deferred = info.rcvid;
            deferred_pid = info.pid;
            break;
        case T_QUIT:
            sipc_reply(ch, info.rcvid, 0, NULL, 0);
            return NULL;
        }
    }
}

static void test_send_receive_reply_pulse(void)
{
    sipc_chan_t *ch;
    CHECK_EQ_INT(sipc_chan_create("t_srr", &ch), 0);
    sipc_chan_t *dup;
    CHECK(sipc_chan_create("t_srr", &dup) != 0); /* names are exclusive */
    pthread_t th;
    pthread_create(&th, NULL, server, ch);

    sipc_conn_t *c;
    CHECK_EQ_INT(sipc_connect("t_srr", &c), 0);

    tmsg_t m = {T_ECHO, 0, 21, "hi"}, r = {0, 0, 0, ""};
    CHECK_EQ_INT(sipc_send(c, &m, sizeof m, &r, sizeof r, MS(1000)), 7);
    CHECK_EQ_INT(r.x, 42);
    CHECK(strcmp(r.text, "hi") == 0);

    m.type = T_ERR;
    CHECK_EQ_INT(sipc_send(c, &m, sizeof m, &r, sizeof r, MS(1000)), -EPERM);

    for (int i = 0; i < 10; i++)
        CHECK_EQ_INT(sipc_send_pulse(c, 5, 100 + i), 0);
    /* a send after pulses is ordered behind them on the same connection */
    m.type = T_ECHO;
    CHECK_EQ_INT(sipc_send(c, &m, sizeof m, &r, sizeof r, MS(1000)), 7);
    CHECK_EQ_INT(pulses_seen, 10);
    CHECK_EQ_INT(last_pulse_value, 109);

    /* QNX _NTO_CHF_UNBLOCK semantics (name_attach channels): once the server
     * has received the message, the client's timeout cannot unblock it on its
     * own. A server stuck in its handler (60 ms here) keeps the client
     * REPLY-blocked past its 10 ms timeout, and the client gets the reply. */
    m.type = T_SLOW;
    m.x = 1;
    int64_t t0 = srt_now_ns();
    CHECK_EQ_INT(sipc_send(c, &m, sizeof m, &r, sizeof r, MS(10)), 1);
    int64_t dt = srt_now_ns() - t0;
    CHECK(dt >= MS(55));

    /* A live server that keeps receiving answers the unblock request
     * (sipc_receive does MsgError(rcvid, ETIMEDOUT) on _PULSE_CODE_UNBLOCK):
     * the client is released at its timeout. */
    m.type = T_DEFER;
    t0 = srt_now_ns();
    CHECK_EQ_INT(sipc_send(c, &m, sizeof m, &r, sizeof r, MS(20)), -ETIMEDOUT);
    dt = srt_now_ns() - t0;
    CHECK(dt >= MS(20) && dt < MS(150));
    CHECK(deferred >= 0);
    CHECK_EQ_INT(deferred_pid, (int)getpid()); /* sender pid reported to the server */
    m.type = T_ECHO;
    m.x = 5;
    r.x = 0;
    CHECK_EQ_INT(sipc_send(c, &m, sizeof m, &r, sizeof r, MS(1000)), 7);
    CHECK_EQ_INT(r.x, 10);

    /* second client on the same channel */
    sipc_conn_t *c2;
    CHECK_EQ_INT(sipc_connect("t_srr", &c2), 0);
    m.x = 8;
    CHECK_EQ_INT(sipc_send(c2, &m, sizeof m, &r, sizeof r, MS(1000)), 7);
    CHECK_EQ_INT(r.x, 16);
    sipc_disconnect(c2);

    m.type = T_QUIT;
    CHECK_EQ_INT(sipc_send(c, &m, sizeof m, NULL, 0, MS(1000)), 0);
    pthread_join(th, NULL);
    sipc_chan_destroy(ch);

    /* server gone: sends fail instead of hanging */
    m.type = T_ECHO;
    CHECK(sipc_send(c, &m, sizeof m, &r, sizeof r, MS(200)) < 0);
    sipc_disconnect(c);

    CHECK(sipc_connect("t_nobody_home", &c) < 0);
}

/* A server that never receives (hung before MsgReceive): the client is only
 * SEND-blocked, so its timeout applies normally; pulses never block at all. */
static void test_hung_server_never_blocks_sender(void)
{
    sipc_chan_t *ch;
    CHECK_EQ_INT(sipc_chan_create("t_hung", &ch), 0);
    sipc_conn_t *c;
    CHECK_EQ_INT(sipc_connect("t_hung", &c), 0);
    tmsg_t m = {T_ECHO, 0, 1, ""}, r;
    int64_t t0 = srt_now_ns();
    CHECK_EQ_INT(sipc_send(c, &m, sizeof m, &r, sizeof r, MS(20)), -ETIMEDOUT);
    int64_t dt = srt_now_ns() - t0;
    CHECK(dt >= MS(20) && dt < MS(150));

    /* flood pulses at a channel nobody drains: every call returns at once,
     * with 0 or -EAGAIN once the queue is full, never blocking */
    sipc_addr_t a;
    sipc_chan_addr(ch, &a);
    CHECK_EQ_INT(a.pid, (int)getpid());
    sipc_conn_t *pc;
    CHECK_EQ_INT(sipc_connect_addr("t_hung", &a, &pc), 0);
    int ok = 0, again = 0, other = 0;
    int64_t worst = 0;
    for (int i = 0; i < 5000; i++) {
        int64_t t = srt_now_ns();
        int rc = sipc_send_pulse(pc, 5, i);
        t = srt_now_ns() - t;
        if (t > worst)
            worst = t;
        if (rc == 0)
            ok++;
        else if (rc == -EAGAIN)
            again++;
        else
            other++;
    }
    printf("  5000 pulses to a hung server: %d queued, %d EAGAIN, worst call %.1f us\n", ok, again,
           (double)worst / 1e3);
    CHECK(ok > 0);
    CHECK_EQ_INT(other, 0);
    CHECK(worst < MS(20));

    /* connect-by-address checks who owns the name */
    sipc_addr_t wrong = {a.pid + 1, a.chid};
    sipc_conn_t *wc = NULL;
    CHECK(sipc_connect_addr("t_hung", &wrong, &wc) < 0);
    sipc_disconnect(pc);
    sipc_disconnect(c);
    sipc_chan_destroy(ch);
}

static void *release_later(void *arg)
{
    srt_sleep_ms(60);
    sipc_chan_destroy(arg);
    return NULL;
}

/* A restarted server waits for its exiting predecessor to free the name. */
static void test_chan_create_wait(void)
{
    sipc_chan_t *old, *nu = NULL;
    CHECK_EQ_INT(sipc_chan_create("t_restart", &old), 0);
    CHECK(sipc_chan_create_wait("t_restart", 20, &nu) != 0); /* live owner: refused */
    pthread_t th;
    pthread_create(&th, NULL, release_later, old);
    int64_t t0 = srt_now_ns();
    CHECK_EQ_INT(sipc_chan_create_wait("t_restart", 2000, &nu), 0);
    CHECK(srt_now_ns() - t0 >= MS(50));
    pthread_join(th, NULL);
    sipc_chan_destroy(nu);
}

static void test_receive_timeout(void)
{
    sipc_chan_t *ch;
    CHECK_EQ_INT(sipc_chan_create("t_rto", &ch), 0);
    char buf[16];
    sipc_msginfo_t info;
    CHECK_EQ_INT(sipc_receive(ch, buf, sizeof buf, &info, 0), -ETIMEDOUT);
    int64_t t0 = srt_now_ns();
    CHECK_EQ_INT(sipc_receive(ch, buf, sizeof buf, &info, MS(20)), -ETIMEDOUT);
    int64_t dt = srt_now_ns() - t0;
    CHECK(dt >= MS(20) && dt < MS(200));
    sipc_chan_destroy(ch);
}

static void test_timer_pulses(void)
{
    sipc_chan_t *ch;
    CHECK_EQ_INT(sipc_chan_create("t_tmr", &ch), 0);
    sipc_timer_t *one, *per;
    CHECK_EQ_INT(sipc_timer_create(ch, 9, 77, &one), 0);
    CHECK_EQ_INT(sipc_timer_create(ch, 10, 88, &per), 0);

    char buf[16];
    sipc_msginfo_t info;
    int64_t deadline = srt_now_ns() + MS(20);
    CHECK_EQ_INT(sipc_timer_arm_abs(one, deadline, 0), 0);
    CHECK_EQ_INT(sipc_receive(ch, buf, sizeof buf, &info, MS(1000)), 0);
    int64_t got = srt_now_ns();
    CHECK(info.is_pulse);
    CHECK_EQ_INT(info.code, 9);
    CHECK_EQ_INT(info.value, 77);
    CHECK(got >= deadline);
    CHECK(got - deadline < MS(50));
    /* one-shot: nothing more */
    CHECK_EQ_INT(sipc_receive(ch, buf, sizeof buf, &info, MS(30)), -ETIMEDOUT);

    /* re-arming before expiry moves the deadline (heartbeat pattern) */
    CHECK_EQ_INT(sipc_timer_arm_abs(one, srt_now_ns() + MS(10), 0), 0);
    deadline = srt_now_ns() + MS(40);
    CHECK_EQ_INT(sipc_timer_arm_abs(one, deadline, 0), 0);
    CHECK_EQ_INT(sipc_receive(ch, buf, sizeof buf, &info, MS(1000)), 0);
    CHECK(srt_now_ns() >= deadline);

    /* disarm */
    CHECK_EQ_INT(sipc_timer_arm_abs(one, srt_now_ns() + MS(10), 0), 0);
    CHECK_EQ_INT(sipc_timer_arm_abs(one, 0, 0), 0);
    CHECK_EQ_INT(sipc_receive(ch, buf, sizeof buf, &info, MS(30)), -ETIMEDOUT);

    /* periodic */
    CHECK_EQ_INT(sipc_timer_arm_abs(per, srt_now_ns() + MS(5), MS(5)), 0);
    int n = 0;
    int64_t t0 = srt_now_ns();
    while (n < 5 && sipc_receive(ch, buf, sizeof buf, &info, MS(1000)) == 0)
        if (info.is_pulse && info.code == 10 && info.value == 88)
            n++;
    CHECK_EQ_INT(n, 5);
    CHECK(srt_now_ns() - t0 >= MS(24));
    sipc_timer_arm_abs(per, 0, 0);

    sipc_timer_destroy(one);
    sipc_timer_destroy(per);
    sipc_chan_destroy(ch);
}

int main(void)
{
    char ns[64];
    snprintf(ns, sizeof ns, "test-ipc-%d", (int)getpid());
    setenv("SENTINEL_NS", ns, 1);
    RUN_TEST(test_send_receive_reply_pulse);
    RUN_TEST(test_receive_timeout);
    RUN_TEST(test_hung_server_never_blocks_sender);
    RUN_TEST(test_chan_create_wait);
    RUN_TEST(test_timer_pulses);
    TEST_MAIN_END("test_ipc");
}
