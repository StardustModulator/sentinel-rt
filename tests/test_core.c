/* Unit tests: rule engine + safety state machine (src/sentinel/sentinel_core.c). */
#include <errno.h>

#include "arm_model.h"
#include "minitest.h"
#include "sentinel_core.h"

#define MS(x) ((int64_t)(x) * 1000000LL)

static srt_cfg_t cfg;

/* A healthy snapshot at time `now`: fresh heartbeats, arm at home, at rest. */
static srt_inputs_t healthy(int64_t now)
{
    srt_inputs_t in;
    memset(&in, 0, sizeof in);
    in.now_ns = now;
    in.teleop_seen = true;
    in.teleop_last_ns = now - MS(1);
    in.ctrl_seen = true;
    in.ctrl_last_ns = now;
    in.js_valid = true;
    for (int j = 0; j < SRT_NJ; j++)
        in.q[j] = ARM_HOME[j];
    return in;
}

/* Same pose/velocity, later time, fresh heartbeats. */
static srt_inputs_t at(srt_inputs_t in, int64_t now)
{
    in.now_ns = now;
    in.teleop_last_ns = now - MS(1);
    in.ctrl_last_ns = now;
    return in;
}

static srt_rule_result_t res[SRT_RULE_COUNT];

static srt_transition_t step(srt_sm_t *sm, srt_inputs_t in)
{
    in.in_grace = in.in_grace || srt_sm_in_grace(sm, in.now_ns);
    srt_rules_eval(&cfg, &in, res);
    return srt_sm_step(sm, &cfg, res, in.now_ns);
}

static srt_transition_t command(srt_sm_t *sm, srt_cmd_t cmd, srt_inputs_t in, int *err)
{
    srt_rules_eval(&cfg, &in, res);
    return srt_sm_command(sm, &cfg, cmd, res, in.now_ns, err);
}

/* Inputs that demand exactly `level` via a non-latching / latching source. */
static srt_inputs_t demanding(srt_state_t level, int64_t now)
{
    srt_inputs_t in = healthy(now);
    switch (level) {
    case SRT_ST_DEGRADED:
        in.teleop_last_ns = now - MS(30);
        break;
    case SRT_ST_HOLD:
        in.teleop_last_ns = now - MS(60);
        break;
    case SRT_ST_SAFE_STOP:
        in.ctrl_last_ns = now - MS(30);
        break;
    case SRT_ST_ESTOP:
        in.qd[1] = 3.5;
        break;
    default:
        break;
    }
    return in;
}

/* Bring a fresh machine to `target` and return the time reached. */
static int64_t drive_to(srt_sm_t *sm, srt_state_t target)
{
    int64_t t = MS(1000);
    srt_sm_init(sm, SRT_ST_HOLD, t);
    for (int i = 0; i < 100 && sm->state != SRT_ST_RUN; i++, t += MS(10))
        step(sm, healthy(t));
    if (target != SRT_ST_RUN)
        step(sm, demanding(target, t));
    return t;
}

/* ---------------------------------------------------------------- rules */

static void test_defaults_home_is_clean(void)
{
    srt_inputs_t in = healthy(MS(500));
    srt_rules_eval(&cfg, &in, res);
    for (int i = 0; i < SRT_RULE_COUNT; i++)
        CHECK_EQ_INT(res[i].level, SRT_ST_RUN);
    CHECK(srt_nofly_clearance(&cfg, in.q) > cfg.nofly_warn_margin);
}

