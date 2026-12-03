#include "sentinel_core.h"

#include <errno.h>
#include <math.h>
#include <string.h>

#include "arm_model.h"

#define MS(x) ((int64_t)(x) * 1000000LL)

const char *srt_state_name(srt_state_t s)
{
    static const char *n[] = {"RUN", "DEGRADED", "HOLD", "SAFE_STOP", "ESTOP"};
    return (s >= 0 && s < SRT_ST_COUNT) ? n[s] : "?";
}

const char *srt_rule_name(srt_rule_t r)
{
    static const char *n[] = {"teleop_stale", "ctrl_heartbeat", "joint_limit",
                              "joint_velocity", "nofly_zone", "arm_no_ack", "operator"};
    return (r >= 0 && r < SRT_RULE_COUNT) ? n[r] : "none";
}

const char *srt_rule_unit(srt_rule_t r)
{
    switch (r) {
    case SRT_RULE_TELEOP_STALE:
    case SRT_RULE_CTRL_HEARTBEAT:
    case SRT_RULE_CMD_ACK:
        return "ms";
    case SRT_RULE_JOINT_LIMIT:
        return "rad";
    case SRT_RULE_JOINT_VELOCITY:
        return "rad/s";
    case SRT_RULE_NOFLY:
        return "m";
    default:
        return "";
    }
}

srt_arm_mode_t srt_state_arm_mode(srt_state_t s)
{
    switch (s) {
    case SRT_ST_RUN:
        return SRT_ARM_RUN;
    case SRT_ST_DEGRADED:
        return SRT_ARM_SLOW;
    case SRT_ST_HOLD:
        return SRT_ARM_HOLD;
    default:
        return SRT_ARM_STOP;
    }
}

void srt_cfg_default(srt_cfg_t *c)
{
    memset(c, 0, sizeof *c);
    c->teleop_warn_ns = MS(25); /* 5 missed 200 Hz cycles */
    c->teleop_hold_ns = MS(50);
    c->teleop_stop_ns = MS(1000);
    c->ctrl_warn_ns = MS(5); /* 5 missed 1 kHz heartbeats */
    c->ctrl_stop_ns = MS(25);
    for (int j = 0; j < SRT_NJ; j++) {
        c->q_min[j] = ARM_SOFT_MIN[j];
        c->q_max[j] = ARM_SOFT_MAX[j];
    }
    c->q_warn_margin = 0.10;
    c->q_estop_margin = 0.15;
    c->qd_warn = 1.6;
    c->qd_hold = 2.0;
    c->qd_estop = 3.0;
    c->nofly_enabled = true;
    c->nofly_c[0] = 0.45;
    c->nofly_c[1] = 0.0;
    c->nofly_c[2] = 0.10;
    c->nofly_r = 0.04;
    c->nofly_hold_margin = 0.02;
    c->nofly_warn_margin = 0.05;
    c->degraded_recover_ns = MS(100);
    c->hold_recover_ns = MS(250);
    c->reset_grace_ns = MS(1500);
}

double srt_nofly_clearance(const srt_cfg_t *cfg, const double q[SRT_NJ])
{
    arm_points_t p;
    arm_fk(q, &p);
    double d1 = seg_point_dist(p.shoulder, p.elbow, cfg->nofly_c);
    double d2 = seg_point_dist(p.elbow, p.tip, cfg->nofly_c);
    return (d1 < d2 ? d1 : d2) - cfg->nofly_r;
}

static void set(srt_rule_result_t *r, srt_state_t level, bool latching)
{
    r->level = level;
    r->latching = latching;
}

/* Heartbeat staleness with up to three thresholds (0 = unused). */
static void eval_stale(srt_rule_result_t *r, bool seen, int64_t last, int64_t now, int64_t warn,
                       int64_t hold, int64_t stop)
{
    if (!seen) {
        /* never heard from: keep the arm parked (not latched) until it shows up */
        set(r, SRT_ST_HOLD, false);
        r->value = -1;
        return;
    }
    int64_t age = now - last;
    r->value = (double)age / 1e6;
    if (stop > 0 && age >= stop) {
        set(r, SRT_ST_SAFE_STOP, true);
        r->deadline_ns = last + stop;
    } else if (hold > 0 && age >= hold) {
        set(r, SRT_ST_HOLD, false); /* link glitches recover by themselves */
        r->deadline_ns = last + hold;
    } else if (warn > 0 && age >= warn) {
        set(r, SRT_ST_DEGRADED, false);
        r->deadline_ns = last + warn;
    }
}

/* Graded threshold helper for "bigger is worse" quantities. */
static srt_state_t grade(double x, double warn, double hold, double estop)
{
    if (x >= estop)
        return SRT_ST_ESTOP;
    if (x >= hold)
        return SRT_ST_HOLD;
    if (x >= warn)
        return SRT_ST_DEGRADED;
    return SRT_ST_RUN;
}

