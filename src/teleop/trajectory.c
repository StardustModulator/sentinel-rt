#include "trajectory.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static const double FIG8_C[3] = {0.40, 0.0, 0.22};
static const double APPROACH_END[3] = {0.45, 0.0, 0.15}; /* 1 cm above the vessel surface */

void traj_eval(traj_kind_t kind, double t, double xyz[3])
{
    const double w = 2.0 * M_PI / TRAJ_FIG8_PERIOD_S;
    if (t < 0)
        t = 0;
    if (kind == TRAJ_APPROACH) {
        /* hold 1 s at the start, then a smooth (cosine) descent over 7 s */
        double s = (t - 1.0) / 7.0;
        s = s < 0 ? 0 : (s > 1 ? 1 : s);
        s = 0.5 - 0.5 * cos(M_PI * s);
        double start[3] = {FIG8_C[0], FIG8_C[1], FIG8_C[2] + 0.01};
        for (int i = 0; i < 3; i++)
            xyz[i] = start[i] + s * (APPROACH_END[i] - start[i]);
        return;
    }
    double a = t < 2.0 ? t / 2.0 : 1.0; /* ramp the amplitude in */
    xyz[0] = FIG8_C[0] + a * 0.04 * sin(2.0 * w * t);
    xyz[1] = FIG8_C[1] + a * 0.10 * sin(w * t);
    xyz[2] = FIG8_C[2] + 0.01 * cos(w * t);
}

int traj_parse(const char *name)
{
    for (int k = 0; k < TRAJ_COUNT; k++)
        if (strcmp(name, traj_name((traj_kind_t)k)) == 0)
            return k;
    return -1;
}

const char *traj_name(traj_kind_t kind)
{
    return kind == TRAJ_APPROACH ? "approach" : kind == TRAJ_FIGURE8 ? "figure8" : "?";
}