static void test_teleop_staleness_levels(void)
{
    int64_t now = MS(10000);
    srt_inputs_t in = healthy(now);
    struct {
        int64_t age;
        srt_state_t lv;
        bool latching;
    } cases[] = {
        {MS(0), SRT_ST_RUN, false},       {MS(24), SRT_ST_RUN, false},
        {MS(25), SRT_ST_DEGRADED, false}, {MS(49), SRT_ST_DEGRADED, false},
        {MS(50), SRT_ST_HOLD, false},     {MS(999), SRT_ST_HOLD, false},
        {MS(1000), SRT_ST_SAFE_STOP, true},
    };
    for (size_t k = 0; k < sizeof cases / sizeof cases[0]; k++) {
        in.teleop_last_ns = now - cases[k].age;
        srt_rules_eval(&cfg, &in, res);
        CHECK_EQ_INT(res[SRT_RULE_TELEOP_STALE].level, cases[k].lv);
        CHECK_EQ_INT(res[SRT_RULE_TELEOP_STALE].latching, cases[k].latching);
        CHECK_NEAR(res[SRT_RULE_TELEOP_STALE].value, (double)cases[k].age / 1e6, 1e-9);
    }
    in.teleop_last_ns = now - MS(70);
    srt_rules_eval(&cfg, &in, res);
    CHECK_EQ_INT(res[SRT_RULE_TELEOP_STALE].deadline_ns, now - MS(70) + MS(50));

    in.teleop_seen = false;
    srt_rules_eval(&cfg, &in, res);
    CHECK_EQ_INT(res[SRT_RULE_TELEOP_STALE].level, SRT_ST_HOLD);
    CHECK(!res[SRT_RULE_TELEOP_STALE].latching);
}

static void test_ctrl_heartbeat_levels(void)
{
    int64_t now = MS(10000);
    srt_inputs_t in = healthy(now);
    in.ctrl_last_ns = now - MS(4);
    srt_rules_eval(&cfg, &in, res);
    CHECK_EQ_INT(res[SRT_RULE_CTRL_HEARTBEAT].level, SRT_ST_RUN);
    in.ctrl_last_ns = now - MS(5);
    srt_rules_eval(&cfg, &in, res);
    CHECK_EQ_INT(res[SRT_RULE_CTRL_HEARTBEAT].level, SRT_ST_DEGRADED);
    in.ctrl_last_ns = now - MS(25);
    srt_rules_eval(&cfg, &in, res);
    CHECK_EQ_INT(res[SRT_RULE_CTRL_HEARTBEAT].level, SRT_ST_SAFE_STOP);
    CHECK_EQ_INT(res[SRT_RULE_CTRL_HEARTBEAT].deadline_ns, now);
    in.ctrl_seen = false;
    srt_rules_eval(&cfg, &in, res);
    CHECK_EQ_INT(res[SRT_RULE_CTRL_HEARTBEAT].level, SRT_ST_HOLD);
}

static void test_joint_limit_levels(void)
{
    srt_inputs_t in = healthy(MS(100));
    double mx = cfg.q_max[0], mn = cfg.q_min[1];
    struct {
        int j;
        double q;
        srt_state_t lv;
    } cases[] = {
        {0, mx - 0.2, SRT_ST_RUN},     {0, mx - 0.05, SRT_ST_DEGRADED}, {0, mx, SRT_ST_DEGRADED},
        {0, mx + 0.01, SRT_ST_HOLD},   {0, mx + 0.2, SRT_ST_ESTOP},     {1, mn + 0.05, SRT_ST_DEGRADED},
        {1, mn - 0.05, SRT_ST_HOLD},   {1, mn - 0.16, SRT_ST_ESTOP},
    };
    for (size_t k = 0; k < sizeof cases / sizeof cases[0]; k++) {
        in = healthy(MS(100));
        in.q[cases[k].j] = cases[k].q;
        srt_rules_eval(&cfg, &in, res);
        CHECK_EQ_INT(res[SRT_RULE_JOINT_LIMIT].level, cases[k].lv);
        CHECK_EQ_INT(res[SRT_RULE_JOINT_LIMIT].latching, cases[k].lv == SRT_ST_HOLD);
        if (cases[k].lv != SRT_ST_RUN) {
            CHECK_EQ_INT(res[SRT_RULE_JOINT_LIMIT].index, cases[k].j);
            CHECK_NEAR(res[SRT_RULE_JOINT_LIMIT].value, cases[k].q, 1e-12);
        }
    }
    /* no joint state yet: geometric rules stay quiet */
    in = healthy(MS(100));
    in.js_valid = false;
    in.q[0] = 99;
    srt_rules_eval(&cfg, &in, res);
    CHECK_EQ_INT(res[SRT_RULE_JOINT_LIMIT].level, SRT_ST_RUN);
}

