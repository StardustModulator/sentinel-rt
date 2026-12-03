/*
 * sentinelctl: talk to the sentinel over its channel (works on QNX and host).
 *
 *   sentinelctl status                print the status text
 *   sentinelctl state                 print just the state name
 *   sentinelctl estop|reset|hold      operator command (exit 3 if refused)
 *   sentinelctl wait STATE [MS]       wait until the state is STATE (exit 1 on timeout)
 *   sentinelctl mark                  print "ID T_NS": newest event id and the time now
 *   sentinelctl events [SINCE_ID]     print the recent transition events
 *   sentinelctl expect SEQ [options]  assert the transitions after a mark (scenarios/)
 *
 * expect: SEQ is a space-separated list of tokens, matched in order against
 * the events with id > --since (polling until all matched or --within MS):
 *
 *   STATE[:cause][?][@MS|<MS][/noack|/anyack]
 *
 *   STATE     RUN DEGRADED HOLD SAFE_STOP ESTOP (the state entered)
 *   :cause    teleop_stale ctrl_heartbeat joint_limit joint_velocity nofly_zone
 *             arm_no_ack operator none (omitted = any cause)
 *   ?         optional (may be absent)
 *   @MS       a deadline: detected in [MS - 10 - tol, MS + tol] ms after --t0,
 *             and (heartbeat rules) never early: measured silence >= MS
 *   <MS       a bound: detected at most MS + tol ms after --t0
 *   /noack    the arm must NOT have acknowledged (gone, wedged, escalated)
 *   /anyack   do not check the ack
 *   (default) the arm acknowledged the command (or a newer one, superseding
 *             it), with detect -> ack latency <= --tol-ack-us
 *
 * Events between tokens are "noise". Noise is allowed only if it is not
 * latched (to < SAFE_STOP) and its cause is "none" (a recovery) or in the
 * --noise list (plus teleop_stale and ctrl_heartbeat with --allow-noise, the
 * ci profile). Anything else fails. An empty SEQ with --quiet-for MS asserts
 * that nothing but allowed noise happens for MS ms. --final STATE also
 * requires the state to be STATE when done.
 *
 * Exit status: 0 pass, 1 fail, 3 inconclusive (failed while the sentinel's own
 * loop stalled longer than --max-gap-ms: the host, not the logic, missed the
 * deadline; only the ci profile sets it), 2 usage. On success the last line
 * is "cursor ID" (the last event consumed), for chaining expects.
 *
 * Defaults for the tolerances come from the environment set by the profile
 * (scenarios/profiles/NAME.env): SRT_TOL_DETECT_MS, SRT_TOL_ACK_US,
 * SRT_ALLOW_NOISE, SRT_MAX_GAP_MS, SRT_TOL_RTT_MS.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ctl_client.h"
#include "sentinel_core.h"
#include "srt_util.h"

#define MAXTOK 16

typedef struct {
    int state;       /* srt_state_t */
    int cause;       /* srt_rule_t, -2 = any */
    bool optional;
    int bound;       /* 0 none, 1 deadline (@), 2 upper bound (<) */
    double ms;
    int ack;         /* 0 default, 1 noack, 2 anyack */
    char text[64];
} tok_t;

static int parse_state(const char *s, size_t n)
{
    for (int i = 0; i < SRT_ST_COUNT; i++) {
        const char *nm = srt_state_name((srt_state_t)i);
        if (strlen(nm) == n && strncmp(nm, s, n) == 0)
            return i;
    }
    return -1;
}

static int parse_cause(const char *s, size_t n)
{
    if (n == 4 && strncmp(s, "none", 4) == 0)
        return SRT_RULE_NONE;
    for (int i = 0; i < SRT_RULE_COUNT; i++) {
        const char *nm = srt_rule_name((srt_rule_t)i);
        if (strlen(nm) == n && strncmp(nm, s, n) == 0)
            return i;
    }
    return -3;
}

