/*
 * sentinel: the safety supervisor process.
 *
 * One receive loop at the highest priority in the system. Everything that can
 * make it act arrives on its channel:
 *
 *   pulse HB_TELEOP / HB_ARM  heartbeat -> re-arm that source's deadline timer
 *   pulse DEADLINE(src)       a deadline timer expired -> evaluate now
 *   pulse TICK                periodic: hysteresis recovery, keepalive, telemetry
 *   pulse ARM_ACK             armsim's control loop applied command #seq
 *   pulse ACK_DEADLINE        a command was not acknowledged in time -> escalate
 *   msg JOINT_STATE           evaluate geometric rules immediately
 *   msg CTRL / STATUS / EVENTS operator commands and queries (resmgr, sentinelctl)
 *
 * The command path never blocks. Arm commands are pulses (MsgSendPulse never
 * blocks the sender), sent over a connection made with ConnectAttach() from
 * the address armsim publishes in its joint state (no message to armsim, so
 * a hung armsim cannot stall even the reconnect). armsim's control loop
 * answers with an ACK pulse once the command is in force; an ack-deadline
 * timer bounds the wait. On a missed deadline, if armsim still exists but is
 * not applying commands, the sentinel escalates: latch ESTOP (cause
 * arm_no_ack), assert the brake line (simulated) and SIGKILL armsim. So the
 * worst-case reaction to a wedged controller is bounded by the ack timeout
 * (plus the keepalive period when nothing else is being commanded), and the
 * sentinel's loop stays responsive throughout.
 *
 * Synchronous MsgSend is only used *towards* this process (joint state,
 * operator commands): those clients may block on us, never the reverse.
 */
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

#include "arm_model.h"
#include "sentinel_core.h"
#include "sentinel_ipc.h"
#include "srt_types.h"
#include "srt_util.h"
#include "telemetry.h"

#define WHO "sentinel"
#define LAT_KEEP 512
#define EV_RING 256
#define GAP_RING 32

typedef struct {
    srt_event_rec_t rec;
    uint32_t cmd_seq; /* command whose ack completes this event, 0 none */
} ev_slot_t;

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

    /* command path to armsim: pulses only */
    sipc_conn_t *arm;
    int arm_pid;           /* process behind s->arm, and the last-resort kill target */
    int64_t arm_retry_ns;
    int64_t ack_timeout_ns;
    int64_t keepalive_ns;
    bool kill_on_no_ack;
    sipc_timer_t *ack_timer;
    uint32_t cmd_seq;      /* last command sent */
    int cmd_mode;          /* its mode */
    int64_t cmd_t_ns;      /* when it was sent */
    bool outstanding;      /* cmd_seq not acknowledged yet */
    int64_t ack_due_ns;    /* when the outstanding command's ack is due */
    uint32_t acked_seq;
    int commanded;         /* mode acknowledged as in force, -1 unknown */
    int last_cmd_rc;
    double cmd_rtt_us;     /* latest command -> ack time (incl. keepalives) */
    bool brake;            /* simulated hardware brake / safe-torque-off line */
    uint32_t escalations;

    srt_rule_result_t res[SRT_RULE_COUNT];
    srt_rule_t state_cause;
    ev_slot_t ev[EV_RING];
    uint32_t nevents;
    double lat[LAT_KEEP];
    uint32_t nlat;

    /* supervisor loop health: gaps between receive wake-ups */
    int64_t prev_wake_ns, gap_thresh_ns, gap_max_ns;
    struct {
        int64_t t_end_ns, gap_ns;
    } gaps[GAP_RING];
    uint32_t ngaps;

    tel_t *tel;
    uint64_t snap_seq;
    int64_t t_start;

    /* evidence for the telemetry: what this process runs on, and what really
     * arrived on its channel (counted in the receive loop, not assumed) */
    tel_platform_t plat;
    uint64_t rx_msgs, rx_pulses, hb_pulses, timer_pulses, deadline_pulses, ack_pulses, cmd_pulses;
    int dev_kind;        /* srt_client_kind_t of the last /dev/sentinel front end heard */
    int64_t dev_last_ns; /* when */

    /* annotations (SRT_MSG_NOTE): informational only, never read by the rules */
    srt_note_msg_t scn; /* running scenario (scn.id[0] == 0: none) */
    int64_t scn_t0_ns;
    char profile[16];
    int32_t bound_us;
    uint32_t nmarks;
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

