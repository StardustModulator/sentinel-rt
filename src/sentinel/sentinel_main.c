/*
 * sentinel: the safety supervisor process.
 *
 * One receive loop at the highest priority in the system. Everything that can
 * make it act arrives on its channel:
 *
 *   pulse HB_TELEOP / HB_ARM  heartbeat -> re-arm that source's deadline timer
 *   pulse DEADLINE(src)       a deadline timer expired -> evaluate now
 *   pulse TICK                periodic: hysteresis recovery, telemetry, resync
 *   msg JOINT_STATE           evaluate geometric rules immediately
 *   msg CTRL / STATUS         operator commands (resmgr, sentinelctl)
 *
 * On every state transition it commands the arm (MsgSend, bounded by a
 * timeout) and records detection -> acknowledged latency for the event.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "arm_model.h"
#include "sentinel_core.h"
#include "sentinel_ipc.h"
#include "srt_types.h"
#include "srt_util.h"
#include "telemetry.h"

#define WHO "sentinel"
#define LAT_KEEP 512

typedef struct {
    srt_cfg_t cfg;
    srt_sm_t sm;
    sipc_chan_t *ch;
    sipc_timer_t *deadline[SRT_SRC_COUNT];
    sipc_timer_t *tick;
    int64_t tick_ns;

    bool seen[SRT_SRC_COUNT];
    int64_t last[SRT_SRC_COUNT];
    srt_joint_state_msg_t js;
    bool js_valid;

    sipc_conn_t *arm;
    int64_t arm_retry_ns;
    int64_t cmd_timeout_ns;
    uint32_t cmd_seq;
    int commanded; /* srt_arm_mode_t last acknowledged, -1 none */
    int64_t last_cmd_ns;
    int last_cmd_rc;

    srt_rule_result_t res[SRT_RULE_COUNT];
    srt_rule_t state_cause;
    uint32_t nevents;
    tel_event_t last_event;
    double lat[LAT_KEEP];
    uint32_t nlat;

    tel_t *tel;
    uint64_t snap_seq;
    int64_t t_start;
} sentinel_t;

static volatile int g_stop;

/* ------------------------------------------------------------------ */

static void evaluate_rules(sentinel_t *s, int64_t now)
{
    srt_inputs_t in;
    memset(&in, 0, sizeof in);
    in.now_ns = now;
    in.teleop_seen = s->seen[SRT_SRC_TELEOP];
    in.teleop_last_ns = s->last[SRT_SRC_TELEOP];
    in.ctrl_seen = s->seen[SRT_SRC_CTRL];
    in.ctrl_last_ns = s->last[SRT_SRC_CTRL];
    in.js_valid = s->js_valid;
    memcpy(in.q, s->js.q, sizeof in.q);
    memcpy(in.qd, s->js.qd, sizeof in.qd);
    in.in_grace = srt_sm_in_grace(&s->sm, now);
    srt_rules_eval(&s->cfg, &in, s->res);
}

/* Command the arm; returns true when armsim acknowledged. */
static bool command_arm(sentinel_t *s, srt_arm_mode_t mode, int64_t now)
{
    if (!s->arm) {
        s->last_cmd_ns = now;
        if (now < s->arm_retry_ns) { /* back-off window: don't extend it */
            s->last_cmd_rc = -EAGAIN;
            return false;
        }
        int crc = sipc_connect(SRT_NAME_ARMSIM, &s->arm);
        if (crc != 0) {
            s->arm = NULL;
            s->last_cmd_rc = crc;
            s->arm_retry_ns = now + 20 * SRT_NS_PER_MS;
            return false;
        }
    }
    srt_arm_cmd_msg_t m;
    memset(&m, 0, sizeof m);
    m.hdr.type = SRT_MSG_ARM_CMD;
    m.seq = ++s->cmd_seq;
    m.mode = mode;
    m.t_sent_ns = now;
    srt_arm_cmd_reply_t r;
    int rc = sipc_send(s->arm, &m, sizeof m, &r, sizeof r, s->cmd_timeout_ns);
    s->last_cmd_ns = now;
    s->last_cmd_rc = rc;
    if (rc < 0) {
        if (rc != -ETIMEDOUT) {
            sipc_disconnect(s->arm);
            s->arm = NULL;
            s->arm_retry_ns = now + 20 * SRT_NS_PER_MS;
        }
        s->commanded = -1;
        return false;
    }
    s->commanded = mode;
    return true;
}

