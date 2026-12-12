/*
 * Telemetry formatting: the JSON lines the dashboard reads.
 *
 * Covers the evidence fields (platform, ipc counters, /dev/sentinel front end),
 * the annotations (scenario, profile, marks), JSON string escaping, worst-case
 * line length and truncation detection. Backward compatibility: every field
 * that existed before is still emitted unchanged (older dashboards ignore the
 * new ones).
 *
 *   test_tel            run the checks
 *   test_tel --dump     print sample lines (make unit pipes them through
 *                       python3's json module to prove they parse)
 */
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "minitest.h"
#include "sentinel_ipc.h"
#include "telemetry.h"

/* Minimal structural check: braces/brackets balance outside strings, strings
 * close, no raw control characters inside strings, ends with "}\n". */
static bool json_shape_ok(const char *s)
{
    int depth = 0;
    bool in_str = false;
    size_t n = strlen(s);
    if (n < 3 || s[0] != '{' || s[n - 1] != '\n' || s[n - 2] != '}')
        return false;
    for (size_t i = 0; i + 1 < n; i++) {
        char c = s[i];
        if (in_str) {
            if ((unsigned char)c < 0x20)
                return false;
            if (c == '\\')
                i++;
            else if (c == '"')
                in_str = false;
            continue;
        }
        if (c == '"')
            in_str = true;
        else if (c == '{' || c == '[')
            depth++;
        else if (c == '}' || c == ']')
            if (--depth < 0)
                return false;
    }
    return depth == 0 && !in_str;
}

static void sample_snapshot(tel_snapshot_t *s, const tel_platform_t *p)
{
    memset(s, 0, sizeof *s);
    s->seq = 42;
    s->t_ns = 12345678900LL;
    s->arm_mode = 0;
    s->teleop_age_ms = 2.5;
    s->ctrl_age_ms = 0.4;
    s->nofly_enabled = true;
    s->nofly_r = 0.04;
    s->platform = p;
    s->rx_msgs = 7;
    s->rx_pulses = 1234;
    s->hb_pulses = 1000;
    s->timer_pulses = 200;
    s->deadline_pulses = 3;
    s->ack_pulses = 31;
    s->cmd_pulses = 32;
}

static void test_json_str(void)
{
    char b[64];
    CHECK_EQ_INT(tel_json_str(b, sizeof b, "plain"), 7);
    CHECK(strcmp(b, "\"plain\"") == 0);
    tel_json_str(b, sizeof b, "a\"b\\c\nd\x01\xc3\xa9");
    CHECK(strcmp(b, "\"a\\\"b\\\\c?d???\"") == 0);
    tel_json_str(b, sizeof b, NULL);
    CHECK(strcmp(b, "\"\"") == 0);
    /* truncation: reports the length it needs, always terminated */
    char small[6];
    CHECK_EQ_INT(tel_json_str(small, sizeof small, "abcdefgh"), 10);
    CHECK_EQ_INT((long long)strlen(small), 5);
}

static void test_platform_detect(void)
{
    tel_platform_t p;
    tel_platform_detect(&p, sipc_impl(), false, 60, 4);
    CHECK(p.os[0] != '\0');
    CHECK(p.release[0] != '\0');
    CHECK(strcmp(p.ipc, sipc_impl()) == 0);
    CHECK(!p.rt);
    CHECK_EQ_INT(p.prio, 0); /* no priority claimed without SCHED_FIFO */
    CHECK_EQ_INT(p.timers, 4);
#ifdef __QNXNTO__
    CHECK(strcmp(p.os, "QNX") == 0);
    CHECK(strcmp(sipc_impl(), "qnx-native") == 0);
#else
    CHECK(strcmp(p.os, "Linux") == 0);
    CHECK(strcmp(sipc_impl(), "linux-shim") == 0);
#endif
    tel_platform_detect(&p, "x\"y", true, 60, 4);
    CHECK(strcmp(p.ipc, "x_y") == 0); /* sanitised */
    CHECK(p.rt && p.prio == 60);
}