static void test_joint_velocity_levels(void)
{
    double v[] = {0.5, -1.7, 2.1, -3.0};
    srt_state_t lv[] = {SRT_ST_RUN, SRT_ST_DEGRADED, SRT_ST_HOLD, SRT_ST_ESTOP};
    for (int k = 0; k < 4; k++) {
        srt_inputs_t in = healthy(MS(100));
        in.qd[2] = v[k];
        srt_rules_eval(&cfg, &in, res);
        CHECK_EQ_INT(res[SRT_RULE_JOINT_VELOCITY].level, lv[k]);
        CHECK_NEAR(res[SRT_RULE_JOINT_VELOCITY].value, fabs(v[k]), 1e-12);
        CHECK_EQ_INT(res[SRT_RULE_JOINT_VELOCITY].index, 2);
    }
}

/* Place the tip `clearance` metres above the sphere surface. */
static void tip_above_vessel(double clearance, double q[SRT_NJ])
{
    double p[3] = {cfg.nofly_c[0], cfg.nofly_c[1], cfg.nofly_c[2] + cfg.nofly_r + clearance};
    CHECK_EQ_INT(arm_ik(p, q), 0);
}

static void test_nofly_zone(void)
{
    double q[SRT_NJ];
    struct {
        double clr;
        srt_state_t lv;
    } cases[] = {
        {0.20, SRT_ST_RUN},  {0.06, SRT_ST_RUN},  {0.045, SRT_ST_DEGRADED},
        {0.03, SRT_ST_DEGRADED}, {0.015, SRT_ST_HOLD}, {0.001, SRT_ST_HOLD},
        {-0.01, SRT_ST_ESTOP},
    };
    for (size_t k = 0; k < sizeof cases / sizeof cases[0]; k++) {
        tip_above_vessel(cases[k].clr, q);
        CHECK_NEAR(srt_nofly_clearance(&cfg, q), cases[k].clr, 1e-6);
        srt_inputs_t in = healthy(MS(100));
        memcpy(in.q, q, sizeof q);
        srt_rules_eval(&cfg, &in, res);
        CHECK_EQ_INT(res[SRT_RULE_NOFLY].level, cases[k].lv);
        CHECK_EQ_INT(res[SRT_RULE_NOFLY].latching, cases[k].lv == SRT_ST_HOLD);
    }
    /* the forearm counts, not just the tip: tip beyond the sphere, link through it */
    double p[3] = {cfg.nofly_c[0] + 0.05, 0.0, cfg.nofly_c[2] - 0.02};
    arm_ik(p, q);
    CHECK(srt_nofly_clearance(&cfg, q) < 0);
    /* disabled zone never fires */
    srt_cfg_t c2 = cfg;
    c2.nofly_enabled = false;
    srt_inputs_t in = healthy(MS(100));
    memcpy(in.q, q, sizeof q);
    srt_rules_eval(&c2, &in, res);
    CHECK_EQ_INT(res[SRT_RULE_NOFLY].level, SRT_ST_RUN);
}

static void test_grace_caps_geometric_hold_only(void)
{
    srt_inputs_t in = healthy(MS(100));
    in.q[0] = cfg.q_max[0] + 0.05; /* HOLD-level */
    in.qd[1] = 2.2;                /* HOLD-level */
    in.teleop_last_ns = in.now_ns - MS(60);
    in.in_grace = true;
    srt_rules_eval(&cfg, &in, res);
    CHECK_EQ_INT(res[SRT_RULE_JOINT_LIMIT].level, SRT_ST_DEGRADED);
    CHECK_EQ_INT(res[SRT_RULE_JOINT_VELOCITY].level, SRT_ST_DEGRADED);
    CHECK_EQ_INT(res[SRT_RULE_TELEOP_STALE].level, SRT_ST_HOLD); /* not geometric */
    in.q[0] = cfg.q_max[0] + 0.5; /* ESTOP-level is never capped */
    srt_rules_eval(&cfg, &in, res);
    CHECK_EQ_INT(res[SRT_RULE_JOINT_LIMIT].level, SRT_ST_ESTOP);
}

