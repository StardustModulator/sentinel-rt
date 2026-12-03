/*
 * Simulated 3-DOF arm dynamics: per-joint inertia + viscous friction, PD
 * position control with torque saturation, setpoint slew limiting, hard
 * stops and a brake. Pure (no clocks, no IPC) so it can be unit-tested.
 */
#ifndef ARM_DYN_H
#define ARM_DYN_H

#include "srt_types.h"

typedef struct {
    double inertia, friction; /* kg m^2, N m s/rad */
    double kp, kd;            /* PD gains */
    double tau_max;           /* motor torque limit, N m */
    double v_phys_max;        /* physical joint speed limit, rad/s */
    double slew_run, slew_slow; /* setpoint tracking rate limits, rad/s */
    double brake_decay;       /* per-second velocity decay factor exponent when braking */
} arm_params_t;

typedef struct {
    double q[SRT_NJ], qd[SRT_NJ];
    double q_ref[SRT_NJ];  /* slewed reference actually servoed to */
    double q_cmd[SRT_NJ];  /* latest operator setpoint */
    double q_hold[SRT_NJ]; /* position latched on entering HOLD */
    double tau_bias[SRT_NJ]; /* fault injection: runaway torque */
    int mode;              /* srt_arm_mode_t in force */
} arm_state_t;

void arm_params_default(arm_params_t *p);
void arm_init(arm_state_t *a, const double q0[SRT_NJ]);
/* Switch mode (captures the hold position / resets the reference). */
void arm_set_mode(arm_state_t *a, int mode);
void arm_step(arm_state_t *a, const arm_params_t *p, double dt);

#endif
