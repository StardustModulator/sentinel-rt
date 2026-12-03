/* Unit tests: arm kinematics and the teleop trajectories. */
#include "arm_model.h"
#include "minitest.h"
#include "sentinel_core.h"
#include "trajectory.h"

static void test_fk_home(void)
{
    arm_points_t p;
    double q[SRT_NJ] = {0, 0, 0};
    arm_fk(q, &p);
    CHECK_NEAR(p.tip[0], ARM_L1 + ARM_L2, 1e-12);
    CHECK_NEAR(p.tip[2], ARM_L0, 1e-12);
    CHECK_NEAR(p.elbow[0], ARM_L1, 1e-12);
    double q2[SRT_NJ] = {1.5707963267948966, 1.5707963267948966, 0};
    arm_fk(q2, &p);
    CHECK_NEAR(p.tip[0], 0, 1e-9);
    CHECK_NEAR(p.tip[1], 0, 1e-9);
    CHECK_NEAR(p.tip[2], ARM_L0 + ARM_L1 + ARM_L2, 1e-12);
}

static void test_ik_roundtrip(void)
{
    double pts[][3] = {{0.40, 0.0, 0.22}, {0.45, 0.0, 0.16}, {0.30, 0.20, 0.35},
                       {-0.2, 0.3, 0.10}, {0.50, -0.1, 0.40}};
    for (size_t k = 0; k < sizeof pts / sizeof pts[0]; k++) {
        double q[SRT_NJ];
        CHECK_EQ_INT(arm_ik(pts[k], q), 0);
        arm_points_t p;
        arm_fk(q, &p);
        for (int i = 0; i < 3; i++)
            CHECK_NEAR(p.tip[i], pts[k][i], 1e-9);
        CHECK(p.elbow[2] > p.tip[2] - 1e-9 || pts[k][2] > 0.5); /* elbow up */
    }
    double far[3] = {2.0, 0, 0.3}, q[SRT_NJ];
    CHECK_EQ_INT(arm_ik(far, q), 1);
}

static void test_trajectories_stay_safe(void)
{
    srt_cfg_t cfg;
    srt_cfg_default(&cfg);
    /* figure-8 for two full periods: inside limits, clear of the vessel */
    for (double t = 0; t < 2 * TRAJ_FIG8_PERIOD_S; t += 0.005) {
        double xyz[3], q[SRT_NJ];
        traj_eval(TRAJ_FIGURE8, t, xyz);
        CHECK_EQ_INT(arm_ik(xyz, q), 0);
        for (int j = 0; j < SRT_NJ; j++) {
            CHECK(q[j] > cfg.q_min[j] + cfg.q_warn_margin);
            CHECK(q[j] < cfg.q_max[j] - cfg.q_warn_margin);
        }
        CHECK(srt_nofly_clearance(&cfg, q) > cfg.nofly_warn_margin);
    }
    /* the approach path must end inside the hold margin of the vessel */
    double xyz[3], q[SRT_NJ];
    traj_eval(TRAJ_APPROACH, 60.0, xyz);
    arm_ik(xyz, q);
    CHECK(srt_nofly_clearance(&cfg, q) < cfg.nofly_hold_margin);
    traj_eval(TRAJ_APPROACH, 0.0, xyz);
    arm_ik(xyz, q);
    CHECK(srt_nofly_clearance(&cfg, q) > cfg.nofly_warn_margin);
    /* names */
    CHECK_EQ_INT(traj_parse("figure8"), TRAJ_FIGURE8);
    CHECK_EQ_INT(traj_parse("approach"), TRAJ_APPROACH);
    CHECK_EQ_INT(traj_parse("bogus"), -1);
}

int main(void)
{
    RUN_TEST(test_fk_home);
    RUN_TEST(test_ik_roundtrip);
    RUN_TEST(test_trajectories_stay_safe);
    TEST_MAIN_END("test_kin");
}