void srt_rules_eval(const srt_cfg_t *cfg, const srt_inputs_t *in,
                    srt_rule_result_t out[SRT_RULE_COUNT])
{
    for (int i = 0; i < SRT_RULE_COUNT; i++) {
        memset(&out[i], 0, sizeof out[i]);
        out[i].level = SRT_ST_RUN;
        out[i].index = -1;
    }

    eval_stale(&out[SRT_RULE_TELEOP_STALE], in->teleop_seen, in->teleop_last_ns, in->now_ns,
               cfg->teleop_warn_ns, cfg->teleop_hold_ns, cfg->teleop_stop_ns);
    eval_stale(&out[SRT_RULE_CTRL_HEARTBEAT], in->ctrl_seen, in->ctrl_last_ns, in->now_ns,
               cfg->ctrl_warn_ns, 0, cfg->ctrl_stop_ns);

    if (!in->js_valid)
        return;

    /* joint position limits: "over" > 0 means beyond the software limit */
    {
        srt_rule_result_t *r = &out[SRT_RULE_JOINT_LIMIT];
        double worst = -INFINITY;
        for (int j = 0; j < SRT_NJ; j++) {
            double over = fmax(cfg->q_min[j] - in->q[j], in->q[j] - cfg->q_max[j]);
            if (over > worst) {
                worst = over;
                r->index = j;
                r->value = in->q[j];
            }
        }
        srt_state_t lv = grade(worst, -cfg->q_warn_margin, 1e-12, cfg->q_estop_margin);
        set(r, lv, lv == SRT_ST_HOLD);
    }

    /* joint velocity */
    {
        srt_rule_result_t *r = &out[SRT_RULE_JOINT_VELOCITY];
        double worst = 0;
        for (int j = 0; j < SRT_NJ; j++) {
            if (fabs(in->qd[j]) > worst || r->index < 0) {
                worst = fabs(in->qd[j]);
                r->index = j;
            }
        }
        r->value = worst;
        srt_state_t lv = grade(worst, cfg->qd_warn, cfg->qd_hold, cfg->qd_estop);
        set(r, lv, lv == SRT_ST_HOLD);
    }

    /* Cartesian no-fly sphere: clearance from the arm links to its surface */
    if (cfg->nofly_enabled) {
        srt_rule_result_t *r = &out[SRT_RULE_NOFLY];
        double clr = srt_nofly_clearance(cfg, in->q);
        r->value = clr;
        srt_state_t lv = SRT_ST_RUN;
        if (clr < 0)
            lv = SRT_ST_ESTOP; /* penetration */
        else if (clr < cfg->nofly_hold_margin)
            lv = SRT_ST_HOLD;
        else if (clr < cfg->nofly_warn_margin)
            lv = SRT_ST_DEGRADED;
        set(r, lv, lv == SRT_ST_HOLD);
    }

    /* after RESET, let the operator retract: cap geometric HOLD at DEGRADED */
    if (in->in_grace) {
        const srt_rule_t geo[] = {SRT_RULE_JOINT_LIMIT, SRT_RULE_JOINT_VELOCITY, SRT_RULE_NOFLY};
        for (size_t k = 0; k < sizeof geo / sizeof geo[0]; k++) {
            srt_rule_result_t *r = &out[geo[k]];
            if (r->level == SRT_ST_HOLD)
                set(r, SRT_ST_DEGRADED, false);
        }
    }
}

srt_state_t srt_demand(const srt_rule_result_t res[SRT_RULE_COUNT], srt_rule_t *cause)
{
    srt_state_t d = SRT_ST_RUN;
    srt_rule_t c = SRT_RULE_NONE;
    for (int i = 0; i < SRT_RULE_COUNT; i++)
        if (res[i].level > d) {
            d = res[i].level;
            c = (srt_rule_t)i;
        }
    if (cause)
        *cause = c;
    return d;
}

int64_t srt_next_deadline(const srt_cfg_t *cfg, srt_source_t src, int64_t last_ns, int64_t now_ns)
{
    int64_t th[3] = {0, 0, 0};
    if (src == SRT_SRC_TELEOP) {
        th[0] = cfg->teleop_warn_ns;
        th[1] = cfg->teleop_hold_ns;
        th[2] = cfg->teleop_stop_ns;
    } else {
        th[0] = cfg->ctrl_warn_ns;
        th[1] = cfg->ctrl_stop_ns;
    }
    for (int i = 0; i < 3; i++)
        if (th[i] > 0 && last_ns + th[i] > now_ns)
            return last_ns + th[i];
    return 0;
}

/* ------------------------------------------------------------------ */

void srt_sm_init(srt_sm_t *sm, srt_state_t initial, int64_t now_ns)
{
    memset(sm, 0, sizeof *sm);
    sm->state = initial;
    sm->latched = SRT_ST_RUN;
    sm->latched_cause = SRT_RULE_NONE;
    sm->entered_ns = now_ns;
}

