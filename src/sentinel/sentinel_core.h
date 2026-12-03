/*
 * Sentinel-RT rule engine and safety state machine.
 *
 * Pure functions over plain structs: no IPC, no clocks, no globals. The
 * runtime (sentinel_main.c) feeds it timestamps and joint state; the unit
 * tests feed it synthetic inputs.
 *
 * States, in increasing severity:
 *
 *   RUN        normal teleoperation
 *   DEGRADED   warning; arm tracks setpoints at reduced speed
 *   HOLD       arm servoes to the position held at entry; setpoints ignored
 *   SAFE_STOP  motors off, brakes on (controller unhealthy)    -- latched
 *   ESTOP      emergency stop                                    -- latched
 *
 * Transition policy:
 *   - Escalation is immediate: state := max(demand, latched, manual hold).
 *   - De-escalation from DEGRADED/HOLD requires the lower demand to persist
 *     for a dwell time (time hysteresis): degraded_recover / hold_recover.
 *   - SAFE_STOP and ESTOP are latched; only an explicit RESET leaves them,
 *     and RESET is refused while anything still demands >= SAFE_STOP.
 *   - HOLD demanded by a latching rule (joint limit, joint velocity, no-fly)
 *     is latched as well, so the arm does not creep back to RUN on its own.
 *   - RESET drops to HOLD (never straight to RUN) and opens a short grace
 *     window in which the geometric rules are capped at DEGRADED, so the
 *     operator can retract out of a limit / no-fly margin. ESTOP-level
 *     breaches are enforced even during grace.
 */
#ifndef SENTINEL_CORE_H
#define SENTINEL_CORE_H

#include <stdbool.h>
#include <stdint.h>

#include "srt_types.h"

typedef enum {
    SRT_ST_RUN = 0,
    SRT_ST_DEGRADED,
    SRT_ST_HOLD,
    SRT_ST_SAFE_STOP,
    SRT_ST_ESTOP,
    SRT_ST_COUNT
} srt_state_t;

typedef enum {
    SRT_RULE_TELEOP_STALE = 0,
    SRT_RULE_CTRL_HEARTBEAT,
    SRT_RULE_JOINT_LIMIT,
    SRT_RULE_JOINT_VELOCITY,
    SRT_RULE_NOFLY,
    SRT_RULE_CMD_ACK,  /* pseudo-rule: armsim did not acknowledge a command in time */
    SRT_RULE_OPERATOR, /* pseudo-rule: operator commands (estop / hold) */
    SRT_RULE_COUNT,
    SRT_RULE_NONE = -1
} srt_rule_t;

typedef struct {
    /* teleop staleness (time since last teleop heartbeat) */
    int64_t teleop_warn_ns, teleop_hold_ns, teleop_stop_ns;
    /* controller heartbeat (time since last arm control-loop heartbeat) */
    int64_t ctrl_warn_ns, ctrl_stop_ns;
    /* joint position: DEGRADED within warn_margin of a limit, HOLD beyond,
     * ESTOP beyond limit + estop_margin */
    double q_min[SRT_NJ], q_max[SRT_NJ];
    double q_warn_margin, q_estop_margin;
    /* joint velocity magnitude thresholds, rad/s */
    double qd_warn, qd_hold, qd_estop;
    /* Cartesian no-fly sphere (e.g. a vessel); distance from the arm's links */
    bool nofly_enabled;
    double nofly_c[3], nofly_r, nofly_hold_margin, nofly_warn_margin;
    /* hysteresis / reset */
    int64_t degraded_recover_ns, hold_recover_ns, reset_grace_ns;
} srt_cfg_t;

typedef struct {
    int64_t now_ns;
    bool teleop_seen;
    int64_t teleop_last_ns;
    bool ctrl_seen;
    int64_t ctrl_last_ns;
    bool js_valid; /* joint state received at least once */
    double q[SRT_NJ];
    double qd[SRT_NJ];
    bool in_grace; /* after RESET: geometric rules capped at DEGRADED */
} srt_inputs_t;

typedef struct {
    srt_state_t level; /* demanded state */
    bool latching;     /* latch this level (until RESET) */
    double value;      /* the measured quantity (ms, rad, rad/s, m) */
    int index;         /* joint index for joint rules, -1 otherwise */
    int64_t deadline_ns; /* timer rules: the deadline that was crossed, else 0 */
} srt_rule_result_t;

typedef struct {
    srt_state_t state;
    srt_state_t latched;
    srt_rule_t latched_cause;
    bool manual_hold;
    bool recovering; /* effective < state, dwell running */
    int64_t recover_since_ns;
    int64_t grace_until_ns;
    int64_t entered_ns;
    uint32_t transitions;
} srt_sm_t;

typedef struct {
    bool changed;
    srt_state_t from, to;
    srt_rule_t cause;
    double value;
    int64_t deadline_ns;
} srt_transition_t;

const char *srt_state_name(srt_state_t s);
const char *srt_rule_name(srt_rule_t r);
const char *srt_rule_unit(srt_rule_t r);
/* Arm mode the runtime commands for a given safety state. */
srt_arm_mode_t srt_state_arm_mode(srt_state_t s);

void srt_cfg_default(srt_cfg_t *cfg);

/* Evaluate every rule (pure). */
void srt_rules_eval(const srt_cfg_t *cfg, const srt_inputs_t *in,
                    srt_rule_result_t out[SRT_RULE_COUNT]);
/* Highest demanded level; *cause receives the rule (first of the highest). */
srt_state_t srt_demand(const srt_rule_result_t res[SRT_RULE_COUNT], srt_rule_t *cause);
/* Minimum distance from the arm's links (shoulder->elbow->tip) to the no-fly
 * centre, minus the radius (negative = inside). */
double srt_nofly_clearance(const srt_cfg_t *cfg, const double q[SRT_NJ]);
/* The next timer deadline for a heartbeat source last seen at last_ns, given
 * the current time; 0 when every threshold has already been crossed. */
int64_t srt_next_deadline(const srt_cfg_t *cfg, srt_source_t src, int64_t last_ns, int64_t now_ns);

void srt_sm_init(srt_sm_t *sm, srt_state_t initial, int64_t now_ns);
bool srt_sm_in_grace(const srt_sm_t *sm, int64_t now_ns);
srt_transition_t srt_sm_step(srt_sm_t *sm, const srt_cfg_t *cfg,
                             const srt_rule_result_t res[SRT_RULE_COUNT], int64_t now_ns);
/* Event-driven escalation outside the periodic rules (e.g. a missed command
 * ack): latch `level` with `cause` and enter it now if it is more severe. */
srt_transition_t srt_sm_force(srt_sm_t *sm, srt_state_t level, srt_rule_t cause, double value,
                              int64_t now_ns);
/* Operator command. res = current rule results (used to vet RESET).
 * *err = 0, or -EBUSY when RESET is refused. */
srt_transition_t srt_sm_command(srt_sm_t *sm, const srt_cfg_t *cfg, srt_cmd_t cmd,
                                const srt_rule_result_t res[SRT_RULE_COUNT], int64_t now_ns,
                                int *err);

#endif
