/* STUB for `make qnx-check` only (see ../README.md). Prototypes transcribed
 * from the QNX SDP 8.0 C library reference; layouts and values are placeholders.
 * https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/... */
#pragma once
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <time.h>

#define EOK 0
typedef int64_t rcvid_t; /* placeholder width; MsgReceive returns rcvid_t (m/msgreceive.html) */

/* m/_pulse.html: type, subtype, code (negative = OS), value (union sigval), scoid */
struct _pulse {
    uint16_t type;
    uint16_t subtype;
    int8_t code;
    uint8_t zero[3];
    union sigval value;
    int32_t scoid;
};
/* m/_msg_info.html (macro for _msg_info64 on 64-bit) */
struct _msg_info {
    uint32_t reserved[2];
    pid_t pid;
    int32_t tid, chid, scoid, coid;
    int64_t msglen, srcmsglen, dstmsglen; /* ssize64_t */
    int16_t priority, flags;
    uint32_t type_id;
};

#define _PULSE_CODE_UNBLOCK (-32)    /* value = rcvid of the REPLY-blocked client */
#define _PULSE_CODE_DISCONNECT (-33) /* ConnectDetach(scoid) required */
#define _PULSE_CODE_THREADDEATH (-34)
#define _PULSE_CODE_COIDDEATH (-35)  /* value = coid whose server channel went away */
#define _PULSE_CODE_MINAVAIL 0
#define _PULSE_CODE_MAXAVAIL 127
#define _NTO_SIDE_CHANNEL 0x40000000
#define _NTO_COF_CLOEXEC 0x0001
#define _NTO_COF_NOEVENT 0x0002
#define _NTO_CHF_UNBLOCK 0x0002
#define _NTO_CHF_DISCONNECT 0x0004
#define _NTO_CHF_COID_DISCONNECT 0x0040
#define _NTO_CHF_PRIVATE 0x0100
#define _NTO_TIMEOUT_SEND (1u << 1)
#define _NTO_TIMEOUT_RECEIVE (1u << 2)
#define _NTO_TIMEOUT_REPLY (1u << 3)

/* m/msgreceive.html */
rcvid_t MsgReceive(int chid, void *msg, size_t bytes, struct _msg_info *info);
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

/* s/sigevent.html: SIGEV_PULSE_INT_INIT(event, coid, priority, code, value),
 * stores value in sival_int */
#define SIGEV_PULSE_INT_INIT(e, c, p, cd, v)                                                   \
    ((void)(struct sigevent *){(e)}, (void)(int){(c)}, (void)(short){(p)},                     \
     (void)(short){(cd)}, (void)(int){(v)})
#define SIGEV_PULSE_INIT(e, c, p, cd, v) SIGEV_PULSE_INT_INIT(e, c, p, cd, v)
