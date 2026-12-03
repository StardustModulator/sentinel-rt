/*
 * Telemetry: UDP JSON lines (one datagram per line) to up to 4 destinations,
 * plus an optional events CSV. Runs in its own low-priority thread so the
 * supervisor's critical path only copies a struct under a PI mutex.
 */
#ifndef TELEMETRY_H
#define TELEMETRY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "arm_model.h"
#include "sentinel_core.h"

#define TEL_MAX_DEST 4

typedef struct {
    uint64_t seq;
    int64_t t_ns;
    int state, demand, latched, cause;
    double q[SRT_NJ], qd[SRT_NJ];
    arm_points_t pts;
    int arm_mode; /* reported by armsim, -1 unknown */
    double teleop_age_ms, ctrl_age_ms; /* -1 = never seen */
    int rule_level[SRT_RULE_COUNT];
    bool nofly_enabled;
    double nofly_c[3], nofly_r, nofly_hold, nofly_warn, nofly_clearance;
    double q_min[SRT_NJ], q_max[SRT_NJ];
    double q_warn_margin, q_estop_margin;
    double teleop_th_ms[3]; /* warn, hold, stop */
    double ctrl_th_ms[2];   /* warn, stop */
    double qd_th[3];        /* warn, hold, estop (rad/s) */
    uint32_t overruns;
    double jitter_max_us;
    uint64_t ticks;
    uint32_t events;
    /* command path */
    bool brake;           /* simulated brake / safe-torque-off line asserted */
    bool cmd_outstanding; /* a command is waiting for its ack */
    double cmd_rtt_us;    /* latest command -> ack */
    double ack_timeout_ms, keepalive_ms;
    uint32_t escalations;
    double loop_gap_max_ms; /* worst gap in the sentinel's own receive loop */
} tel_snapshot_t;

typedef struct {
    uint32_t id;
    int64_t t_detect_ns;
    int64_t t_deadline_ns; /* 0 if not timer-driven */
    int from, to, cause;
    double value;
    int cmd_mode; /* srt_arm_mode_t sent, -1 none */
    bool ack;
    int ack_state;     /* srt_ack_state_t */
    double latency_us; /* detect -> arm acknowledged; -1 if no ack */
} tel_event_t;

typedef struct tel tel_t;

int tel_start(tel_t **out, const char *const *dests, int ndest, const char *csv_path, int prio,
              int period_ms);
void tel_publish_state(tel_t *t, const tel_snapshot_t *s);
void tel_publish_event(tel_t *t, const tel_event_t *e);
void tel_stop(tel_t *t);

/* Formatting helpers (also used for the status text and by tests). */
int tel_format_event(const tel_event_t *e, char *buf, size_t len);
int tel_format_state(const tel_snapshot_t *s, double p50, double p99, double mx, uint32_t n,
                     char *buf, size_t len);

#endif