static ev_slot_t *ev_get(sentinel_t *s, uint32_t id)
{
    if (id == 0 || id > s->nevents || s->nevents - id >= EV_RING)
        return NULL;
    return &s->ev[id % EV_RING];
}

static const char *ack_name(int a)
{
    static const char *n[] = {"pending", "ok", "unreachable", "superseded", "timeout", "none"};
    return a >= 0 && a <= SRT_ACK_NONE ? n[a] : "?";
}

/* An event's command outcome is known: record, log and publish it. */
static void ev_finish(sentinel_t *s, ev_slot_t *e, int ack, int64_t t_ack)
{
    srt_event_rec_t *r = &e->rec;
    r->ack = (int16_t)ack;
    r->latency_us = ack == SRT_ACK_OK ? (double)(t_ack - r->t_detect_ns) / 1e3 : -1.0;
    e->cmd_seq = 0;
    if (ack == SRT_ACK_OK)
        s->lat[s->nlat++ % LAT_KEEP] = r->latency_us;

    char late[48] = "";
    if (r->t_deadline_ns > 0)
        snprintf(late, sizeof late, " timer_late=%.1fus",
                 (double)(r->t_detect_ns - r->t_deadline_ns) / 1e3);
    const char *mode = r->cmd_mode >= 0 ? srt_arm_mode_name(r->cmd_mode) : "none";
    if (ack == SRT_ACK_OK)
        srt_log(WHO, "%s -> %s  cause=%s value=%.4g%s  cmd=%s ack in %.1fus%s",
                srt_state_name((srt_state_t)r->from), srt_state_name((srt_state_t)r->to),
                srt_rule_name((srt_rule_t)r->cause), r->value, srt_rule_unit((srt_rule_t)r->cause),
                mode, r->latency_us, late);
    else
        srt_log(WHO, "%s -> %s  cause=%s value=%.4g%s  cmd=%s %s%s%s",
                srt_state_name((srt_state_t)r->from), srt_state_name((srt_state_t)r->to),
                srt_rule_name((srt_rule_t)r->cause), r->value, srt_rule_unit((srt_rule_t)r->cause),
                mode,
                ack == SRT_ACK_UNREACHABLE ? "NOT ACKED (armsim unreachable)"
                : ack == SRT_ACK_TIMEOUT   ? "NOT ACKED (deadline missed)"
                : ack == SRT_ACK_NONE      ? "(last resort: brake line + kill)"
                                           : "superseded by a newer command",
                late,
                ack == SRT_ACK_UNREACHABLE && r->cmd_mode == SRT_ARM_STOP
                    ? " -> brake line asserted (simulated)"
                    : "");
    if (s->tel) {
        tel_event_t t;
        memset(&t, 0, sizeof t);
        t.id = r->id;
        t.t_detect_ns = r->t_detect_ns;
        t.t_deadline_ns = r->t_deadline_ns;
        t.from = r->from;
        t.to = r->to;
        t.cause = r->cause;
        t.value = r->value;
        t.cmd_mode = r->cmd_mode;
        t.ack = ack == SRT_ACK_OK;
        t.ack_state = ack;
        t.latency_us = r->latency_us;
        tel_publish_event(s->tel, &t);
    }
}

static ev_slot_t *ev_new(sentinel_t *s, const srt_transition_t *tr, int64_t t_detect, int mode)
{
    ev_slot_t *e = &s->ev[++s->nevents % EV_RING];
    memset(e, 0, sizeof *e);
    e->rec.id = s->nevents;
    e->rec.from = (int16_t)tr->from;
    e->rec.to = (int16_t)tr->to;
    e->rec.cause = (int16_t)tr->cause;
    e->rec.ack = SRT_ACK_PENDING;
    e->rec.cmd_mode = mode;
    e->rec.value = tr->value;
    e->rec.t_detect_ns = t_detect;
    e->rec.t_deadline_ns = tr->deadline_ns;
    e->rec.latency_us = -1;
    s->state_cause = tr->cause;
    return e;
}

/* ---------------------------- command path ---------------------------- */

