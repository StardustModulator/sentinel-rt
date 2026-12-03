#include "arm_dyn.h"

#include <math.h>
#include <string.h>

#include "arm_model.h"

void arm_params_default(arm_params_t *p)
{
    p->inertia = 0.05;
    p->friction = 0.10;
    p->kp = 40.0;
    p->kd = 2.0 * sqrt(40.0 * 0.05); /* critically damped */
    p->tau_max = 8.0;
    p->v_phys_max = 4.0;
    p->slew_run = 1.2;
    p->slew_slow = 0.4;
    p->brake_decay = 60.0; /* velocity e-folds in ~17 ms */
}

void arm_init(arm_state_t *a, const double q0[SRT_NJ])
{
    memset(a, 0, sizeof *a);
    memcpy(a->q, q0, sizeof a->q);
    memcpy(a->q_ref, q0, sizeof a->q_ref);
    memcpy(a->q_cmd, q0, sizeof a->q_cmd);
    memcpy(a->q_hold, q0, sizeof a->q_hold);
    a->mode = SRT_ARM_HOLD; /* never move before the supervisor allows it */
}

void arm_set_mode(arm_state_t *a, int mode)
{
    if (mode == a->mode)
        return;
    if (mode == SRT_ARM_HOLD)
        memcpy(a->q_hold, a->q, sizeof a->q_hold);
    if ((mode == SRT_ARM_RUN || mode == SRT_ARM_SLOW) &&
        (a->mode == SRT_ARM_HOLD || a->mode == SRT_ARM_STOP))
        memcpy(a->q_ref, a->q, sizeof a->q_ref); /* resume from where we are: no jump */
    a->mode = mode;
}

static double clamp(double x, double lo, double hi)
{
    return x < lo ? lo : (x > hi ? hi : x);
}

void arm_step(arm_state_t *a, const arm_params_t *p, double dt)
{
    for (int j = 0; j < SRT_NJ; j++) {
        double tau_motor = 0.0;
        if (a->mode == SRT_ARM_RUN || a->mode == SRT_ARM_SLOW) {
            double rate = (a->mode == SRT_ARM_RUN ? p->slew_run : p->slew_slow) * dt;
            a->q_ref[j] += clamp(a->q_cmd[j] - a->q_ref[j], -rate, rate);
        } else if (a->mode == SRT_ARM_HOLD) {
            a->q_ref[j] = a->q_hold[j];
        } else {
            a->q_ref[j] = a->q[j];
        }

        if (a->mode != SRT_ARM_STOP) {
            tau_motor = p->kp * (a->q_ref[j] - a->q[j]) - p->kd * a->qd[j];
            tau_motor = clamp(tau_motor, -p->tau_max, p->tau_max);
        }
        double tau = tau_motor + a->tau_bias[j] - p->friction * a->qd[j];
        if (a->mode == SRT_ARM_STOP) {
            /* brake: friction brake overpowers the drive, velocity decays */
            a->qd[j] *= exp(-p->brake_decay * dt);
            if (fabs(a->qd[j]) < 1e-4)
                a->qd[j] = 0.0;
        } else {
            a->qd[j] += tau / p->inertia * dt;
        }
        a->qd[j] = clamp(a->qd[j], -p->v_phys_max, p->v_phys_max);
        a->q[j] += a->qd[j] * dt; /* semi-implicit Euler */

        if (a->q[j] < ARM_HARD_MIN[j] || a->q[j] > ARM_HARD_MAX[j]) { /* hard stop */
            a->q[j] = clamp(a->q[j], ARM_HARD_MIN[j], ARM_HARD_MAX[j]);
            a->qd[j] = 0.0;
        }
    }
}