static void test_demand_picks_highest_first(void)
{
    srt_rule_result_t r[SRT_RULE_COUNT];
    memset(r, 0, sizeof r);
    srt_rule_t cause;
    CHECK_EQ_INT(srt_demand(r, &cause), SRT_ST_RUN);
    CHECK_EQ_INT(cause, SRT_RULE_NONE);
    r[SRT_RULE_JOINT_LIMIT].level = SRT_ST_HOLD;
    r[SRT_RULE_NOFLY].level = SRT_ST_HOLD;
    r[SRT_RULE_TELEOP_STALE].level = SRT_ST_DEGRADED;
    CHECK_EQ_INT(srt_demand(r, &cause), SRT_ST_HOLD);
    CHECK_EQ_INT(cause, SRT_RULE_JOINT_LIMIT);
}

static void test_next_deadline(void)
{
    int64_t last = MS(1000);
    CHECK_EQ_INT(srt_next_deadline(&cfg, SRT_SRC_TELEOP, last, last), last + MS(25));
    CHECK_EQ_INT(srt_next_deadline(&cfg, SRT_SRC_TELEOP, last, last + MS(25)), last + MS(50));
    CHECK_EQ_INT(srt_next_deadline(&cfg, SRT_SRC_TELEOP, last, last + MS(60)), last + MS(1000));
    CHECK_EQ_INT(srt_next_deadline(&cfg, SRT_SRC_TELEOP, last, last + MS(1000)), 0);
    CHECK_EQ_INT(srt_next_deadline(&cfg, SRT_SRC_CTRL, last, last + MS(1)), last + MS(5));
    CHECK_EQ_INT(srt_next_deadline(&cfg, SRT_SRC_CTRL, last, last + MS(6)), last + MS(25));
    CHECK_EQ_INT(srt_next_deadline(&cfg, SRT_SRC_CTRL, last, last + MS(30)), 0);
}

/* -------------------------------------------------------- state machine */

static void test_startup_arms_after_dwell(void)
{
    srt_sm_t sm;
    int64_t t0 = MS(1000);
    srt_sm_init(&sm, SRT_ST_HOLD, t0);
    srt_inputs_t in = healthy(t0);
    in.teleop_seen = false;
    CHECK(!step(&sm, in).changed); /* nothing heard yet: stay parked */
    CHECK_EQ_INT(sm.state, SRT_ST_HOLD);
    CHECK(!step(&sm, healthy(t0 + MS(10))).changed); /* dwell starts */
    CHECK(!step(&sm, healthy(t0 + MS(259))).changed);
    srt_transition_t tr = step(&sm, healthy(t0 + MS(260)));
    CHECK(tr.changed);
    CHECK_EQ_INT(tr.from, SRT_ST_HOLD);
    CHECK_EQ_INT(tr.to, SRT_ST_RUN);
    CHECK_EQ_INT(tr.cause, SRT_RULE_NONE);
}

/* Every escalation edge is immediate, from every non-latched state. */
static void test_every_escalation_is_immediate(void)
{
    for (int from = SRT_ST_RUN; from <= SRT_ST_HOLD; from++) {
        for (int to = from + 1; to <= SRT_ST_ESTOP; to++) {
            srt_sm_t sm;
            int64_t t = drive_to(&sm, (srt_state_t)from);
            CHECK_EQ_INT(sm.state, from);
            srt_transition_t tr = step(&sm, demanding((srt_state_t)to, t + MS(1)));
            CHECK(tr.changed);
            CHECK_EQ_INT(tr.from, from);
            CHECK_EQ_INT(tr.to, to);
        }
    }
    /* SAFE_STOP -> ESTOP */
    srt_sm_t sm;
    int64_t t = drive_to(&sm, SRT_ST_SAFE_STOP);
    CHECK_EQ_INT(sm.state, SRT_ST_SAFE_STOP);
    srt_transition_t tr = step(&sm, demanding(SRT_ST_ESTOP, t + MS(1)));
    CHECK(tr.changed && tr.to == SRT_ST_ESTOP && tr.cause == SRT_RULE_JOINT_VELOCITY);
}

