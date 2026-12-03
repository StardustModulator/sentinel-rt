/* Unit tests: simulated arm dynamics (src/armsim/arm_dyn.c). */
#include "arm_dyn.h"
#include "arm_model.h"
#include "minitest.h"

static arm_params_t P;
static const double DT = 0.001;

static void run(arm_state_t *a, double seconds)
{
    int n = (int)(seconds / DT + 0.5);
    for (int i = 0; i < n; i++)
        arm_step(a, &P, DT);
}

static double max_abs_qd(const arm_state_t *a)
{
    double m = 0;
    for (int j = 0; j < SRT_NJ; j++)
        m = fmax(m, fabs(a->qd[j]));
    return m;
}

static void test_starts_parked_in_hold(void)
{
    arm_state_t a;
    arm_init(&a, ARM_HOME);
    CHECK_EQ_INT(a.mode, SRT_ARM_HOLD);
    a.q_cmd[0] = 1.0; /* setpoints are ignored until RUN */
    run(&a, 0.5);
    CHECK_NEAR(a.q[0], ARM_HOME[0], 1e-9);
}

static void test_run_tracks_with_slew_limit(void)
{
    arm_state_t a;
    arm_init(&a, ARM_HOME);
    arm_set_mode(&a, SRT_ARM_RUN);
    a.q_cmd[0] = 0.6;
    double vmax = 0;
    for (int i = 0; i < 1500; i++) {
        arm_step(&a, &P, DT);
        vmax = fmax(vmax, fabs(a.qd[0]));
    }
    CHECK_NEAR(a.q[0], 0.6, 0.01);
    CHECK(vmax <= P.slew_run * 1.15); /* PD overshoot stays well below qd_warn 1.6 */
    CHECK(vmax >= P.slew_run * 0.9);

    arm_set_mode(&a, SRT_ARM_SLOW);
    a.q_cmd[0] = 0.0;
    vmax = 0;
    for (int i = 0; i < 2000; i++) {
        arm_step(&a, &P, DT);
        vmax = fmax(vmax, fabs(a.qd[0]));
    }
    CHECK(vmax <= P.slew_slow * 1.15);
}

static void test_hold_latches_position(void)
{
    arm_state_t a;
    arm_init(&a, ARM_HOME);
    arm_set_mode(&a, SRT_ARM_RUN);
    a.q_cmd[0] = 1.0;
    run(&a, 0.3); /* moving at ~1.2 rad/s */
    double q_at_hold = a.q[0];
    arm_set_mode(&a, SRT_ARM_HOLD);
    CHECK_NEAR(a.q_hold[0], q_at_hold, 1e-12);
    run(&a, 0.5);
    CHECK(max_abs_qd(&a) < 0.01);
    CHECK_NEAR(a.q[0], q_at_hold, 0.05); /* small overshoot from the deceleration */
    run(&a, 1.0);
    CHECK(a.q[0] < 0.6); /* never continued to the operator's target */
}

static void test_stop_brakes_and_resumes_without_jump(void)
{
    arm_state_t a;
    arm_init(&a, ARM_HOME);
    arm_set_mode(&a, SRT_ARM_RUN);
    a.q_cmd[1] = 1.2;
    run(&a, 0.3);
    CHECK(max_abs_qd(&a) > 1.0);
    arm_set_mode(&a, SRT_ARM_STOP);
    run(&a, 0.1);
    CHECK(max_abs_qd(&a) < 0.01);
    double q_stopped = a.q[1];
    run(&a, 0.5);
    CHECK_NEAR(a.q[1], q_stopped, 1e-3);
    /* resume: reference restarts at the current position, then slews */
    arm_set_mode(&a, SRT_ARM_RUN);
    CHECK_NEAR(a.q_ref[1], a.q[1], 1e-12);
    arm_step(&a, &P, DT);
    CHECK(fabs(a.qd[1]) < 0.1);
}

static void test_runaway_fault_exceeds_velocity_limit(void)
{
    arm_state_t a;
    arm_init(&a, ARM_HOME);
    arm_set_mode(&a, SRT_ARM_RUN);
    a.tau_bias[0] = 12.0; /* beyond the 8 N m motor limit */
    run(&a, 0.05);
    CHECK(a.qd[0] > 2.0); /* the sentinel's HOLD threshold */
    /* HOLD can't win against it ... */
    arm_set_mode(&a, SRT_ARM_HOLD);
    run(&a, 0.05);
    CHECK(a.qd[0] > 1.0);
    /* ... but the brake can */
    arm_set_mode(&a, SRT_ARM_STOP);
    run(&a, 0.1);
    CHECK(fabs(a.qd[0]) < 0.01);
}

static void test_hard_stops(void)
{
    arm_state_t a;
    arm_init(&a, ARM_HOME);
    arm_set_mode(&a, SRT_ARM_RUN);
    a.tau_bias[0] = 12.0;
    run(&a, 3.0);
    CHECK(a.q[0] <= ARM_HARD_MAX[0] + 1e-12);
    CHECK_NEAR(a.q[0], ARM_HARD_MAX[0], 1e-9);
}

int main(void)
{
    arm_params_default(&P);
    RUN_TEST(test_starts_parked_in_hold);
    RUN_TEST(test_run_tracks_with_slew_limit);
    RUN_TEST(test_hold_latches_position);
    RUN_TEST(test_stop_brakes_and_resumes_without_jump);
    RUN_TEST(test_runaway_fault_exceeds_velocity_limit);
    RUN_TEST(test_hard_stops);
    TEST_MAIN_END("test_arm");
}