static void arm_drop(sentinel_t *s, int64_t now)
{
    if (s->arm)
        sipc_disconnect(s->arm);
    s->arm = NULL;
    s->arm_retry_ns = now + 20 * SRT_NS_PER_MS;
}

/* Make sure we have a pulse connection to the armsim instance that sent the
 * latest joint state. Never blocks (sipc_connect_addr). */
static int arm_link(sentinel_t *s, int64_t now)
{
    if (!s->js_valid || s->js.arm_pid <= 0)
        return -ENOTCONN; /* armsim has never reported in */
    if (s->arm && s->arm_pid != s->js.arm_pid) {
        arm_drop(s, now); /* a new armsim instance: reconnect, resync */
        s->arm_retry_ns = 0;
        s->commanded = -1;
    }
    if (s->arm)
        return 0;
    if (now < s->arm_retry_ns)
        return -EAGAIN;
    sipc_addr_t a = {s->js.arm_pid, s->js.arm_chid};
    int rc = sipc_connect_addr(SRT_NAME_ARMSIM, &a, &s->arm);
    if (rc != 0) {
        s->arm = NULL;
        s->arm_retry_ns = now + 20 * SRT_NS_PER_MS;
        return rc;
    }
    s->arm_pid = s->js.arm_pid;
    return 0;
}

/* Send `mode` as a pulse. 0: sent (ack expected, deadline armed);
 * < 0: armsim unreachable (no ack will come). */
static int send_cmd(sentinel_t *s, int mode, int64_t now)
{
    int rc = arm_link(s, now);
    if (rc == 0) {
        uint32_t seq = s->cmd_seq + 1;
        rc = sipc_send_pulse(s->arm, SRT_PULSE_ARM_CMD, SRT_CMD_PACK(seq, mode));
        if (rc == 0)
            s->cmd_pulses++;
        if (rc == 0 || rc == -EAGAIN) {
            /* EAGAIN: armsim's queue is full, i.e. it is not draining it.
             * Treat as sent: the ack deadline will catch it. */
            s->cmd_seq = seq;
            s->cmd_mode = mode;
            s->cmd_t_ns = now;
            if (!s->outstanding) {
                s->outstanding = true;
                s->ack_due_ns = now + s->ack_timeout_ns;
                sipc_timer_arm_abs(s->ack_timer, s->ack_due_ns, 0);
            }
            s->last_cmd_rc = rc;
            return 0;
        }
        arm_drop(s, now);
    }
    s->last_cmd_rc = rc;
    return rc;
}

static void on_transition(sentinel_t *s, const srt_transition_t *tr, int64_t t_detect)
{
    int mode = srt_state_arm_mode(tr->to);
    ev_slot_t *e = ev_new(s, tr, t_detect, mode);
    if (send_cmd(s, mode, t_detect) == 0) {
        e->cmd_seq = s->cmd_seq; /* completed by its ack, or by the deadline */
        return;
    }
    if (mode == SRT_ARM_STOP)
        s->brake = true; /* nobody to command: the brake line is the fallback */
    ev_finish(s, e, SRT_ACK_UNREACHABLE, 0);
}

static void finish_pending(sentinel_t *s, uint32_t upto_seq, uint32_t exact_seq, int ack_exact,
                           int ack_older, int64_t now)
{
    uint32_t lo = s->nevents >= EV_RING ? s->nevents - EV_RING + 1 : 1;
    for (uint32_t id = lo; id <= s->nevents; id++) {
        ev_slot_t *e = ev_get(s, id);
        if (!e || e->cmd_seq == 0 || e->cmd_seq > upto_seq)
            continue;
        ev_finish(s, e, e->cmd_seq == exact_seq ? ack_exact : ack_older, now);
    }
}

static void on_ack(sentinel_t *s, int value, int64_t now)
{
    uint32_t seq = SRT_CMD_SEQ(value);
    if (!s->outstanding || seq <= s->acked_seq || seq > s->cmd_seq)
        return; /* stale (an earlier instance, or already handled) */
    s->acked_seq = seq;
    s->commanded = SRT_CMD_MODE(value);
    if (seq == s->cmd_seq)
        s->cmd_rtt_us = (double)(now - s->cmd_t_ns) / 1e3;
    finish_pending(s, seq, seq, SRT_ACK_OK, SRT_ACK_SUPERSEDED, now);
    if (seq == s->cmd_seq) {
        s->outstanding = false;
        sipc_timer_arm_abs(s->ack_timer, 0, 0);
    } else {
        /* armsim is alive but the newest command is still in flight */
        s->ack_due_ns = s->cmd_t_ns + s->ack_timeout_ns;
        sipc_timer_arm_abs(s->ack_timer, s->ack_due_ns, 0);
    }
}

