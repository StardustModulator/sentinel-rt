/*
 * 3-DOF arm model shared by armsim (FK, dynamics), teleop (IK) and the
 * sentinel (FK for the Cartesian no-fly zone).
 *
 *   q0: base yaw about +z
 *   q1: shoulder elevation from the horizontal plane
 *   q2: elbow angle relative to the upper arm (negative = tip below elbow)
 *
 * Base at the origin, shoulder at (0, 0, ARM_L0), z up, metres / radians.
 */
#ifndef ARM_MODEL_H
#define ARM_MODEL_H

#include "srt_types.h"

#define ARM_L0 0.30 /* base column height */
#define ARM_L1 0.35 /* upper arm */
#define ARM_L2 0.30 /* forearm */

/* Physical hard stops of the simulated joints. */
extern const double ARM_HARD_MIN[SRT_NJ];
extern const double ARM_HARD_MAX[SRT_NJ];
/* Software limits used by the supervisor (inside the hard stops). */
extern const double ARM_SOFT_MIN[SRT_NJ];
extern const double ARM_SOFT_MAX[SRT_NJ];
/* A comfortable starting pose. */
extern const double ARM_HOME[SRT_NJ];

typedef struct {
    double shoulder[3];
    double elbow[3];
    double tip[3];
} arm_points_t;

void arm_fk(const double q[SRT_NJ], arm_points_t *out);

/* Elbow-up inverse kinematics. Returns 0 on success; if the target is out of
 * reach it is projected onto the reachable shell and 1 is returned. */
int arm_ik(const double xyz[3], double q[SRT_NJ]);

double vec3_dist(const double a[3], const double b[3]);
/* Distance from point p to segment ab. */
double seg_point_dist(const double a[3], const double b[3], const double p[3]);

#endif
