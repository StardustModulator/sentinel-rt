/*
 * Sentinel-RT shared message types.
 *
 * Every message sent with sipc_send() starts with srt_hdr_t. On QNX the
 * same buffer may also carry resource-manager / name_open() traffic
 * (_IO_CONNECT etc., types 0x100..0x1FF), so all Sentinel-RT message types
 * live well above that range (0x5300+).
 *
 * Pulses (sipc_send_pulse) carry an 8-bit code and a 32-bit value; the codes
 * below are all in the user range _PULSE_CODE_MINAVAIL.._PULSE_CODE_MAXAVAIL.
 */
#ifndef SRT_TYPES_H
#define SRT_TYPES_H

#include <stdint.h>

#define SRT_NJ 3 /* joints */

/* ---- channel names (sipc_chan_create / sipc_connect) ---- */
#define SRT_NAME_SENTINEL "sentinel"
#define SRT_NAME_ARMSIM "armsim"
#define SRT_NAME_TELEOP "teleop"

/* ---- pulse codes ---- */
enum srt_pulse_code {
    SRT_PULSE_HB_TELEOP = 1,    /* value = teleop cycle sequence      */
    SRT_PULSE_HB_ARM = 2,       /* value = arm control tick (low 31b) */
    SRT_PULSE_DEADLINE = 3,     /* value = srt_source_t that expired  */
    SRT_PULSE_TICK = 4,         /* periodic supervisor tick           */
    SRT_PULSE_ARM_CMD = 5,      /* sentinel -> armsim: SRT_CMD_PACK(seq, mode)        */
    SRT_PULSE_ARM_ACK = 6,      /* armsim control loop -> sentinel: SRT_CMD_PACK(seq,
                                   mode now in force), sent when the command took effect */
    SRT_PULSE_ACK_DEADLINE = 7, /* sentinel's own timer: an arm command went unacked */
};

/* Safety-critical arm commands travel as pulses, never as MsgSend: a pulse
 * cannot block the sentinel, however wedged armsim is. 28-bit sequence + mode
 * in the 32-bit pulse value (kept non-negative). */
#define SRT_CMD_PACK(seq, mode) ((int)((((uint32_t)(seq) & 0x0fffffffu) << 3) | ((uint32_t)(mode) & 7u)))
#define SRT_CMD_SEQ(v) (((uint32_t)(v) >> 3) & 0x0fffffffu)
#define SRT_CMD_MODE(v) ((int)((uint32_t)(v) & 7u))

/* Watched heartbeat sources (deadline timer per source). */
typedef enum { SRT_SRC_TELEOP = 0, SRT_SRC_CTRL = 1, SRT_SRC_COUNT } srt_source_t;

/* ---- message types ---- */
enum srt_msg_type {
    SRT_MSG_BASE = 0x5300,
    SRT_MSG_SETPOINT,     /* teleop  -> armsim   */
    SRT_MSG_JOINT_STATE,  /* armsim  -> sentinel */
    SRT_MSG_ARM_CMD_UNUSED, /* was sentinel -> armsim MsgSend; now SRT_PULSE_ARM_CMD */
    SRT_MSG_ARM_FAULT,    /* faultinj-> armsim   */
    SRT_MSG_TELEOP_FAULT, /* faultinj-> teleop   */
    SRT_MSG_CTRL,         /* ctl/resmgr -> sentinel */
    SRT_MSG_STATUS,       /* ctl/resmgr -> sentinel */
    SRT_MSG_EVENTS,       /* sentinelctl -> sentinel: recent transition events */
    SRT_MSG_NOTE,         /* run.sh / faultinj -> sentinel: scenario + fault markers */
};

typedef struct {
    uint16_t type;
    uint16_t subtype; /* SRT_MSG_STATUS / SRT_MSG_CTRL: srt_client_kind_t of the sender */
    uint32_t pad;
} srt_hdr_t;

/* Who sends a STATUS / CTRL request (srt_hdr_t.subtype). Informational only: the
 * sentinel reports in its telemetry when it last heard from a /dev/sentinel
 * front end. 0 for every other client, so older clients are unaffected. */
typedef enum {
    SRT_CLIENT_ANY = 0,
    SRT_CLIENT_DEV_SHIM = 1,   /* Linux stand-in for /dev/sentinel (file + FIFO) */
    SRT_CLIENT_DEV_RESMGR = 2, /* QNX resource manager at /dev/sentinel */
} srt_client_kind_t;

/* Arm operating modes, commanded by the sentinel. */
typedef enum {
    SRT_ARM_RUN = 0, /* track teleop setpoints at normal slew rate   */
    SRT_ARM_SLOW,    /* track setpoints at reduced slew (DEGRADED)  */
    SRT_ARM_HOLD,    /* servo to the position latched at entry      */
    SRT_ARM_STOP,    /* motors off, brakes on                        */
    SRT_ARM_MODE_COUNT
} srt_arm_mode_t;

typedef struct {
    srt_hdr_t hdr;
    uint32_t seq;
    uint32_t pad;
    int64_t t_sent_ns;
    double q[SRT_NJ]; /* desired joint positions, rad */
} srt_setpoint_msg_t;

typedef struct {
    int32_t arm_mode; /* srt_arm_mode_t */
    int32_t pad;
} srt_setpoint_reply_t;