static void test_transition_reports_cause_and_deadline(void)
{
    srt_sm_t sm;
    int64_t t = drive_to(&sm, SRT_ST_RUN);
    srt_inputs_t in = healthy(t + MS(51));
    in.teleop_last_ns = t;
    srt_transition_t tr = step(&sm, in);
    CHECK(tr.changed);
    CHECK_EQ_INT(tr.to, SRT_ST_HOLD);
    CHECK_EQ_INT(tr.cause, SRT_RULE_TELEOP_STALE);
    CHECK_EQ_INT(tr.deadline_ns, t + MS(50));
    CHECK_NEAR(tr.value, 51.0, 1e-9);
}

static void test_degraded_hysteresis(void)
{
    srt_sm_t sm;
    int64_t t = drive_to(&sm, SRT_ST_DEGRADED);
    CHECK_EQ_INT(sm.state, SRT_ST_DEGRADED);
    /* demand clears for 90 ms, then flaps back: dwell restarts */
    CHECK(!step(&sm, healthy(t + MS(10))).changed);
    CHECK(!step(&sm, healthy(t + MS(100))).changed);
    CHECK(!step(&sm, demanding(SRT_ST_DEGRADED, t + MS(105))).changed);
    CHECK(!step(&sm, healthy(t + MS(110))).changed);
    CHECK(!step(&sm, healthy(t + MS(209))).changed);
    CHECK_EQ_INT(sm.state, SRT_ST_DEGRADED);
    srt_transition_t tr = step(&sm, healthy(t + MS(210)));
    CHECK(tr.changed && tr.to == SRT_ST_RUN);
}

static void test_hold_recovers_in_two_stages(void)
{
    srt_sm_t sm;
    int64_t t = drive_to(&sm, SRT_ST_HOLD);
    /* link comes back but is still marginal (DEGRADED) */
    CHECK(!step(&sm, demanding(SRT_ST_DEGRADED, t + MS(10))).changed);
    CHECK(!step(&sm, demanding(SRT_ST_DEGRADED, t + MS(259))).changed);
    srt_transition_t tr = step(&sm, demanding(SRT_ST_DEGRADED, t + MS(260)));
    CHECK(tr.changed && tr.from == SRT_ST_HOLD && tr.to == SRT_ST_DEGRADED);
    CHECK_EQ_INT(tr.cause, SRT_RULE_TELEOP_STALE);
    /* then fully healthy: DEGRADED dwell */
    CHECK(!step(&sm, healthy(t + MS(270))).changed);
    tr = step(&sm, healthy(t + MS(370)));
    CHECK(tr.changed && tr.to == SRT_ST_RUN);
}

static void test_hold_from_teleop_is_not_latched(void)
{
    srt_sm_t sm;
    int64_t t = drive_to(&sm, SRT_ST_HOLD);
    CHECK_EQ_INT(sm.latched, SRT_ST_RUN);
    step(&sm, healthy(t + MS(1)));
    srt_transition_t tr = step(&sm, healthy(t + MS(251)));
    CHECK(tr.changed && tr.to == SRT_ST_RUN);
}

static void test_safe_stop_latched_until_reset(void)
{
    srt_sm_t sm;
    int64_t t = drive_to(&sm, SRT_ST_SAFE_STOP);
    CHECK_EQ_INT(sm.state, SRT_ST_SAFE_STOP);
    CHECK_EQ_INT(sm.latched_cause, SRT_RULE_CTRL_HEARTBEAT);
    for (int i = 1; i <= 100; i++)
        CHECK(!step(&sm, healthy(t + MS(10) * i)).changed);
    CHECK_EQ_INT(sm.state, SRT_ST_SAFE_STOP);

    /* reset refused while the controller is still dead */
    int err = 0;
    int64_t tr_t = t + MS(1100);
    srt_transition_t tr = command(&sm, SRT_CMD_RESET, demanding(SRT_ST_SAFE_STOP, tr_t), &err);
    CHECK(!tr.changed);
    CHECK_EQ_INT(err, -EBUSY);
    CHECK_EQ_INT(sm.state, SRT_ST_SAFE_STOP);

    /* accepted when healthy: SAFE_STOP -> HOLD -> RUN */
    tr = command(&sm, SRT_CMD_RESET, healthy(tr_t), &err);
    CHECK_EQ_INT(err, 0);
    CHECK(tr.changed && tr.from == SRT_ST_SAFE_STOP && tr.to == SRT_ST_HOLD);
    CHECK_EQ_INT(tr.cause, SRT_RULE_OPERATOR);
    CHECK(!step(&sm, healthy(tr_t + MS(1))).changed);
    tr = step(&sm, healthy(tr_t + MS(251)));
    CHECK(tr.changed && tr.to == SRT_ST_RUN);
}