static void on_transition(sentinel_t *s, const srt_transition_t *tr, int64_t t_detect)
{
    srt_arm_mode_t mode = srt_state_arm_mode(tr->to);
    bool ack = command_arm(s, mode, t_detect);
    int64_t t_ack = srt_now_ns();

    tel_event_t e;
    memset(&e, 0, sizeof e);
    e.id = ++s->nevents;
    e.t_detect_ns = t_detect;
    e.t_deadline_ns = tr->deadline_ns;
    e.from = tr->from;
    e.to = tr->to;
    e.cause = tr->cause;
    e.value = tr->value;
    e.cmd_mode = mode;
    e.ack = ack;
    e.latency_us = ack ? (double)(t_ack - t_detect) / 1e3 : -1.0;
    s->state_cause = tr->cause;
    s->last_event = e;
    if (ack)
        s->lat[s->nlat++ % LAT_KEEP] = e.latency_us;
    if (s->tel)
        tel_publish_event(s->tel, &e);

    char late[48] = "";
    if (e.t_deadline_ns > 0)
        snprintf(late, sizeof late, " timer_late=%.1fus", (double)(t_detect - e.t_deadline_ns) / 1e3);
    if (ack)
        srt_log(WHO, "%s -> %s  cause=%s value=%.4g%s  cmd=%s ack in %.1fus%s",
                srt_state_name(tr->from), srt_state_name(tr->to), srt_rule_name(tr->cause),
                tr->value, srt_rule_unit(tr->cause), srt_arm_mode_name(mode), e.latency_us, late);
    else
        srt_log(WHO, "%s -> %s  cause=%s value=%.4g%s  cmd=%s NOT ACKED (%s)%s%s",
                srt_state_name(tr->from), srt_state_name(tr->to), srt_rule_name(tr->cause),
                tr->value, srt_rule_unit(tr->cause), srt_arm_mode_name(mode),
                strerror(-s->last_cmd_rc), late, mode == SRT_ARM_STOP ? " -> brake line asserted (simulated)" : "");
}

static void evaluate(sentinel_t *s, int64_t now)
{
    evaluate_rules(s, now);
    srt_transition_t tr = srt_sm_step(&s->sm, &s->cfg, s->res, now);
    if (tr.changed)
        on_transition(s, &tr, now);
}

static void arm_deadline(sentinel_t *s, srt_source_t src, int64_t now)
{
    if (!s->seen[src])
        return;
    int64_t d = srt_next_deadline(&s->cfg, src, s->last[src], now);
    sipc_timer_arm_abs(s->deadline[src], d, 0); /* d == 0 disarms */
}

static void on_heartbeat(sentinel_t *s, srt_source_t src, int64_t now)
{
    s->seen[src] = true;
    s->last[src] = now;
    arm_deadline(s, src, now);
}

/* ------------------------------------------------------------------ */

static void lat_stats(sentinel_t *s, double *p50, double *p99, double *mx, uint32_t *n)
{
    static double tmp[LAT_KEEP];
    *n = s->nlat < LAT_KEEP ? s->nlat : LAT_KEEP;
    memcpy(tmp, s->lat, *n * sizeof(double));
    *p50 = srt_quantile(tmp, *n, 0.5);
    *p99 = srt_quantile(tmp, *n, 0.99);
    *mx = *n ? tmp[*n - 1] : 0;
}

static double age_ms(sentinel_t *s, srt_source_t src, int64_t now)
{
    return s->seen[src] ? (double)(now - s->last[src]) / 1e6 : -1.0;
}

static void build_snapshot(sentinel_t *s, int64_t now, tel_snapshot_t *o)
{
    memset(o, 0, sizeof *o);
    o->seq = ++s->snap_seq;
    o->t_ns = now;
    o->state = s->sm.state;
    srt_rule_t dc;
    o->demand = srt_demand(s->res, &dc);
    o->latched = s->sm.latched;
    o->cause = s->state_cause;
    memcpy(o->q, s->js_valid ? s->js.q : ARM_HOME, sizeof o->q);
    memcpy(o->qd, s->js.qd, sizeof o->qd);
    arm_fk(o->q, &o->pts);
    o->arm_mode = s->js_valid ? s->js.arm_mode : -1;
    o->teleop_age_ms = age_ms(s, SRT_SRC_TELEOP, now);
    o->ctrl_age_ms = age_ms(s, SRT_SRC_CTRL, now);
    for (int i = 0; i < SRT_RULE_COUNT; i++)
        o->rule_level[i] = s->res[i].level;
    if (s->sm.manual_hold)
        o->rule_level[SRT_RULE_OPERATOR] = SRT_ST_HOLD;
    if (s->sm.latched_cause == SRT_RULE_OPERATOR)
        o->rule_level[SRT_RULE_OPERATOR] = s->sm.latched;
    o->nofly_enabled = s->cfg.nofly_enabled;
    memcpy(o->nofly_c, s->cfg.nofly_c, sizeof o->nofly_c);
    o->nofly_r = s->cfg.nofly_r;
    o->nofly_hold = s->cfg.nofly_hold_margin;
    o->nofly_warn = s->cfg.nofly_warn_margin;
    o->nofly_clearance = srt_nofly_clearance(&s->cfg, o->q);
    memcpy(o->q_min, s->cfg.q_min, sizeof o->q_min);
    memcpy(o->q_max, s->cfg.q_max, sizeof o->q_max);
    o->overruns = s->js.overruns;
    o->jitter_max_us = (double)s->js.jitter_max_ns / 1e3;
    o->ticks = s->js.ticks;
    o->events = s->nevents;
}

