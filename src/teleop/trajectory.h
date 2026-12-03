/*
 * Scripted operator trajectories (Cartesian tip targets, metres).
 *
 *   figure8   suturing-like lemniscate above the surgical field, clear of
 *             the vessel; amplitude ramps in over the first 2 s
 *   approach  descends from the figure-8 start toward the vessel and ends
 *             inside its hold margin (exercises the no-fly zone rule)
 */
#ifndef TRAJECTORY_H
#define TRAJECTORY_H

typedef enum { TRAJ_FIGURE8 = 0, TRAJ_APPROACH, TRAJ_COUNT } traj_kind_t;

#define TRAJ_FIG8_PERIOD_S 8.0

void traj_eval(traj_kind_t kind, double t_s, double xyz[3]);
int traj_parse(const char *name); /* -1 if unknown */
const char *traj_name(traj_kind_t kind);

#endif