static void on_ack_deadline(sentinel_t *s, int64_t now)
{
    if (!s->outstanding || now < s->ack_due_ns)
        return; /* acked meanwhile, or a stale expiry */
    s->outstanding = false;
    /* Is armsim still there? A pulse to a dead process fails at once; then
     * the controller is simply gone and the heartbeat rule owns the reaction
     * (SAFE_STOP). If the pulse goes through, armsim exists but does not
     * apply commands: that is the wedge the escalation is for. */
    int rc = s->arm ? sipc_send_pulse(s->arm, SRT_PULSE_ARM_CMD, SRT_CMD_PACK(s->cmd_seq, s->cmd_mode))
                    : -ENOTCONN;
    if (rc == 0)
        s->cmd_pulses++;
    if (rc != 0 && rc != -EAGAIN) {
        arm_drop(s, now);
        finish_pending(s, s->cmd_seq, 0, SRT_ACK_UNREACHABLE, SRT_ACK_UNREACHABLE, now);
        if (s->sm.state >= SRT_ST_SAFE_STOP)
            s->brake = true;
        return;
    }
    double waited_ms = (double)(now - s->cmd_t_ns) / 1e6;
    finish_pending(s, s->cmd_seq, 0, SRT_ACK_TIMEOUT, SRT_ACK_TIMEOUT, now);
    s->escalations++;
    s->brake = true;
    int killed = 0, pid = s->arm_pid;
    if (s->kill_on_no_ack && pid > 1 && pid != (int)getpid())
        killed = kill((pid_t)pid, SIGKILL) == 0;
    srt_log(WHO, "ESCALATION: armsim (pid %d) did not apply command #%u (%s) within %.1f ms: "
                 "brake line asserted%s",
            pid, s->cmd_seq, srt_arm_mode_name(s->cmd_mode), waited_ms,
            killed ? ", armsim killed (SIGKILL)" : s->kill_on_no_ack ? ", kill FAILED" : "");
    arm_drop(s, now);
    s->commanded = -1;
    srt_transition_t tr = srt_sm_force(&s->sm, SRT_ST_ESTOP, SRT_RULE_CMD_ACK, waited_ms, now);
    if (tr.changed) {
        tr.deadline_ns = s->ack_due_ns;
        ev_slot_t *e = ev_new(s, &tr, now, SRT_ARM_STOP);
        ev_finish(s, e, SRT_ACK_NONE, now);
    }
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
    if (s->sm.latched_cause == SRT_RULE_OPERATOR || s->sm.latched_cause == SRT_RULE_CMD_ACK)
        o->rule_level[s->sm.latched_cause] = s->sm.latched;
    o->nofly_enabled = s->cfg.nofly_enabled;
    memcpy(o->nofly_c, s->cfg.nofly_c, sizeof o->nofly_c);
    o->nofly_r = s->cfg.nofly_r;
    o->nofly_hold = s->cfg.nofly_hold_margin;
    o->nofly_warn = s->cfg.nofly_warn_margin;
    o->nofly_clearance = srt_nofly_clearance(&s->cfg, o->q);
    memcpy(o->q_min, s->cfg.q_min, sizeof o->q_min);
    memcpy(o->q_max, s->cfg.q_max, sizeof o->q_max);
    o->q_warn_margin = s->cfg.q_warn_margin;
    o->q_estop_margin = s->cfg.q_estop_margin;
    o->teleop_th_ms[0] = (double)s->cfg.teleop_warn_ns / 1e6;
    o->teleop_th_ms[1] = (double)s->cfg.teleop_hold_ns / 1e6;
    o->teleop_th_ms[2] = (double)s->cfg.teleop_stop_ns / 1e6;
    o->ctrl_th_ms[0] = (double)s->cfg.ctrl_warn_ns / 1e6;
    o->ctrl_th_ms[1] = (double)s->cfg.ctrl_stop_ns / 1e6;
    o->qd_th[0] = s->cfg.qd_warn;
    o->qd_th[1] = s->cfg.qd_hold;
    o->qd_th[2] = s->cfg.qd_estop;
    o->overruns = s->js.overruns;
    o->jitter_max_us = (double)s->js.jitter_max_ns / 1e3;
    o->ticks = s->js.ticks;
    o->events = s->nevents;
    o->brake = s->brake;
    o->cmd_outstanding = s->outstanding;
    o->cmd_rtt_us = s->cmd_rtt_us;
    o->ack_timeout_ms = (double)s->ack_timeout_ns / 1e6;
    o->keepalive_ms = (double)s->keepalive_ns / 1e6;
    o->escalations = s->escalations;
    o->loop_gap_max_ms = (double)s->gap_max_ns / 1e6;
    o->platform = &s->plat;
    o->rx_msgs = s->rx_msgs;
    o->rx_pulses = s->rx_pulses;
    o->hb_pulses = s->hb_pulses;
    o->timer_pulses = s->timer_pulses;
    o->deadline_pulses = s->deadline_pulses;
    o->ack_pulses = s->ack_pulses;
    o->cmd_pulses = s->cmd_pulses;
    o->dev_kind = s->dev_kind;
    o->dev_age_ms = s->dev_kind ? (double)(now - s->dev_last_ns) / 1e6 : -1.0;
    o->scn_active = s->scn.id[0] != '\0';
    memcpy(o->scn_id, s->scn.id, sizeof o->scn_id);
    memcpy(o->scn_title, s->scn.title, sizeof o->scn_title);
    memcpy(o->scn_caption, s->scn.text, sizeof o->scn_caption);
    o->scn_t0_ns = s->scn_t0_ns;
    memcpy(o->profile, s->profile, sizeof o->profile);
    o->bound_us = s->bound_us;
}