static int parse_token(const char *w, tok_t *t)
{
    memset(t, 0, sizeof *t);
    snprintf(t->text, sizeof t->text, "%s", w);
    t->cause = -2;
    size_t n = strcspn(w, ":?@</");
    if ((t->state = parse_state(w, n)) < 0)
        return -1;
    w += n;
    if (*w == ':') {
        w++;
        n = strcspn(w, "?@</");
        if ((t->cause = parse_cause(w, n)) == -3)
            return -1;
        w += n;
    }
    if (*w == '?') {
        t->optional = true;
        w++;
    }
    if (*w == '@' || *w == '<') {
        t->bound = *w == '@' ? 1 : 2;
        char *end;
        t->ms = strtod(w + 1, &end);
        w = end;
    }
    if (*w == '/') {
        if (strcmp(w, "/noack") == 0)
            t->ack = 1;
        else if (strcmp(w, "/anyack") == 0)
            t->ack = 2;
        else
            return -1;
        w += strlen(w);
    }
    return *w ? -1 : 0;
}

static bool tok_match(const tok_t *t, const srt_event_rec_t *e)
{
    return e->to == t->state && (t->cause == -2 || e->cause == t->cause);
}

static const char *ack_name(int a)
{
    static const char *n[] = {"pending", "ok", "unreachable", "superseded", "timeout", "none"};
    return a >= 0 && a <= SRT_ACK_NONE ? n[a] : "?";
}

static double env_num(const char *name, double def)
{
    const char *v = getenv(name);
    return v && *v ? atof(v) : def;
}

static void print_event(const srt_event_rec_t *e, int64_t t0)
{
    printf("  #%-4u %-9s -> %-9s %-15s %10.4g%-5s cmd=%-4s ack=%-11s", e->id,
           srt_state_name((srt_state_t)e->from), srt_state_name((srt_state_t)e->to),
           srt_rule_name((srt_rule_t)e->cause), e->value, srt_rule_unit((srt_rule_t)e->cause),
           e->cmd_mode >= 0 ? srt_arm_mode_name(e->cmd_mode) : "none", ack_name(e->ack));
    if (e->latency_us >= 0)
        printf(" latency=%.1fus", e->latency_us);
    if (t0 > 0)
        printf(" t=+%.1fms", (double)(e->t_detect_ns - t0) / 1e6);
    printf("\n");
}

static bool noise_ok(const srt_event_rec_t *e, const char *noise, bool allow_noise)
{
    if (e->to >= SRT_ST_SAFE_STOP)
        return false;
    if (e->cause == SRT_RULE_NONE)
        return true;
    if (allow_noise && (e->cause == SRT_RULE_TELEOP_STALE || e->cause == SRT_RULE_CTRL_HEARTBEAT))
        return true;
    if (noise && *noise) {
        const char *nm = srt_rule_name((srt_rule_t)e->cause);
        size_t n = strlen(nm);
        for (const char *p = noise; (p = strstr(p, nm)) != NULL; p += n)
            if ((p == noise || p[-1] == ',') && (p[n] == '\0' || p[n] == ','))
                return true;
    }
    return false;
}

static const char *opt(int argc, char **argv, const char *name, const char *def)
{
    for (int i = 0; i + 1 < argc; i++)
        if (strcmp(argv[i], name) == 0)
            return argv[i + 1];
    return def;
}