static void test_estop_latched_and_reset(void)
{
    srt_sm_t sm;
    int64_t t = drive_to(&sm, SRT_ST_RUN);
    int err;
    srt_transition_t tr = command(&sm, SRT_CMD_ESTOP, healthy(t), &err);
    CHECK(tr.changed && tr.to == SRT_ST_ESTOP && tr.cause == SRT_RULE_OPERATOR);
    CHECK(!command(&sm, SRT_CMD_ESTOP, healthy(t), &err).changed); /* idempotent */
    CHECK(!command(&sm, SRT_CMD_HOLD, healthy(t), &err).changed);  /* no downgrade */
    for (int i = 1; i <= 50; i++)
        CHECK(!step(&sm, healthy(t + MS(20) * i)).changed);
    CHECK_EQ_INT(sm.state, SRT_ST_ESTOP);
    int64_t t2 = t + MS(2000);
    tr = command(&sm, SRT_CMD_RESET, healthy(t2), &err);
    CHECK(tr.changed && tr.to == SRT_ST_HOLD);
    /* the earlier manual HOLD was cleared by RESET as well */
    step(&sm, healthy(t2 + MS(1)));
    tr = step(&sm, healthy(t2 + MS(251)));
    CHECK(tr.changed && tr.to == SRT_ST_RUN);
}

/* A missed command ack forces ESTOP from any state; it is latched like any
 * ESTOP (healthy inputs do not clear it) and only RESET leaves it. */
static void test_forced_escalation_latches(void)
{
    srt_sm_t sm;
    int64_t t = drive_to(&sm, SRT_ST_RUN);
    srt_transition_t tr = srt_sm_force(&sm, SRT_ST_ESTOP, SRT_RULE_CMD_ACK, 12.5, t);
    CHECK(tr.changed && tr.from == SRT_ST_RUN && tr.to == SRT_ST_ESTOP);
    CHECK_EQ_INT(tr.cause, SRT_RULE_CMD_ACK);
    CHECK_NEAR(tr.value, 12.5, 1e-12);
    CHECK_EQ_INT(sm.latched_cause, SRT_RULE_CMD_ACK);
    CHECK(!srt_sm_force(&sm, SRT_ST_ESTOP, SRT_RULE_CMD_ACK, 1, t).changed); /* idempotent */
    CHECK(!srt_sm_force(&sm, SRT_ST_HOLD, SRT_RULE_CMD_ACK, 1, t).changed);  /* no downgrade */
    for (int i = 1; i <= 50; i++)
        CHECK(!step(&sm, healthy(t + MS(20) * i)).changed);
    CHECK_EQ_INT(sm.state, SRT_ST_ESTOP);
    int err;
    tr = command(&sm, SRT_CMD_RESET, healthy(t + MS(1100)), &err);
    CHECK_EQ_INT(err, 0);
    CHECK(tr.changed && tr.to == SRT_ST_HOLD);
    CHECK_EQ_INT(sm.latched, SRT_ST_RUN);
    CHECK(strcmp(srt_rule_name(SRT_RULE_CMD_ACK), "arm_no_ack") == 0);
}

static void test_estop_reset_refused_while_breach(void)
{
    srt_sm_t sm;
    int64_t t = drive_to(&sm, SRT_ST_ESTOP);
    CHECK_EQ_INT(sm.state, SRT_ST_ESTOP);
    int err;
    CHECK(!command(&sm, SRT_CMD_RESET, demanding(SRT_ST_ESTOP, t + MS(5)), &err).changed);
    CHECK_EQ_INT(err, -EBUSY);
    CHECK(command(&sm, SRT_CMD_RESET, healthy(t + MS(10)), &err).changed);
    CHECK_EQ_INT(err, 0);
}