static void test_state_evidence(void)
{
    tel_platform_t p;
    memset(&p, 0, sizeof p);
    snprintf(p.os, sizeof p.os, "QNX");
    snprintf(p.release, sizeof p.release, "8.0.0");
    snprintf(p.machine, sizeof p.machine, "x86_64");
    snprintf(p.ipc, sizeof p.ipc, "qnx-native");
    p.rt = true;
    p.prio = 60;
    p.timers = 4;
    tel_snapshot_t s;
    sample_snapshot(&s, &p);
    s.dev_kind = SRT_CLIENT_DEV_RESMGR;
    s.dev_age_ms = 120.0;
    char line[TEL_LINE_MAX];
    int n = tel_format_state(&s, 40, 80, 90, 3, line, sizeof line);
    CHECK(n > 0 && n < (int)sizeof line);
    CHECK(json_shape_ok(line));
    CHECK(strstr(line, "\"platform\":{\"os\":\"QNX\",\"release\":\"8.0.0\",\"machine\":\"x86_64\","
                       "\"ipc\":\"qnx-native\",\"sched\":\"SCHED_FIFO\",\"prio\":60,\"timers\":4}") != NULL);
    CHECK(strstr(line, "\"ipc\":{\"msgs\":7,\"pulses\":1234,\"hb_pulses\":1000,\"timer_pulses\":200,"
                       "\"deadline_pulses\":3,\"ack_pulses\":31,\"cmd_pulses\":32}") != NULL);
    CHECK(strstr(line, "\"dev\":{\"kind\":\"resmgr\",\"age_ms\":120.0}") != NULL);
    CHECK(strstr(line, "\"scenario\":null,\"profile\":null") != NULL);
    /* the fields every earlier dashboard reads are still there */
    const char *old[] = {"\"type\":\"state\"", "\"seq\":42", "\"state\":", "\"tip\":", "\"nofly\":",
                         "\"rules\":", "\"thresholds\":", "\"cmd\":", "\"loop_gap_max_ms\":",
                         "\"lat_us\":{\"n\":3,"};
    for (size_t i = 0; i < sizeof old / sizeof old[0]; i++)
        CHECK(strstr(line, old[i]) != NULL);
}

static void test_virt_label(void)
{
    tel_platform_t p;
    memset(&p, 0, sizeof p);
    snprintf(p.os, sizeof p.os, "QNX");
    snprintf(p.release, sizeof p.release, "8.0.0");
    snprintf(p.machine, sizeof p.machine, "x86_64");
    snprintf(p.ipc, sizeof p.ipc, "qnx-native");
    snprintf(p.virt, sizeof p.virt, "emulated QEMU, no KVM");
    tel_snapshot_t s;
    sample_snapshot(&s, &p);
    char line[TEL_LINE_MAX];
    int n = tel_format_state(&s, 1, 80, 90, 3, line, sizeof line);
    CHECK(n > 0 && json_shape_ok(line));
    CHECK(strstr(line, "\"timers\":0,\"virt\":\"emulated QEMU, no KVM\"}") != NULL);
}

static void test_state_unknown_platform(void)
{
    tel_snapshot_t s;
    sample_snapshot(&s, NULL);
    char line[TEL_LINE_MAX];
    int n = tel_format_state(&s, 0, 0, 0, 0, line, sizeof line);
    CHECK(n > 0 && n < (int)sizeof line);
    CHECK(json_shape_ok(line));
    CHECK(strstr(line, "\"platform\":null") != NULL);
    CHECK(strstr(line, "\"dev\":{\"kind\":\"none\",\"age_ms\":-1.0}") != NULL);
}

static void test_state_scenario(void)
{
    tel_snapshot_t s;
    sample_snapshot(&s, NULL);
    s.scn_active = true;
    snprintf(s.scn_id, sizeof s.scn_id, "01-network-stall");
    snprintf(s.scn_title, sizeof s.scn_title, "Network stall");
    snprintf(s.scn_caption, sizeof s.scn_caption, "The \"teleop\" link goes silent");
    s.scn_t0_ns = 2500000000LL;
    snprintf(s.profile, sizeof s.profile, "strict");
    s.bound_us = 10000;
    char line[TEL_LINE_MAX];
    int n = tel_format_state(&s, 0, 0, 0, 0, line, sizeof line);
    CHECK(n > 0 && n < (int)sizeof line);
    CHECK(json_shape_ok(line));
    CHECK(strstr(line, "\"scenario\":{\"id\":\"01-network-stall\",\"title\":\"Network stall\","
                       "\"caption\":\"The \\\"teleop\\\" link goes silent\",\"t0\":2.500000}") != NULL);
    CHECK(strstr(line, "\"profile\":{\"name\":\"strict\",\"ack_bound_us\":10000}") != NULL);
}

