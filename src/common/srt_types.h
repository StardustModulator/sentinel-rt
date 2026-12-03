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
    SRT_PULSE_HB_TELEOP = 1, /* value = teleop cycle sequence     */
    SRT_PULSE_HB_ARM = 2,    /* value = arm control tick (low 31b) */
    SRT_PULSE_DEADLINE = 3,  /* value = srt_source_t that expired  */
    SRT_PULSE_TICK = 4,      /* periodic supervisor tick           */
};

/* Watched heartbeat sources (deadline timer per source). */
typedef enum { SRT_SRC_TELEOP = 0, SRT_SRC_CTRL = 1, SRT_SRC_COUNT } srt_source_t;

/* ---- message types ---- */
enum srt_msg_type {
    SRT_MSG_BASE = 0x5300,
    SRT_MSG_SETPOINT,     /* teleop  -> armsim   */
    SRT_MSG_JOINT_STATE,  /* armsim  -> sentinel */
    SRT_MSG_ARM_CMD,      /* sentinel-> armsim   */
    SRT_MSG_ARM_FAULT,    /* faultinj-> armsim   */
    SRT_MSG_TELEOP_FAULT, /* faultinj-> teleop   */
    SRT_MSG_CTRL,         /* ctl/resmgr -> sentinel */
    SRT_MSG_STATUS,       /* ctl/resmgr -> sentinel */
};

typedef struct {
    uint16_t type;
    uint16_t subtype;
    uint32_t pad;
} srt_hdr_t;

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
} srt_joint_state_msg_t;

typedef struct {
    srt_hdr_t hdr;
    uint32_t seq;
    int32_t mode; /* srt_arm_mode_t */
    int64_t t_sent_ns;
} srt_arm_cmd_msg_t;

typedef struct {
    int64_t t_latched_ns; /* when armsim latched the command */
    int32_t mode;         /* mode now in force */
    int32_t pad;
} srt_arm_cmd_reply_t;

typedef enum {
    SRT_ARM_FAULT_CLEAR = 0,
    SRT_ARM_FAULT_RUNAWAY, /* constant torque bias on one joint */
    SRT_ARM_FAULT_FREEZE,  /* control loop hangs for duration_ms */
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
    int32_t pad;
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

/* Largest message any Sentinel-RT channel receives. */
#define SRT_MAX_MSG 512

const char *srt_arm_mode_name(int mode);

#endif