static void test_joint_limit_hold_latches_and_grace(void)
{
    srt_sm_t sm;
    int64_t t = drive_to(&sm, SRT_ST_RUN);
    srt_inputs_t in = healthy(t);
    in.q[0] = cfg.q_max[0] + 0.02;
    srt_transition_t tr = step(&sm, in);
    CHECK(tr.changed && tr.to == SRT_ST_HOLD && tr.cause == SRT_RULE_JOINT_LIMIT);
    CHECK_EQ_INT(sm.latched, SRT_ST_HOLD);
    /* back inside the limits: still HOLD (latched) */
    for (int i = 1; i <= 50; i++)
        CHECK(!step(&sm, healthy(t + MS(10) * i)).changed);
    CHECK_EQ_INT(sm.state, SRT_ST_HOLD);

    /* reset while still beyond the limit: grace caps it at DEGRADED */
    int64_t t2 = t + MS(1000);
    in = healthy(t2);
    in.q[0] = cfg.q_max[0] + 0.02;
    int err;
    tr = command(&sm, SRT_CMD_RESET, in, &err);
    CHECK_EQ_INT(err, 0);
    CHECK(!tr.changed); /* already HOLD */
    CHECK(srt_sm_in_grace(&sm, t2 + MS(1)));
    in = at(in, t2 + MS(1));
    CHECK(!step(&sm, in).changed);
    in = at(in, t2 + MS(251));
    tr = step(&sm, in);
    CHECK(tr.changed && tr.to == SRT_ST_DEGRADED && tr.cause == SRT_RULE_JOINT_LIMIT);
    /* operator fails to retract: grace ends, HOLD again */
    in = at(in, t2 + cfg.reset_grace_ns);
    tr = step(&sm, in);
    CHECK(tr.changed && tr.to == SRT_ST_HOLD && tr.cause == SRT_RULE_JOINT_LIMIT);
}

static void test_nofly_approach_hold_retract(void)
{
    srt_sm_t sm;
    int64_t t = drive_to(&sm, SRT_ST_RUN);
    double q[SRT_NJ];
    srt_inputs_t in = healthy(t);

    tip_above_vessel(0.04, q);
    memcpy(in.q, q, sizeof q);
    srt_transition_t tr = step(&sm, in);
    CHECK(tr.changed && tr.to == SRT_ST_DEGRADED && tr.cause == SRT_RULE_NOFLY);

    tip_above_vessel(0.015, q);
    memcpy(in.q, q, sizeof q);
    in = at(in, in.now_ns + MS(5));
    tr = step(&sm, in);
    CHECK(tr.changed && tr.to == SRT_ST_HOLD && tr.cause == SRT_RULE_NOFLY);
    CHECK_NEAR(tr.value, 0.015, 1e-6);

    /* the operator moves the setpoint away but the arm is held: stays HOLD */
    in = healthy(t + MS(500));
    CHECK(!step(&sm, in).changed);
    in = at(in, t + MS(900));
    CHECK(!step(&sm, in).changed);
    CHECK_EQ_INT(sm.state, SRT_ST_HOLD);

    /* reset, retract within grace -> RUN */
    int err;
    in = healthy(t + MS(1000));
    tip_above_vessel(0.015, q);
    memcpy(in.q, q, sizeof q);
    command(&sm, SRT_CMD_RESET, in, &err);
    CHECK_EQ_INT(err, 0);
    in = healthy(t + MS(1010));
    step(&sm, in);
    in = at(in, t + MS(1260));
    tr = step(&sm, in);
    CHECK(tr.changed && tr.to == SRT_ST_RUN);

    /* penetration is ESTOP, even inside a grace window */
    command(&sm, SRT_CMD_RESET, healthy(t + MS(1300)), &err);
    tip_above_vessel(-0.005, q);
    in = healthy(t + MS(1301));
    memcpy(in.q, q, sizeof q);
    CHECK(srt_sm_in_grace(&sm, in.now_ns));
    tr = step(&sm, in);
    CHECK(tr.changed && tr.to == SRT_ST_ESTOP && tr.cause == SRT_RULE_NOFLY);
}