/* SRT_MSG_NOTE: remember the scenario / caption for the state telemetry and
 * forward a marker. Nothing here touches the rules or the state machine. */
static void on_note(sentinel_t *s, const srt_note_msg_t *m, int64_t now)
{
    tel_mark_t mk;
    memset(&mk, 0, sizeof mk);
    mk.id = ++s->nmarks;
    mk.t_ns = now;
    mk.kind = m->kind;
    switch (m->kind) {
    case SRT_NOTE_SCENARIO:
        s->scn = *m;
        s->scn.id[sizeof s->scn.id - 1] = s->scn.title[sizeof s->scn.title - 1] = '\0';
        s->scn.text[sizeof s->scn.text - 1] = '\0';
        s->scn_t0_ns = now;
        if (m->profile[0]) {
            memcpy(s->profile, m->profile, sizeof s->profile);
            s->profile[sizeof s->profile - 1] = '\0';
            s->bound_us = m->bound_us > 0 ? m->bound_us : 0;
        }
        snprintf(mk.text, sizeof mk.text, "%.39s%s%.150s", s->scn.id, s->scn.id[0] ? " " : "",
                 s->scn.title);
        break;
    case SRT_NOTE_STEP:
        if (s->scn.id[0])
            memcpy(s->scn.text, m->text, sizeof s->scn.text);
        s->scn.text[sizeof s->scn.text - 1] = '\0';
        snprintf(mk.text, sizeof mk.text, "%.239s", m->text);
        break;
    case SRT_NOTE_FAULT:
        snprintf(mk.text, sizeof mk.text, "%.239s", m->text);
        break;
    default:
        return;
    }
    if (s->tel)
        tel_publish_mark(s->tel, &mk);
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
    char last[200] = "none";
    ev_slot_t *e = ev_get(s, s->nevents);
    if (e)
        snprintf(last, sizeof last, "#%u %s->%s cause=%s value=%.4g%s ack=%s latency_us=%.1f",
                 e->rec.id, srt_state_name((srt_state_t)e->rec.from),
                 srt_state_name((srt_state_t)e->rec.to), srt_rule_name((srt_rule_t)e->rec.cause),
                 e->rec.value, srt_rule_unit((srt_rule_t)e->rec.cause), ack_name(e->rec.ack),
                 e->rec.latency_us);
    char link[64];
    if (s->arm)
        snprintf(link, sizeof link, "connected (pid %d)", s->arm_pid);
    else
        snprintf(link, sizeof link, "none");
    snprintf(r->text, sizeof r->text,
             "state: %s\n"
             "cause: %s\n"
             "demand: %s (%s)\n"
             "latched: %s (%s)\n"
             "manual_hold: %s\n"
             "reset_grace: %s\n"
             "brake_line: %s\n"
             "uptime_s: %.1f\n"
             "teleop_age_ms: %.2f\n"
             "ctrl_age_ms: %.2f\n"
             "arm_mode: %s (acknowledged %s)\n"
             "arm_link: %s\n"
             "cmd: #%u %s %s, last ack rtt %.1f us, ack timeout %.0f ms, keepalive %.0f ms\n"
             "escalations: %u\n"
             "q_rad: %.3f %.3f %.3f\n"
             "tip_m: %.3f %.3f %.3f\n"
             "nofly_clearance_m: %.4f\n"
             "arm_overruns: %u\n"
             "arm_jitter_max_us: %.1f\n"
             "supervisor_loop_gap_max_ms: %.1f\n"
             "events: %u\n"
             "last_event: %s\n"
             "reaction_latency_us: n=%u p50=%.1f p99=%.1f max=%.1f\n",
             srt_state_name(s->sm.state), srt_rule_name(s->state_cause),
             srt_state_name((srt_state_t)r->demand), srt_rule_name(dc),
             srt_state_name(s->sm.latched), srt_rule_name(s->sm.latched_cause),
             s->sm.manual_hold ? "yes" : "no", srt_sm_in_grace(&s->sm, now) ? "active" : "no",
             s->brake ? "ASSERTED" : "released", (double)(now - s->t_start) / 1e9,
             age_ms(s, SRT_SRC_TELEOP, now), age_ms(s, SRT_SRC_CTRL, now),
             s->js_valid ? srt_arm_mode_name(s->js.arm_mode) : "UNKNOWN",
             s->commanded >= 0 ? srt_arm_mode_name(s->commanded) : "none", link, s->cmd_seq,
             s->cmd_seq ? srt_arm_mode_name(s->cmd_mode) : "-",
             s->outstanding ? "OUTSTANDING" : "acked", s->cmd_rtt_us,
             (double)s->ack_timeout_ns / 1e6, (double)s->keepalive_ns / 1e6, s->escalations,
             s->js.q[0], s->js.q[1], s->js.q[2], p.tip[0], p.tip[1], p.tip[2],
             srt_nofly_clearance(&s->cfg, s->js.q), s->js.overruns,
             (double)s->js.jitter_max_ns / 1e3, (double)s->gap_max_ns / 1e6, s->nevents, last, n,
             p50, p99, mx);
}

