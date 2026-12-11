/* STUB for `make qnx-check` only (see ../README.md). NOT the QNX header.
 *
 * Every declaration below cites its QNX SDP 8.0 C Library Reference page,
 * relative to
 *   https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/
 * Each of those pages gives "#include <sys/neutrino.h>" and "Library: libc".
 * Prototypes, struct member names/types/order are transcribed; constant
 * VALUES are placeholders unless a comment says the page states them.
 *
 * Deliberately not here: EOK (<errno.h>, e/errno.html), struct sigevent and
 * the SIGEV_* macros (<sys/siginfo.h>, s/sigevent.html), name_*() and
 * dispatch_*() (<sys/dispatch.h>). Code that relies on <sys/neutrino.h> for
 * those fails `make qnx-check`. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <time.h>

struct sigevent; /* TimerTimeout() takes a pointer; the type is in <sys/siginfo.h> */

/* PLACEHOLDER width: the pages use rcvid_t (m/msgreceive.html) without
 * defining it. */
typedef int64_t rcvid_t;
typedef int32_t ssize32_t; /* named in m/_msg_info.html */
typedef int64_t ssize64_t; /* named in m/_msg_info.html */

/* p/_pulse.html (note: m/_pulse.html is a 404):
 *   uint16_t type; uint16_t subtype; int8_t code; uint8_t zero[3];
 *   union sigval value; int32_t scoid;
 * The page's union sigval has sival_int, sival_ptr, sival_long, sival_ulong.
 * glibc's union sigval (which the host <signal.h> fixes) lacks the last two,
 * so the stub gives `value` an equivalent union of its own. */
union qnxstub_pulse_sigval {
    int sival_int;
    void *sival_ptr;
    long sival_long;
    unsigned long sival_ulong;
};
struct _pulse {
    uint16_t type;    /* _PULSE_TYPE (0) */
    uint16_t subtype; /* _PULSE_SUBTYPE (0) */
    int8_t code;      /* negative codes are reserved for the OS */
    uint8_t zero[3];
    union qnxstub_pulse_sigval value;
    int32_t scoid;
};
#define _PULSE_TYPE 0    /* value stated on p/_pulse.html */
#define _PULSE_SUBTYPE 0 /* value stated on p/_pulse.html */

/* m/_msg_info.html: _msg_info is _msg_info64 when __PTR_BITS__ > 32.
 * Member order of _msg_info64 as on the page (priority/flags come BEFORE
 * msglen there, unlike _msg_info32). The page names the trailing member
 * `reserved` a second time; renamed here so the struct compiles. */
struct _msg_info64 {
    uint32_t reserved[2];
    pid_t pid;
    int32_t tid;
    int32_t chid;
    int32_t scoid;
    int32_t coid;
    int16_t priority;
    int16_t flags; /* _NTO_MI_UNBLOCK_REQ, ... */
    ssize64_t msglen;
    ssize64_t srcmsglen;
    ssize64_t dstmsglen;
    uint32_t type_id;
    uint32_t reserved_tail;
};
#define _msg_info _msg_info64
#define _server_info _msg_info

/* Kernel pulse codes: names from c/channelcreate.html and p/_pulse.html
 * ("QNX OS reserves the negative codes"); exact VALUES are placeholders. */
#define _PULSE_CODE_UNBLOCK (-32)     /* value = rcvid of the blocked client */
#define _PULSE_CODE_DISCONNECT (-33)  /* "No value defined"; ConnectDetach(scoid) */
#define _PULSE_CODE_THREADDEATH (-34) /* value = tid */
#define _PULSE_CODE_COIDDEATH (-35)   /* value = coid attached to a destroyed channel */
/* range for user pulses (m/msgsendpulse.html, s/sigevent.html); placeholder
 * values, but code is an int8_t so user codes are 0..127 */
#define _PULSE_CODE_MINAVAIL 0
#define _PULSE_CODE_MAXAVAIL 127

/* c/connectattach.html, n/name_open.html: names only, values placeholders */
#define _NTO_SIDE_CHANNEL 0x40000000
#define _NTO_COF_CLOEXEC 0x0001
#define _NTO_COF_NOEVENT 0x0002
/* c/channelcreate.html: names only, values placeholders */
#define _NTO_CHF_UNBLOCK 0x0002
#define _NTO_CHF_DISCONNECT 0x0004
#define _NTO_CHF_COID_DISCONNECT 0x0040
#define _NTO_CHF_PRIVATE 0x0100
/* m/_msg_info.html: name only */
#define _NTO_MI_UNBLOCK_REQ 0x0100
/* t/timertimeout.html: names only, values placeholders */
#define _NTO_TIMEOUT_SEND (1u << 1)
#define _NTO_TIMEOUT_RECEIVE (1u << 2)
#define _NTO_TIMEOUT_REPLY (1u << 3)

/* m/msgreceive.html */
rcvid_t MsgReceive(int chid, void *msg, size_t bytes, struct _msg_info *info);
rcvid_t MsgReceive_r(int chid, void *msg, size_t bytes, struct _msg_info *info);
/* m/msgreceivepulse.html */
int MsgReceivePulse(int chid, void *pulse, size_t bytes, struct _msg_info *info);
/* m/msgreply.html */
int MsgReply(rcvid_t rcvid, long status, const void *msg, size_t bytes);
/* m/msgerror.html (error -1 only while handling an unblock pulse) */
int MsgError(rcvid_t rcvid, int error);
/* m/msgsend.html */
long MsgSend(int coid, const void *smsg, size_t sbytes, void *rmsg, size_t rbytes);
/* m/msgsendpulse.html: value is a long in 8.0 */
int MsgSendPulse(int coid, int priority, int code, long value);
/* m/msgread.html */
ssize_t MsgRead(rcvid_t rcvid, void *msg, size_t bytes, size_t offset);
/* t/timertimeout.html */
int TimerTimeout(clockid_t id, uint32_t flags, const struct sigevent *notify, const uint64_t *ntime,
                 uint64_t *otime);
/* c/connectattach.html: first argument is reserved (0) in 8.0 */
int ConnectAttach(uint32_t reserved, pid_t pid, int chid, unsigned index, int flags);
/* c/connectdetach.html */
int ConnectDetach(int coid);
/* c/channelcreate.html */
int ChannelCreate(unsigned flags);