static void build_status(sentinel_t *s, int64_t now, srt_status_reply_t *r)
{
    memset(r, 0, sizeof *r);
    srt_rule_t dc;
    r->state = s->sm.state;
    r->demand = srt_demand(s->res, &dc);
    r->latched = s->sm.latched;
    r->events = s->nevents;
    arm_points_t p;
    arm_fk(s->js.q, &p);
    double p50, p99, mx;
    uint32_t n;
    lat_stats(s, &p50, &p99, &mx, &n);
    const tel_event_t *e = &s->last_event;
    char last[160] = "none";
    if (s->nevents)
        snprintf(last, sizeof last, "#%u %s->%s cause=%s value=%.4g%s latency_us=%.1f", e->id,
                 srt_state_name((srt_state_t)e->from), srt_state_name((srt_state_t)e->to),
                 srt_rule_name((srt_rule_t)e->cause), e->value,
                 srt_rule_unit((srt_rule_t)e->cause), e->latency_us);
    snprintf(r->text, sizeof r->text,
             "state: %s\n"
             "cause: %s\n"
             "demand: %s (%s)\n"
             "latched: %s (%s)\n"
             "manual_hold: %s\n"
             "reset_grace: %s\n"
             "uptime_s: %.1f\n"
             "teleop_age_ms: %.2f\n"
             "ctrl_age_ms: %.2f\n"
             "arm_mode: %s (commanded %s)\n"
             "q_rad: %.3f %.3f %.3f\n"
             "tip_m: %.3f %.3f %.3f\n"
             "nofly_clearance_m: %.4f\n"
             "arm_overruns: %u\n"
             "arm_jitter_max_us: %.1f\n"
             "events: %u\n"
             "last_event: %s\n"
             "reaction_latency_us: n=%u p50=%.1f p99=%.1f max=%.1f\n",
             srt_state_name(s->sm.state), srt_rule_name(s->state_cause),
             srt_state_name((srt_state_t)r->demand), srt_rule_name(dc),
             srt_state_name(s->sm.latched), srt_rule_name(s->sm.latched_cause),
             s->sm.manual_hold ? "yes" : "no", srt_sm_in_grace(&s->sm, now) ? "active" : "no",
             (double)(now - s->t_start) / 1e9, age_ms(s, SRT_SRC_TELEOP, now),
             age_ms(s, SRT_SRC_CTRL, now), s->js_valid ? srt_arm_mode_name(s->js.arm_mode) : "UNKNOWN",
             s->commanded >= 0 ? srt_arm_mode_name(s->commanded) : "none", s->js.q[0], s->js.q[1],
             s->js.q[2], p.tip[0], p.tip[1], p.tip[2], srt_nofly_clearance(&s->cfg, s->js.q),
             s->js.overruns, (double)s->js.jitter_max_ns / 1e3, s->nevents, last, n, p50, p99, mx);
}

static void on_tick(sentinel_t *s, int64_t now)
{
    evaluate(s, now);
    /* resync: armsim restarted or drifted from what we commanded */
    srt_arm_mode_t want = srt_state_arm_mode(s->sm.state);
    bool mismatch = s->commanded != (int)want ||
                    (s->js_valid && s->js.arm_mode != (int32_t)want &&
                     now - s->js.t_ns < 20 * SRT_NS_PER_MS);
    if (mismatch && now - s->last_cmd_ns > 50 * SRT_NS_PER_MS && s->seen[SRT_SRC_CTRL])
        command_arm(s, want, now);
    if (s->tel) {
        static int64_t next_pub;
        if (now >= next_pub) {
            tel_snapshot_t snap;
            build_snapshot(s, now, &snap);
            tel_publish_state(s->tel, &snap);
            next_pub = now + 20 * SRT_NS_PER_MS;
        }
    }
}