static void build_events(sentinel_t *s, const srt_events_req_t *q, int64_t now,
                         srt_events_reply_t *r)
{
    memset(r, 0, sizeof *r);
    r->last_id = s->nevents;
    r->t_now_ns = now;
    r->state = s->sm.state;
    uint32_t lo = s->nevents >= EV_RING ? s->nevents - EV_RING + 1 : 1;
    if (q->since_id + 1 > lo)
        lo = q->since_id + 1;
    for (uint32_t id = lo; id <= s->nevents && r->n < SRT_EVENTS_MAX; id++) {
        ev_slot_t *e = ev_get(s, id);
        if (e)
            r->ev[r->n++] = e->rec;
    }
    uint32_t k = s->ngaps < GAP_RING ? s->ngaps : GAP_RING;
    for (uint32_t i = 0; i < k; i++)
        if (s->gaps[i].t_end_ns >= q->since_t_ns && s->gaps[i].gap_ns > r->loop_gap_max_ns)
            r->loop_gap_max_ns = s->gaps[i].gap_ns;
}

static void on_tick(sentinel_t *s, int64_t now)
{
    evaluate(s, now);
    /* Keep the command path proven: re-assert the wanted mode when armsim
     * reports something else (e.g. it restarted), and as a keepalive, so a
     * wedged armsim is caught within keepalive + ack timeout even when no
     * transition happens. Only one command is ever outstanding here. */
    if (s->js_valid && !s->outstanding && s->seen[SRT_SRC_CTRL]) {
        int want = srt_state_arm_mode(s->sm.state);
        bool fresh = now - s->js.t_ns < 20 * SRT_NS_PER_MS;
        bool mismatch = s->commanded != want || (fresh && s->js.arm_mode != want);
        int64_t since = now - s->cmd_t_ns;
        if ((mismatch && since > 50 * SRT_NS_PER_MS) || (s->keepalive_ns > 0 && since >= s->keepalive_ns))
            send_cmd(s, want, now);
    }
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
    if ((h->type == SRT_MSG_STATUS || h->type == SRT_MSG_CTRL) &&
        (h->subtype == SRT_CLIENT_DEV_SHIM || h->subtype == SRT_CLIENT_DEV_RESMGR)) {
        s->dev_kind = h->subtype;
        s->dev_last_ns = now;
    }
    switch (h->type) {
    case SRT_MSG_JOINT_STATE: {
        memcpy(&s->js, buf, sizeof s->js);
        if (info->pid > 0)
            s->js.arm_pid = info->pid; /* trust the kernel over the payload */
        s->js_valid = true;
        sipc_reply(s->ch, info->rcvid, 0, NULL, 0);
        evaluate(s, now);
        break;
    }
    case SRT_MSG_CTRL: {
        const srt_ctrl_msg_t *m = buf;
        evaluate_rules(s, now);
        int err = 0;
        const char *why = "a stop-level condition is still active";
        srt_transition_t tr = {false, s->sm.state, s->sm.state, SRT_RULE_NONE, 0, 0};
        /* RESET also needs a controller that reports *now* and that we can
         * command: a dead one's last heartbeat is not stale for a few ms yet */
        if (m->cmd == SRT_CMD_RESET &&
            (!s->js_valid || now - s->js.t_ns > 50 * SRT_NS_PER_MS || arm_link(s, now) != 0)) {
            err = -EBUSY;
            why = "the controller is not reporting / not reachable";
        } else {
            tr = srt_sm_command(&s->sm, &s->cfg, (srt_cmd_t)m->cmd, s->res, now, &err);
        }
        if (tr.changed)
            on_transition(s, &tr, now);
        if (m->cmd == SRT_CMD_RESET) {
            if (!err)
                s->brake = false;
            srt_log(WHO, "operator RESET %s%s", err ? "refused: " : "accepted", err ? why : "");
        }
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
    case SRT_MSG_EVENTS: {
        static srt_events_reply_t r;
        build_events(s, buf, now, &r);
        sipc_reply(s->ch, info->rcvid, 0, &r, sizeof r);
        break;
    }
    case SRT_MSG_NOTE:
        if (info->len < sizeof(srt_note_msg_t)) {
            sipc_reply(s->ch, info->rcvid, -EINVAL, NULL, 0);
            break;
        }
        sipc_reply(s->ch, info->rcvid, 0, NULL, 0); /* reply first: the sender never waits on us */
        on_note(s, buf, now);
        break;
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
            "  --ack-timeout-ms N      arm command must be in force within N ms, else\n"
            "                          ESTOP + brake + kill armsim (default 10)\n"
            "  --keepalive-ms N        re-assert the arm mode every N ms (default 100, 0 = off)\n"
            "  --no-kill               on a missed ack, do not SIGKILL armsim\n"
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
    s->ack_timeout_ns = 10 * SRT_NS_PER_MS;
    s->keepalive_ns = 100 * SRT_NS_PER_MS;
    s->kill_on_no_ack = true;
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
        if (OPT("--ack-timeout-ms")) {
            s->ack_timeout_ns = (int64_t)(atoi(v) > 0 ? atoi(v) : 10) * SRT_NS_PER_MS;
            continue;
        }
        if (OPT("--keepalive-ms")) {
            s->keepalive_ns = (int64_t)(atoi(v) > 0 ? atoi(v) : 0) * SRT_NS_PER_MS;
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
        if (strcmp(a, "--no-kill") == 0) {
            s->kill_on_no_ack = false;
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
    bool rt = prio > 0 && srt_rt_self(prio, WHO) == 0;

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
    if (sipc_timer_create(s->ch, SRT_PULSE_ACK_DEADLINE, 0, &s->ack_timer) != 0 ||
        sipc_timer_create(s->ch, SRT_PULSE_TICK, 0, &s->tick) != 0) {
        srt_log(WHO, "timer_create failed");
        return 1;
    }
    /* deadline timer per source + ack deadline + tick, all SIGEV_PULSE on s->ch */
    tel_platform_detect(&s->plat, sipc_impl(), rt, prio, SRT_SRC_COUNT + 2);
    s->tick_ns = (int64_t)tick_ms * SRT_NS_PER_MS;
    s->gap_thresh_ns = 4 * s->tick_ns > 20 * SRT_NS_PER_MS ? 4 * s->tick_ns : 20 * SRT_NS_PER_MS;
    s->t_start = srt_now_ns();
    sipc_timer_arm_abs(s->tick, s->t_start + s->tick_ns, s->tick_ns);

    if (!no_tel && tel_start(&s->tel, dests, ndest, csv, prio > 20 ? 10 : 0, 20) != 0)
        srt_log(WHO, "telemetry disabled (start failed)");
    srt_pidfile_write("sentinel");
    srt_sm_init(&s->sm, SRT_ST_HOLD, s->t_start);
    evaluate_rules(s, s->t_start);
    srt_log(WHO, "up: state HOLD until teleop and controller heartbeats arrive (ns=%s, "
                 "ack timeout %.0f ms, keepalive %.0f ms)",
            srt_ns(), (double)s->ack_timeout_ns / 1e6, (double)s->keepalive_ns / 1e6);

    int64_t end = duration_s > 0 ? s->t_start + (int64_t)(duration_s * 1e9) : 0;
    union {
        srt_hdr_t hdr;
        unsigned char raw[SRT_MAX_MSG];
    } buf;
    while (!g_stop) {
        sipc_msginfo_t info;
        rc = sipc_receive(s->ch, &buf, sizeof buf, &info, 200 * SRT_NS_PER_MS);
        int64_t now = srt_now_ns();
        if (s->prev_wake_ns && now - s->prev_wake_ns > s->gap_thresh_ns) {
            /* we were not scheduled (or the host stalled): record it */
            int64_t gap = now - s->prev_wake_ns;
            s->gaps[s->ngaps++ % GAP_RING].t_end_ns = now;
            s->gaps[(s->ngaps - 1) % GAP_RING].gap_ns = gap;
            if (gap > s->gap_max_ns)
                s->gap_max_ns = gap;
        }
        s->prev_wake_ns = now;
        if (end && now >= end)
            break;
        if (rc != 0)
            continue; /* -ETIMEDOUT / -EINTR */
        if (!info.is_pulse) {
            s->rx_msgs++;
            on_message(s, &buf, &info, now);
            continue;
        }
        s->rx_pulses++;
        switch (info.code) {
        case SRT_PULSE_HB_TELEOP:
        case SRT_PULSE_HB_ARM:
            s->hb_pulses++;
            break;
        case SRT_PULSE_DEADLINE:
        case SRT_PULSE_ACK_DEADLINE:
            s->deadline_pulses++;
            s->timer_pulses++;
            break;
        case SRT_PULSE_TICK:
            s->timer_pulses++;
            break;
        case SRT_PULSE_ARM_ACK:
            s->ack_pulses++;
            break;
        default:
            break;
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
        case SRT_PULSE_ARM_ACK:
            on_ack(s, info.value, now);
            break;
        case SRT_PULSE_ACK_DEADLINE:
            on_ack_deadline(s, now);
            break;
        case SRT_PULSE_TICK:
            on_tick(s, now);
            break;
        default:
            break;
        }
    }

    srt_log(WHO, "exiting (%u events, %u escalations)", s->nevents, s->escalations);
    tel_stop(s->tel);
    for (int i = 0; i < SRT_SRC_COUNT; i++)
        sipc_timer_destroy(s->deadline[i]);
    sipc_timer_destroy(s->ack_timer);
    sipc_timer_destroy(s->tick);
    sipc_chan_destroy(s->ch);
    if (s->arm)
        sipc_disconnect(s->arm);
    srt_pidfile_remove("sentinel");
    return 0;
}