bool srt_sm_in_grace(const srt_sm_t *sm, int64_t now_ns)
{
    return now_ns < sm->grace_until_ns;
}

static srt_transition_t go(srt_sm_t *sm, srt_state_t to, srt_rule_t cause, double value,
                           int64_t deadline, int64_t now)
{
    srt_transition_t t = {true, sm->state, to, cause, value, deadline};
    sm->state = to;
    sm->entered_ns = now;
    sm->recovering = false;
    sm->transitions++;
    return t;
}

srt_transition_t srt_sm_step(srt_sm_t *sm, const srt_cfg_t *cfg,
                             const srt_rule_result_t res[SRT_RULE_COUNT], int64_t now_ns)
{
    srt_transition_t none = {false, sm->state, sm->state, SRT_RULE_NONE, 0, 0};

    /* latch */
    for (int i = 0; i < SRT_RULE_COUNT; i++) {
        bool latch = res[i].level >= SRT_ST_SAFE_STOP ||
                     (res[i].latching && res[i].level >= SRT_ST_HOLD);
        if (latch && res[i].level > sm->latched) {
            sm->latched = res[i].level;
            sm->latched_cause = (srt_rule_t)i;
        }
    }

    srt_rule_t cause;
    srt_state_t eff = srt_demand(res, &cause);
    if (sm->latched > eff) {
        eff = sm->latched;
        cause = sm->latched_cause;
    }
    if (sm->manual_hold && eff < SRT_ST_HOLD) {
        eff = SRT_ST_HOLD;
        cause = SRT_RULE_OPERATOR;
    }
    double value = (cause >= 0 && cause < SRT_RULE_COUNT) ? res[cause].value : 0;
    int64_t deadline = (cause >= 0 && cause < SRT_RULE_COUNT) ? res[cause].deadline_ns : 0;

    if (eff > sm->state)
        return go(sm, eff, cause, value, deadline, now_ns);

    if (eff < sm->state && sm->state < SRT_ST_SAFE_STOP) {
        if (!sm->recovering) {
            sm->recovering = true;
            sm->recover_since_ns = now_ns;
        }
        int64_t dwell =
            sm->state == SRT_ST_HOLD ? cfg->hold_recover_ns : cfg->degraded_recover_ns;
        if (now_ns - sm->recover_since_ns >= dwell)
            return go(sm, eff, eff > SRT_ST_RUN ? cause : SRT_RULE_NONE, value, 0, now_ns);
        return none;
    }
    sm->recovering = false;
    return none;
}

srt_transition_t srt_sm_force(srt_sm_t *sm, srt_state_t level, srt_rule_t cause, double value,
                              int64_t now_ns)
{
    srt_transition_t none = {false, sm->state, sm->state, SRT_RULE_NONE, 0, 0};
    if (level > sm->latched) {
        sm->latched = level;
        sm->latched_cause = cause;
    }
    if (level > sm->state)
        return go(sm, level, cause, value, 0, now_ns);
    return none;
}

srt_transition_t srt_sm_command(srt_sm_t *sm, const srt_cfg_t *cfg, srt_cmd_t cmd,
                                const srt_rule_result_t res[SRT_RULE_COUNT], int64_t now_ns,
                                int *err)
{
    srt_transition_t none = {false, sm->state, sm->state, SRT_RULE_NONE, 0, 0};
    if (err)
        *err = 0;
    switch (cmd) {
    case SRT_CMD_ESTOP:
        sm->latched = SRT_ST_ESTOP;
        sm->latched_cause = SRT_RULE_OPERATOR;
        if (sm->state != SRT_ST_ESTOP)
            return go(sm, SRT_ST_ESTOP, SRT_RULE_OPERATOR, 0, 0, now_ns);
        return none;
    case SRT_CMD_HOLD:
        sm->manual_hold = true;
        if (sm->state < SRT_ST_HOLD)
            return go(sm, SRT_ST_HOLD, SRT_RULE_OPERATOR, 0, 0, now_ns);
        return none;
    case SRT_CMD_RESET: {
        srt_rule_t cause;
        if (srt_demand(res, &cause) >= SRT_ST_SAFE_STOP) {
            if (err)
                *err = -EBUSY;
            return none;
        }
        sm->latched = SRT_ST_RUN;
        sm->latched_cause = SRT_RULE_NONE;
        sm->manual_hold = false;
        sm->recovering = false;
        sm->grace_until_ns = now_ns + cfg->reset_grace_ns;
        if (sm->state > SRT_ST_HOLD)
            return go(sm, SRT_ST_HOLD, SRT_RULE_OPERATOR, 0, 0, now_ns);
        return none;
    }
    default:
        return none;
    }
}