static void on_message(sentinel_t *s, const void *buf, const sipc_msginfo_t *info, int64_t now)
{
    const srt_hdr_t *h = buf;
    switch (h->type) {
    case SRT_MSG_JOINT_STATE: {
        memcpy(&s->js, buf, sizeof s->js);
        s->js_valid = true;
        sipc_reply(s->ch, info->rcvid, 0, NULL, 0);
        evaluate(s, now);
        break;
    }
    case SRT_MSG_CTRL: {
        const srt_ctrl_msg_t *m = buf;
        evaluate_rules(s, now);
        int err = 0;
        srt_transition_t tr = srt_sm_command(&s->sm, &s->cfg, (srt_cmd_t)m->cmd, s->res, now, &err);
        if (tr.changed)
            on_transition(s, &tr, now);
        if (m->cmd == SRT_CMD_RESET)
            srt_log(WHO, "operator RESET %s", err ? "refused: a stop-level condition is still active"
                                                    : "accepted");
        static srt_status_reply_t r;
        build_status(s, srt_now_ns(), &r);
        r.result = err;
        sipc_reply(s->ch, info->rcvid, 0, &r, sizeof r);
        break;
    }
    case SRT_MSG_STATUS: {
        static srt_status_reply_t r;
        build_status(s, now, &r);
        sipc_reply(s->ch, info->rcvid, 0, &r, sizeof r);
        break;
    }
    default:
        sipc_reply(s->ch, info->rcvid, -ENOSYS, NULL, 0);
    }
}

/* ------------------------------------------------------------------ */

static void usage(void)
{
    fprintf(stderr,
            "usage: sentinel [options]\n"
            "  --telemetry HOST:PORT   UDP JSON telemetry (repeatable, default 127.0.0.1:47000;\n"
            "                          'none' disables)\n"
            "  --events-csv PATH       append every event to a CSV file\n"
            "  --prio N                SCHED_FIFO priority (default 60)\n"
            "  --tick-ms N             supervisor tick (default 5)\n"
            "  --teleop-warn-ms/--teleop-hold-ms/--teleop-stop-ms N   (25/50/1000)\n"
            "  --ctrl-warn-ms/--ctrl-stop-ms N                         (5/25)\n"
            "  --degraded-recover-ms/--hold-recover-ms/--reset-grace-ms N (100/250/1500)\n"
            "  --cmd-timeout-us N      arm command send+reply timeout (default 2000)\n"
            "  --nofly X,Y,Z,R         no-fly sphere (default 0.45,0,0.10,0.04)\n"
            "  --no-nofly              disable the no-fly rule\n"
            "  --duration-s N          exit after N seconds (tests)\n"
            "  --quiet                 no log lines\n");
}