static int cmd_expect(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: sentinelctl expect SEQ --since ID --t0 NS [--within MS] "
                        "[--noise c1,c2] [--allow-noise] [--quiet-for MS] [--final STATE] "
                        "[--tol-detect MS] [--tol-ack-us US] [--max-gap-ms MS]\n");
        return 2;
    }
    tok_t tok[MAXTOK];
    int ntok = 0;
    char seq[512];
    snprintf(seq, sizeof seq, "%s", argv[2]);
    for (char *save = NULL, *w = strtok_r(seq, " ", &save); w; w = strtok_r(NULL, " ", &save)) {
        if (ntok >= MAXTOK || parse_token(w, &tok[ntok]) != 0) {
            fprintf(stderr, "sentinelctl: bad token '%s'\n", w);
            return 2;
        }
        ntok++;
    }
    uint32_t since = (uint32_t)strtoul(opt(argc, argv, "--since", "0"), NULL, 10);
    int64_t t0 = strtoll(opt(argc, argv, "--t0", "0"), NULL, 10);
    int within = atoi(opt(argc, argv, "--within", "5000"));
    int quiet_for = atoi(opt(argc, argv, "--quiet-for", "0"));
    const char *noise = opt(argc, argv, "--noise", "");
    const char *final = opt(argc, argv, "--final", NULL);
    double tol_detect = atof(opt(argc, argv, "--tol-detect", "-1"));
    double tol_ack = atof(opt(argc, argv, "--tol-ack-us", "-1"));
    double max_gap = atof(opt(argc, argv, "--max-gap-ms", "-1"));
    double tol_rtt = env_num("SRT_TOL_RTT_MS", 50);
    if (tol_detect < 0)
        tol_detect = env_num("SRT_TOL_DETECT_MS", 15);
    if (tol_ack < 0)
        tol_ack = env_num("SRT_TOL_ACK_US", 5000);
    if (max_gap < 0)
        max_gap = env_num("SRT_MAX_GAP_MS", 0);
    bool allow_noise = env_num("SRT_ALLOW_NOISE", 0) != 0;
    for (int i = 3; i < argc; i++)
        if (strcmp(argv[i], "--allow-noise") == 0)
            allow_noise = true;
    int final_state = final ? parse_state(final, strlen(final)) : -1;
    if (final && final_state < 0) {
        fprintf(stderr, "sentinelctl: bad --final '%s'\n", final);
        return 2;
    }

    int64_t start = srt_now_ns();
    int window = ntok ? (within > quiet_for ? within : quiet_for) : quiet_for;
    int64_t end = start + (int64_t)window * SRT_NS_PER_MS;
    int64_t quiet_end = start + (int64_t)quiet_for * SRT_NS_PER_MS;
    uint32_t cursor = since;
    int k = 0, nmatched = 0;
    srt_event_rec_t matched[MAXTOK];
    int matched_tok[MAXTOK];
    char why[256] = "";
    double worst_rtt = 0, gap_ms = 0;
    int state = -1, unreachable = 0;
    bool failed = false;

    for (;;) {
        srt_events_reply_t r;
        int64_t q0 = srt_now_ns();
        int rc = ctl_events(cursor, t0 > 0 ? t0 : start, &r, 1000);
        double rtt = (double)(srt_now_ns() - q0) / 1e6;
        if (rc != 0) {
            if (++unreachable > 20) {
                snprintf(why, sizeof why, "sentinel unreachable: %s", strerror(-rc));
                failed = true;
                break;
            }
            srt_sleep_ms(10);
            continue;
        }
        if (rtt > worst_rtt)
            worst_rtt = rtt;
        gap_ms = (double)r.loop_gap_max_ns / 1e6;
        state = r.state;
        bool pending = false;
        for (uint32_t i = 0; i < r.n && !failed; i++) {
            const srt_event_rec_t *e = &r.ev[i];
            if (e->ack == SRT_ACK_PENDING && k < ntok) {
                pending = true; /* outcome not known yet: look again */
                break;
            }
            cursor = e->id;
            /* skip optional tokens that this event does not match but a later one does */
            int j = k;
            while (j < ntok && !tok_match(&tok[j], e) && tok[j].optional)
                j++;
            if (j < ntok && tok_match(&tok[j], e)) {
                k = j;
                matched[nmatched] = *e;
                matched_tok[nmatched++] = k;
                k++;
                continue;
            }
            if (noise_ok(e, noise, allow_noise))
                continue;
            snprintf(why, sizeof why, "unexpected transition #%u %s -> %s (cause %s)%s%s", e->id,
                     srt_state_name((srt_state_t)e->from), srt_state_name((srt_state_t)e->to),
                     srt_rule_name((srt_rule_t)e->cause), k < ntok ? ", waiting for " : "",
                     k < ntok ? tok[k].text : "");
            failed = true;
        }
        if (failed)
            break;
        /* trailing optional tokens may stay unmatched */
        while (k < ntok && tok[k].optional && !pending && r.n == 0 && srt_now_ns() >= end)
            k++;
        int64_t now = srt_now_ns();
        bool seq_done = k >= ntok;
        bool quiet_done = now >= quiet_end;
        bool final_ok = final_state < 0 || state == final_state;
        if (seq_done && quiet_done && final_ok && !pending && r.n < SRT_EVENTS_MAX)
            break;
        if (now >= end && (!seq_done || !final_ok || pending)) {
            if (!seq_done)
                snprintf(why, sizeof why, "timed out after %d ms waiting for %s (state %s)",
                         window, tok[k].text,
                         srt_state_name((srt_state_t)state));
            else if (pending)
                snprintf(why, sizeof why, "command ack still pending after %d ms", within);
            else
                snprintf(why, sizeof why, "state is %s, expected %s",
                         srt_state_name((srt_state_t)state), final);
            failed = true;
            break;
        }
        if (now >= end && seq_done && final_ok && !pending)
            break;
        srt_sleep_ms(5);
    }

    /* timing and ack checks on what matched */
    for (int m = 0; m < nmatched && !failed; m++) {
        const tok_t *t = &tok[matched_tok[m]];
        const srt_event_rec_t *e = &matched[m];
        double at = t0 > 0 ? (double)(e->t_detect_ns - t0) / 1e6 : 0;
        /* never early: a heartbeat rule's value is the silence measured at
         * detection, which must have reached the deadline */
        if (t->bound == 1 &&
            (e->cause == SRT_RULE_TELEOP_STALE || e->cause == SRT_RULE_CTRL_HEARTBEAT) &&
            e->value < t->ms - 0.05) {
            snprintf(why, sizeof why, "%s fired early: silence was %.2f ms < %.0f ms", t->text,
                     e->value, t->ms);
            failed = true;
            break;
        }
        if (t->bound && t0 > 0) {
            /* lower bound relative to the mark: the source may have gone
             * quiet a little before the injection (one period, or longer if
             * it was itself starved), hence the tolerance on this side too */
            double lo = t->bound == 1 ? t->ms - 10 - tol_detect : -1e18, hi = t->ms + tol_detect;
            if (at < lo || at > hi) {
                snprintf(why, sizeof why, "%s detected at +%.1f ms, outside [%.0f, %.0f] ms", t->text,
                         at, lo < -1e17 ? 0 : lo, hi);
                failed = true;
                break;
            }
        }
        bool acked = e->ack == SRT_ACK_OK || e->ack == SRT_ACK_SUPERSEDED;
        if (t->ack == 0 && !acked) {
            snprintf(why, sizeof why, "%s: arm did not acknowledge (ack=%s)", t->text, ack_name(e->ack));
            failed = true;
        } else if (t->ack == 0 && e->ack == SRT_ACK_OK && e->latency_us > tol_ack) {
            snprintf(why, sizeof why, "%s: ack latency %.1f us > %.0f us", t->text, e->latency_us, tol_ack);
            failed = true;
        } else if (t->ack == 1 && e->ack == SRT_ACK_OK) {
            snprintf(why, sizeof why, "%s: expected no ack, but the arm acknowledged", t->text);
            failed = true;
        }
    }
    if (!failed && worst_rtt > tol_rtt) {
        snprintf(why, sizeof why, "sentinel slow to answer: worst query round trip %.1f ms > %.0f ms",
                 worst_rtt, tol_rtt);
        failed = true;
    }

    for (int m = 0; m < nmatched; m++) {
        printf("%s %-28s", "  ok", tok[matched_tok[m]].text);
        print_event(&matched[m], t0);
    }
    if (failed) {
        bool stalled = max_gap > 0 && gap_ms > max_gap;
        printf("  %s: %s\n", stalled ? "INCONCLUSIVE" : "FAIL", why);
        if (stalled)
            printf("  (the sentinel's own loop stalled %.1f ms > %.0f ms: host not scheduling it)\n",
                   gap_ms, max_gap);
        return stalled ? 3 : 1;
    }
    if (gap_ms > 0)
        printf("  note: sentinel loop gap %.1f ms during this check\n", gap_ms);
    printf("cursor %u\n", cursor);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: sentinelctl status|state|estop|reset|hold|wait STATE [MS]|mark|"
                        "events [ID]|expect SEQ ...\n"
                        "       sentinelctl scenario ID TITLE [CAPTION] [--profile NAME] "
                        "[--bound-us N] | scenario --end | step CAPTION\n");
        return 2;
    }
    if (strcmp(argv[1], "scenario") == 0 || strcmp(argv[1], "step") == 0) {
        /* annotations for the telemetry / dashboard (informational only) */
        srt_note_msg_t m;
        memset(&m, 0, sizeof m);
        const char *pos[3] = {NULL, NULL, NULL};
        int npos = 0;
        bool end = false;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--end") == 0)
                end = true;
            else if (strcmp(argv[i], "--profile") == 0 && i + 1 < argc)
                snprintf(m.profile, sizeof m.profile, "%s", argv[++i]);
            else if (strcmp(argv[i], "--bound-us") == 0 && i + 1 < argc)
                m.bound_us = atoi(argv[++i]);
            else if (npos < 3)
                pos[npos++] = argv[i];
        }
        if (strcmp(argv[1], "step") == 0) {
            if (npos < 1) {
                fprintf(stderr, "usage: sentinelctl step CAPTION\n");
                return 2;
            }
            m.kind = SRT_NOTE_STEP;
            snprintf(m.text, sizeof m.text, "%s", pos[0]);
        } else {
            if (!end && npos < 2) {
                fprintf(stderr, "usage: sentinelctl scenario ID TITLE [CAPTION] [--profile NAME] "
                                "[--bound-us N] | scenario --end\n");
                return 2;
            }
            m.kind = SRT_NOTE_SCENARIO;
            if (!end) {
                snprintf(m.id, sizeof m.id, "%s", pos[0]);
                snprintf(m.title, sizeof m.title, "%s", pos[1]);
                snprintf(m.text, sizeof m.text, "%s", npos > 2 ? pos[2] : "");
            }
        }
        int rc = ctl_note(&m, 500);
        if (rc != 0) {
            fprintf(stderr, "sentinelctl: sentinel unreachable: %s\n", strerror(-rc));
            return 1;
        }
        return 0;
    }
    srt_status_reply_t r;
    if (strcmp(argv[1], "wait") == 0 && argc >= 3) {
        int ms = argc >= 4 ? atoi(argv[3]) : 5000;
        int64_t t0 = srt_now_ns(), end = t0 + (int64_t)ms * SRT_NS_PER_MS;
        const char *last = "unreachable";
        do {
            if (ctl_request(SRT_CMD_NONE, &r, 200) == 0) {
                last = srt_state_name((srt_state_t)r.state);
                if (strcmp(last, argv[2]) == 0) {
                    printf("%s after %.0f ms\n", last, (double)(srt_now_ns() - t0) / 1e6);
                    return 0;
                }
            }
            srt_sleep_ms(5);
        } while (srt_now_ns() < end);
        fprintf(stderr, "sentinelctl: timed out after %d ms waiting for %s (state %s)\n", ms,
                argv[2], last);
        return 1;
    }
    if (strcmp(argv[1], "mark") == 0 || strcmp(argv[1], "events") == 0) {
        srt_events_reply_t ev;
        uint32_t since = strcmp(argv[1], "mark") == 0 ? 0xffffffffu
                         : argc >= 3                  ? (uint32_t)strtoul(argv[2], NULL, 10)
                                                      : 0;
        int rc = ctl_events(since, 0, &ev, 1000);
        if (rc != 0) {
            fprintf(stderr, "sentinelctl: sentinel unreachable: %s\n", strerror(-rc));
            return 1;
        }
        if (strcmp(argv[1], "mark") == 0) {
            printf("%u %lld\n", ev.last_id, (long long)srt_now_ns());
            return 0;
        }
        for (uint32_t i = 0; i < ev.n; i++)
            print_event(&ev.ev[i], 0);
        return 0;
    }
    if (strcmp(argv[1], "expect") == 0)
        return cmd_expect(argc, argv);
    int cmd = strcmp(argv[1], "state") == 0 ? SRT_CMD_NONE : ctl_parse(argv[1]);
    if (cmd < 0) {
        fprintf(stderr, "sentinelctl: unknown command '%s'\n", argv[1]);
        return 2;
    }
    int rc = ctl_request((srt_cmd_t)cmd, &r, 1000);
    if (rc != 0) {
        fprintf(stderr, "sentinelctl: sentinel unreachable: %s\n", strerror(-rc));
        return 1;
    }
    if (strcmp(argv[1], "state") == 0) {
        printf("%s\n", srt_state_name((srt_state_t)r.state));
        return 0;
    }
    fputs(r.text, stdout);
    if (r.result == -EBUSY) {
        fprintf(stderr, "sentinelctl: RESET refused: a stop-level condition is still active\n");
        return 3;
    }
    return 0;
}