static void test_manual_hold(void)
{
    srt_sm_t sm;
    int64_t t = drive_to(&sm, SRT_ST_RUN);
    int err;
    srt_transition_t tr = command(&sm, SRT_CMD_HOLD, healthy(t), &err);
    CHECK(tr.changed && tr.to == SRT_ST_HOLD && tr.cause == SRT_RULE_OPERATOR);
    for (int i = 1; i <= 50; i++)
        CHECK(!step(&sm, healthy(t + MS(10) * i)).changed);
    /* escalation still works while manually held */
    tr = step(&sm, demanding(SRT_ST_SAFE_STOP, t + MS(600)));
    CHECK(tr.changed && tr.to == SRT_ST_SAFE_STOP);
    tr = command(&sm, SRT_CMD_RESET, healthy(t + MS(700)), &err);
    CHECK(tr.changed && tr.to == SRT_ST_HOLD);
    step(&sm, healthy(t + MS(701)));
    tr = step(&sm, healthy(t + MS(951)));
    CHECK(tr.changed && tr.to == SRT_ST_RUN);
}

static void test_reset_in_run_is_harmless(void)
{
    srt_sm_t sm;
    int64_t t = drive_to(&sm, SRT_ST_RUN);
    int err;
    CHECK(!command(&sm, SRT_CMD_RESET, healthy(t), &err).changed);
    CHECK_EQ_INT(err, 0);
    CHECK(!step(&sm, healthy(t + MS(1))).changed);
    CHECK_EQ_INT(sm.state, SRT_ST_RUN);
    CHECK(!command(&sm, SRT_CMD_NONE, healthy(t), &err).changed);
}

static void test_names_and_modes(void)
{
    CHECK(strcmp(srt_state_name(SRT_ST_SAFE_STOP), "SAFE_STOP") == 0);
    CHECK(strcmp(srt_rule_name(SRT_RULE_NOFLY), "nofly_zone") == 0);
    CHECK(strcmp(srt_rule_name(SRT_RULE_NONE), "none") == 0);
    CHECK_EQ_INT(srt_state_arm_mode(SRT_ST_RUN), SRT_ARM_RUN);
    CHECK_EQ_INT(srt_state_arm_mode(SRT_ST_DEGRADED), SRT_ARM_SLOW);
    CHECK_EQ_INT(srt_state_arm_mode(SRT_ST_HOLD), SRT_ARM_HOLD);
    CHECK_EQ_INT(srt_state_arm_mode(SRT_ST_SAFE_STOP), SRT_ARM_STOP);
    CHECK_EQ_INT(srt_state_arm_mode(SRT_ST_ESTOP), SRT_ARM_STOP);
}

int main(void)
{
    srt_cfg_default(&cfg);
    RUN_TEST(test_defaults_home_is_clean);
    RUN_TEST(test_teleop_staleness_levels);
    RUN_TEST(test_ctrl_heartbeat_levels);
    RUN_TEST(test_joint_limit_levels);
    RUN_TEST(test_joint_velocity_levels);
    RUN_TEST(test_nofly_zone);
    RUN_TEST(test_grace_caps_geometric_hold_only);
    RUN_TEST(test_demand_picks_highest_first);
    RUN_TEST(test_next_deadline);
    RUN_TEST(test_startup_arms_after_dwell);
    RUN_TEST(test_every_escalation_is_immediate);
    RUN_TEST(test_transition_reports_cause_and_deadline);
    RUN_TEST(test_degraded_hysteresis);
    RUN_TEST(test_hold_recovers_in_two_stages);
    RUN_TEST(test_hold_from_teleop_is_not_latched);
    RUN_TEST(test_safe_stop_latched_until_reset);
    RUN_TEST(test_estop_latched_and_reset);
    RUN_TEST(test_forced_escalation_latches);
    RUN_TEST(test_estop_reset_refused_while_breach);
    RUN_TEST(test_joint_limit_hold_latches_and_grace);
    RUN_TEST(test_nofly_approach_hold_retract);
    RUN_TEST(test_manual_hold);
    RUN_TEST(test_reset_in_run_is_harmless);
    RUN_TEST(test_names_and_modes);
    TEST_MAIN_END("test_core");
}
