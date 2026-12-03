#include "arm_model.h"

#include <math.h>

const double ARM_HARD_MIN[SRT_NJ] = {-2.8, -0.5, -2.8};
const double ARM_HARD_MAX[SRT_NJ] = {2.8, 2.0, 0.2};
const double ARM_SOFT_MIN[SRT_NJ] = {-2.5, -0.3, -2.5};
const double ARM_SOFT_MAX[SRT_NJ] = {2.5, 1.8, 0.0};
const double ARM_HOME[SRT_NJ] = {0.0, 0.60, -1.80};

void arm_fk(const double q[SRT_NJ], arm_points_t *out)
{
    double c0 = cos(q[0]), s0 = sin(q[0]);
    double re = ARM_L1 * cos(q[1]);
    double ze = ARM_L0 + ARM_L1 * sin(q[1]);
    double rt = re + ARM_L2 * cos(q[1] + q[2]);
    double zt = ze + ARM_L2 * sin(q[1] + q[2]);

    out->shoulder[0] = 0.0;
    out->shoulder[1] = 0.0;
    out->shoulder[2] = ARM_L0;
    out->elbow[0] = re * c0;
    out->elbow[1] = re * s0;
    out->elbow[2] = ze;
    out->tip[0] = rt * c0;
    out->tip[1] = rt * s0;
    out->tip[2] = zt;
}

int arm_ik(const double xyz[3], double q[SRT_NJ])
{
    int clipped = 0;
    double r = sqrt(xyz[0] * xyz[0] + xyz[1] * xyz[1]);
    double z = xyz[2] - ARM_L0;
    double d = sqrt(r * r + z * z);
    const double dmax = (ARM_L1 + ARM_L2) * 0.999;
    const double dmin = fabs(ARM_L1 - ARM_L2) * 1.001 + 1e-6;
    if (d > dmax || d < dmin) {
        double target = d > dmax ? dmax : dmin;
        if (d < 1e-9) { /* degenerate: straight up */
            r = target;
            z = 0.0;
        } else {
            r *= target / d;
            z *= target / d;
        }
        clipped = 1;
    }
    q[0] = (r > 1e-9) ? atan2(xyz[1], xyz[0]) : 0.0;
    double c2 = (r * r + z * z - ARM_L1 * ARM_L1 - ARM_L2 * ARM_L2) / (2.0 * ARM_L1 * ARM_L2);
    if (c2 > 1.0)
        c2 = 1.0;
    if (c2 < -1.0)
        c2 = -1.0;
    q[2] = -acos(c2); /* elbow up */
    q[1] = atan2(z, r) - atan2(ARM_L2 * sin(q[2]), ARM_L1 + ARM_L2 * cos(q[2]));
    return clipped;
}

double vec3_dist(const double a[3], const double b[3])
{
    double dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return sqrt(dx * dx + dy * dy + dz * dz);
}

double seg_point_dist(const double a[3], const double b[3], const double p[3])
{
    double ab[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    double ap[3] = {p[0] - a[0], p[1] - a[1], p[2] - a[2]};
    double len2 = ab[0] * ab[0] + ab[1] * ab[1] + ab[2] * ab[2];
    double t = len2 > 0 ? (ap[0] * ab[0] + ap[1] * ab[1] + ap[2] * ab[2]) / len2 : 0.0;
    if (t < 0)
        t = 0;
    if (t > 1)
        t = 1;
    double c[3] = {a[0] + t * ab[0], a[1] + t * ab[1], a[2] + t * ab[2]};
    return vec3_dist(c, p);
}