typedef struct {
    srt_hdr_t hdr;
    uint32_t seq;
    int32_t arm_mode; /* current srt_arm_mode_t */
    int64_t t_ns;     /* sample time (CLOCK_MONOTONIC) */
    double q[SRT_NJ];
    double qd[SRT_NJ];
    uint64_t ticks;
    uint32_t overruns;
    uint32_t cmd_seq_applied; /* last sentinel command applied by the loop */
    int64_t jitter_max_ns;    /* worst wake-up lateness since start */
    int64_t t_cmd_applied_ns; /* when cmd_seq_applied took effect */
    int32_t arm_pid;          /* armsim's process: the sentinel's last-resort kill target */
    int32_t arm_chid;         /* armsim's channel id (QNX ConnectAttach; 0 on Linux) */
} srt_joint_state_msg_t;

typedef enum {
    SRT_ARM_FAULT_CLEAR = 0,
    SRT_ARM_FAULT_RUNAWAY, /* constant torque bias on one joint */
    SRT_ARM_FAULT_FREEZE,  /* control loop hangs for duration_ms */
    SRT_ARM_FAULT_WEDGE,   /* IPC thread spins in a busy loop (duration_ms, 0 = forever):
                              commands are no longer received, heartbeats continue */
} srt_arm_fault_kind_t;

typedef struct {
    srt_hdr_t hdr;
    int32_t kind;
    int32_t joint;
    int32_t duration_ms;
    int32_t pad;
    double magnitude; /* N*m for RUNAWAY */
} srt_arm_fault_msg_t;

typedef struct {
    srt_hdr_t hdr;
    int32_t stall_ms;    /* stop sending anything for this long (0 = no change) */
    int32_t latency_us;  /* added delay before each send (-1 = no change) */
    int32_t drop_pct;    /* drop this % of cycles (-1 = no change) */
    int32_t clear;       /* 1 = clear all faults first */
    int32_t duration_ms; /* auto-clear latency/drop after this (0 = until cleared) */
    int32_t path;        /* 0 = no change, 1 + traj_kind_t = switch trajectory now */
} srt_teleop_fault_msg_t;

typedef enum {
    SRT_CMD_NONE = 0,
    SRT_CMD_ESTOP,
    SRT_CMD_RESET,
    SRT_CMD_HOLD,
} srt_cmd_t;

typedef struct {
    srt_hdr_t hdr;
    int32_t cmd; /* srt_cmd_t */
    int32_t pad;
} srt_ctrl_msg_t;

#define SRT_STATUS_TEXT_MAX 1536
typedef struct {
    int32_t state;   /* srt_state_t */
    int32_t demand;  /* srt_state_t */
    int32_t latched; /* srt_state_t */
    uint32_t events;
    int32_t result; /* for SRT_MSG_CTRL: 0 or -errno */
    int32_t pad;
    char text[SRT_STATUS_TEXT_MAX];
} srt_status_reply_t;

/* Transition event as kept in the sentinel's ring (SRT_MSG_EVENTS). */
typedef enum {
    SRT_ACK_PENDING = 0, /* command pulse sent, ack not back yet                 */
    SRT_ACK_OK,          /* armsim's control loop applied it (latency valid)     */
    SRT_ACK_UNREACHABLE, /* no armsim to command (crashed / not started)         */
    SRT_ACK_SUPERSEDED,  /* a newer command was acked first                     */
    SRT_ACK_TIMEOUT,     /* no ack by the deadline: escalated (ESTOP, kill armsim) */
    SRT_ACK_NONE,        /* no command needed (mode unchanged)                   */
} srt_ack_state_t;

typedef struct {
    uint32_t id;
    int16_t from, to;      /* srt_state_t */
    int16_t cause;         /* srt_rule_t */
    int16_t ack;           /* srt_ack_state_t */
    int32_t cmd_mode;      /* srt_arm_mode_t commanded, -1 none */
    double value;          /* rule measurement (ms, rad, rad/s, m) */
    int64_t t_detect_ns;   /* CLOCK_MONOTONIC */
    int64_t t_deadline_ns; /* deadline that was crossed (timer rules), else 0 */
    double latency_us;     /* detect -> ack, -1 if none */
} srt_event_rec_t;

#define SRT_EVENTS_MAX 24
typedef struct {
    srt_hdr_t hdr;
    uint32_t since_id;  /* return events with id > since_id */
    uint32_t pad;
    int64_t since_t_ns; /* report the worst supervisor loop gap after this time */
} srt_events_req_t;

typedef struct {
    uint32_t n;            /* events returned */
    uint32_t last_id;      /* newest event id overall */
    int64_t t_now_ns;
    int64_t loop_gap_max_ns; /* worst gap in the sentinel's receive loop since since_t_ns */
    int32_t state;
    int32_t pad;
    srt_event_rec_t ev[SRT_EVENTS_MAX];
} srt_events_reply_t;

/* Annotations for the dashboard and the video: which scenario runs, a one-line
 * caption, and "a fault was injected now". Purely informational: the sentinel
 * stamps them with its own clock and forwards them in its telemetry; they never
 * reach the rules or the state machine. */
typedef enum {
    SRT_NOTE_SCENARIO = 1, /* id/title/text(caption)/profile/bound_us; id "" ends it */
    SRT_NOTE_STEP = 2,     /* text: new caption for the running scenario */
    SRT_NOTE_FAULT = 3,    /* text: what was injected (faultinj's arguments) */
} srt_note_kind_t;

typedef struct {
    srt_hdr_t hdr;
    int32_t kind;     /* srt_note_kind_t */
    int32_t bound_us; /* SCENARIO: the profile's reaction-latency bound, 0 = none */
    char id[40];
    char profile[16];
    char title[96];
    char text[240];
} srt_note_msg_t;

/* Largest message any Sentinel-RT channel receives. */
#define SRT_MAX_MSG 512
_Static_assert(sizeof(srt_note_msg_t) <= SRT_MAX_MSG, "note message too large");

const char *srt_arm_mode_name(int mode);

#endif