static void test_worst_case_fits(void)
{
    /* every string at its maximum, made of characters that need escaping */
    tel_platform_t p;
    memset(&p, 'x', sizeof p);
    p.os[sizeof p.os - 1] = p.release[sizeof p.release - 1] = p.machine[sizeof p.machine - 1] = 0;
    p.ipc[sizeof p.ipc - 1] = 0;
    tel_snapshot_t s;
    sample_snapshot(&s, &p);
    s.rx_msgs = s.rx_pulses = s.hb_pulses = s.timer_pulses = UINT64_MAX;
    s.scn_active = true;
    memset(s.scn_id, '"', sizeof s.scn_id - 1);
    memset(s.scn_title, '\\', sizeof s.scn_title - 1);
    memset(s.scn_caption, '"', sizeof s.scn_caption - 1);
    memset(s.profile, '"', sizeof s.profile - 1);
    for (int i = 0; i < 3; i++)
        s.q[i] = s.qd[i] = -1e9;
    char line[TEL_LINE_MAX];
    int n = tel_format_state(&s, 1e9, 1e9, 1e9, 4096, line, sizeof line);
    CHECK(n > 0 && n < (int)sizeof line);
    CHECK(json_shape_ok(line));
}

static void test_truncation_detected(void)
{
    tel_snapshot_t s;
    sample_snapshot(&s, NULL);
    char big[TEL_LINE_MAX], small[256];
    int full = tel_format_state(&s, 0, 0, 0, 0, big, sizeof big);
    int n = tel_format_state(&s, 0, 0, 0, 0, small, sizeof small);
    CHECK_EQ_INT(n, full); /* same needed length: the caller sees it did not fit */
    CHECK(n >= (int)sizeof small);
    CHECK_EQ_INT((long long)strlen(small), (long long)sizeof small - 1);
}

static void test_mark(void)
{
    tel_mark_t m;
    memset(&m, 0, sizeof m);
    m.id = 3;
    m.t_ns = 1500000000LL;
    m.kind = SRT_NOTE_FAULT;
    snprintf(m.text, sizeof m.text, "stall 300 \"x\"");
    char line[TEL_LINE_MAX];
    int n = tel_format_mark(&m, line, sizeof line);
    CHECK(n > 0 && n < (int)sizeof line);
    CHECK(json_shape_ok(line));
    CHECK(strcmp(line, "{\"type\":\"mark\",\"id\":3,\"t\":1.500000,\"kind\":\"fault\","
                       "\"text\":\"stall 300 \\\"x\\\"\"}\n") == 0);
    m.kind = SRT_NOTE_SCENARIO;
    tel_format_mark(&m, line, sizeof line);
    CHECK(strstr(line, "\"kind\":\"scenario\"") != NULL);
    m.kind = SRT_NOTE_STEP;
    tel_format_mark(&m, line, sizeof line);
    CHECK(strstr(line, "\"kind\":\"step\"") != NULL);
}

static int dump(void)
{
    tel_platform_t p;
    tel_platform_detect(&p, sipc_impl(), false, 60, 4);
    tel_snapshot_t s;
    sample_snapshot(&s, &p);
    char line[TEL_LINE_MAX];
    tel_format_state(&s, 1, 2, 3, 4, line, sizeof line);
    fputs(line, stdout);
    s.platform = NULL;
    s.scn_active = true;
    snprintf(s.scn_id, sizeof s.scn_id, "09-nofly-breach");
    snprintf(s.scn_caption, sizeof s.scn_caption, "quote \" backslash \\ tab \t done");
    snprintf(s.profile, sizeof s.profile, "ci");
    tel_format_state(&s, 1, 2, 3, 4, line, sizeof line);
    fputs(line, stdout);
    tel_mark_t m = {7, 99000000000LL, SRT_NOTE_FAULT, "hog --threads 2 --prio 55"};
    tel_format_mark(&m, line, sizeof line);
    fputs(line, stdout);
    tel_event_t e = {5, 1000000000LL, 990000000LL, 0, 1, 0, 25.0, 1, true, 1, 120.5};
    tel_format_event(&e, line, sizeof line);
    fputs(line, stdout);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "--dump") == 0)
        return dump();
    RUN_TEST(test_json_str);
    RUN_TEST(test_platform_detect);
    RUN_TEST(test_state_evidence);
    RUN_TEST(test_virt_label);
    RUN_TEST(test_state_unknown_platform);
    RUN_TEST(test_state_scenario);
    RUN_TEST(test_worst_case_fits);
    RUN_TEST(test_truncation_detected);
    RUN_TEST(test_mark);
    TEST_MAIN_END("test_tel");
}
