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
#define TEL_LINE_MAX 4096 /* longest JSON line; longer ones are dropped, never cut */

/* What the sentinel is running on, as it finds out at start-up (never assumed):
 * uname(), the IPC implementation it was built with, and whether the kernel
 * granted it SCHED_FIFO. Reported in every state message ("platform"). */
typedef struct {
    char os[32], release[48], machine[32];
    char ipc[16];  /* sipc_impl(): "qnx-native" | "linux-shim" */
    char virt[48]; /* how the target is hosted, as the OPERATOR states it (env SRT_VM_LABEL,
                    * e.g. "emulated QEMU, no KVM"); empty = not stated. The sentinel cannot
                    * detect emulation itself, so this is a label, never a measurement. */
    bool rt;       /* SCHED_FIFO granted */
    int prio;      /* its priority when rt */
    int timers;    /* pulse-delivering timers on the sentinel's channel */
} tel_platform_t;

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
    /* evidence: what actually arrived on the channel since start ("ipc"), and
     * the /dev/sentinel front end ("dev") */
    const tel_platform_t *platform; /* NULL: unknown (reported as null) */
    uint64_t rx_msgs, rx_pulses;     /* everything received */
    uint64_t hb_pulses;              /* heartbeat pulses (teleop + controller) */
    uint64_t timer_pulses;           /* pulses delivered by timers (all kinds) */
    uint64_t deadline_pulses;        /* ... of which deadline / ack-deadline expiries */
    uint64_t ack_pulses;             /* ack pulses from the arm's control loop */
    uint64_t cmd_pulses;             /* command pulses sent to the arm */
    int dev_kind;                    /* srt_client_kind_t last heard from, 0 none */
    double dev_age_ms;               /* since its last request, -1 never */
    /* annotations (srt_note_msg_t): reported as "scenario" / "profile", null if unset */
    bool scn_active;
    char scn_id[40], scn_title[96], scn_caption[240];
    int64_t scn_t0_ns;
    char profile[16];  /* "" = no profile announced */
    int32_t bound_us;  /* profile's reaction-latency bound, 0 none */
} tel_snapshot_t;

/* A dashboard marker: a scenario started/ended, a step, or a fault injection. */
typedef struct {
    uint32_t id;
    int64_t t_ns;
    int kind; /* srt_note_kind_t; SCENARIO with an empty text = scenario ended */
    char text[240];
} tel_mark_t;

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
void tel_publish_mark(tel_t *t, const tel_mark_t *m);
void tel_stop(tel_t *t);

/* Fill p from uname() (characters outside [A-Za-z0-9 ._+-] become '_'). */
void tel_platform_detect(tel_platform_t *p, const char *ipc, bool rt, int prio, int timers);
/* Write s as a JSON string literal (quotes included, control characters and
 * non-ASCII bytes escaped / replaced). Returns the length it needs, like
 * snprintf; dst is always terminated when n > 0. */
int tel_json_str(char *dst, size_t n, const char *s);

/* Formatting helpers (also used for the status text and by tests). Both return
 * the length the line needs (snprintf semantics): >= len means it did not fit. */
int tel_format_event(const tel_event_t *e, char *buf, size_t len);
int tel_format_mark(const tel_mark_t *m, char *buf, size_t len);
int tel_format_state(const tel_snapshot_t *s, double p50, double p99, double mx, uint32_t n,
                     char *buf, size_t len);

#endif