int main(int argc, char **argv)
{
    static sentinel_t S;
    sentinel_t *s = &S;
    srt_cfg_default(&s->cfg);
    s->commanded = -1;
    s->state_cause = SRT_RULE_NONE;
    s->cmd_timeout_ns = 2000 * SRT_NS_PER_US;
    const char *dests[TEL_MAX_DEST];
    int ndest = 0;
    bool no_tel = false;
    const char *csv = NULL;
    int prio = 60, tick_ms = 5;
    double duration_s = 0;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
#define OPT(name) (strcmp(a, name) == 0 && v && (++i, 1))
#define MSOPT(name, field)                                \
    if (OPT(name)) {                                      \
        s->cfg.field = (int64_t)atoi(v) * SRT_NS_PER_MS; \
        continue;                                         \
    }
        if (OPT("--telemetry")) {
            if (strcmp(v, "none") == 0)
                no_tel = true;
            else if (ndest < TEL_MAX_DEST)
                dests[ndest++] = v;
            continue;
        }
        if (OPT("--events-csv")) {
            csv = v;
            continue;
        }
        if (OPT("--prio")) {
            prio = atoi(v);
            continue;
        }
        if (OPT("--tick-ms")) {
            tick_ms = atoi(v) > 0 ? atoi(v) : 5;
            continue;
        }
        MSOPT("--teleop-warn-ms", teleop_warn_ns)
        MSOPT("--teleop-hold-ms", teleop_hold_ns)
        MSOPT("--teleop-stop-ms", teleop_stop_ns)
        MSOPT("--ctrl-warn-ms", ctrl_warn_ns)
        MSOPT("--ctrl-stop-ms", ctrl_stop_ns)
        MSOPT("--degraded-recover-ms", degraded_recover_ns)
        MSOPT("--hold-recover-ms", hold_recover_ns)
        MSOPT("--reset-grace-ms", reset_grace_ns)
        if (OPT("--cmd-timeout-us")) {
            s->cmd_timeout_ns = (int64_t)atoi(v) * SRT_NS_PER_US;
            continue;
        }
        if (OPT("--nofly")) {
            double x, y, z, r;
            if (sscanf(v, "%lf,%lf,%lf,%lf", &x, &y, &z, &r) == 4) {
                s->cfg.nofly_c[0] = x;
                s->cfg.nofly_c[1] = y;
                s->cfg.nofly_c[2] = z;
                s->cfg.nofly_r = r;
            }
            continue;
        }
        if (OPT("--duration-s")) {
            duration_s = atof(v);
            continue;
        }
        if (strcmp(a, "--no-nofly") == 0) {
            s->cfg.nofly_enabled = false;
            continue;
        }
        if (strcmp(a, "--quiet") == 0) {
            srt_log_quiet = 1;
            continue;
        }
        usage();
        return strcmp(a, "--help") == 0 ? 0 : 2;
#undef OPT
#undef MSOPT
    }
    if (ndest == 0 && !no_tel)
        dests[ndest++] = "127.0.0.1:47000";

    srt_install_stop_handler(&g_stop);
    srt_rt_self(prio, WHO);

    int rc = sipc_chan_create_wait(SRT_NAME_SENTINEL, 2000, &s->ch);
    if (rc != 0) {
        srt_log(WHO, "cannot create channel '%s': %s", SRT_NAME_SENTINEL, strerror(-rc));
        return 1;
    }
    for (int i = 0; i < SRT_SRC_COUNT; i++)
        if (sipc_timer_create(s->ch, SRT_PULSE_DEADLINE, i, &s->deadline[i]) != 0) {
            srt_log(WHO, "timer_create failed");
            return 1;
        }
    s->tick_ns = (int64_t)tick_ms * SRT_NS_PER_MS;
    sipc_timer_create(s->ch, SRT_PULSE_TICK, 0, &s->tick);
    s->t_start = srt_now_ns();
    sipc_timer_arm_abs(s->tick, s->t_start + s->tick_ns, s->tick_ns);

    if (!no_tel && tel_start(&s->tel, dests, ndest, csv, prio > 20 ? 10 : 0, 20) != 0)
        srt_log(WHO, "telemetry disabled (start failed)");
    srt_pidfile_write("sentinel");
    srt_sm_init(&s->sm, SRT_ST_HOLD, s->t_start);
    evaluate_rules(s, s->t_start);
    srt_log(WHO, "up: state HOLD until teleop and controller heartbeats arrive (ns=%s)", srt_ns());

    int64_t end = duration_s > 0 ? s->t_start + (int64_t)(duration_s * 1e9) : 0;
    union {
        srt_hdr_t hdr;
        unsigned char raw[SRT_MAX_MSG];
    } buf;
    while (!g_stop) {
        sipc_msginfo_t info;
        rc = sipc_receive(s->ch, &buf, sizeof buf, &info, 200 * SRT_NS_PER_MS);
        int64_t now = srt_now_ns();
        if (end && now >= end)
            break;
        if (rc != 0)
            continue; /* -ETIMEDOUT / -EINTR */
        if (!info.is_pulse) {
            on_message(s, &buf, &info, now);
            continue;
        }
        switch (info.code) {
        case SRT_PULSE_HB_TELEOP:
            on_heartbeat(s, SRT_SRC_TELEOP, now);
            break;
        case SRT_PULSE_HB_ARM:
            on_heartbeat(s, SRT_SRC_CTRL, now);
            break;
        case SRT_PULSE_DEADLINE:
            evaluate(s, now);
            if (info.value >= 0 && info.value < SRT_SRC_COUNT)
                arm_deadline(s, (srt_source_t)info.value, now);
            break;
        case SRT_PULSE_TICK:
            on_tick(s, now);
            break;
        default:
            break;
        }
    }

    srt_log(WHO, "exiting (%u events)", s->nevents);
    tel_stop(s->tel);
    for (int i = 0; i < SRT_SRC_COUNT; i++)
        sipc_timer_destroy(s->deadline[i]);
    sipc_timer_destroy(s->tick);
    sipc_chan_destroy(s->ch);
    if (s->arm)
        sipc_disconnect(s->arm);
    srt_pidfile_remove("sentinel");
    return 0;
}
