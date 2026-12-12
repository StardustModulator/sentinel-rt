/*
 * sentinel-dev (QNX 8.0): the /dev/sentinel resource manager.
 *
 *   cat /dev/sentinel                  status text from the sentinel
 *   echo estop > /dev/sentinel         operator E-stop   (also: reset, hold)
 *
 * Classic iofunc/dispatch resource manager: resmgr_attach() registers the
 * path with procnto, the default iofunc handlers do open/close/stat/perms,
 * and io_read / io_write are overridden. Commands are forwarded to the
 * sentinel with MsgSend (via ctl_request), so the resource manager holds no
 * safety state itself and can crash without affecting the supervisor.
 *
 * Checked against the QNX 8.0 library reference and the Resource Manager
 * guide's sample io_read / io_write handlers (docs/qnx-api-review.md). Built
 * with qcc 12.2.0 (gcc_ntox86_64, QNX SDP 8.0). resmgr_attach() needs PROCMGR_AID_PATHSPACE and
 * dispatch_create() PROCMGR_AID_PUBLIC_CHANNEL: run it as root.
 */
#ifdef __QNXNTO__

/* Must come before <sys/resmgr.h> (pulled in by <sys/dispatch.h>), which
 * otherwise defines RESMGR_OCB_T as void and the handlers cannot use
 * ocb->offset / ocb->attr. Found by the first real qcc build (QNX SDP 8.0). */
struct _iofunc_ocb;
#define RESMGR_OCB_T struct _iofunc_ocb

#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/neutrino.h>
#include <sys/resmgr.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ctl_client.h"
#include "sentinel_core.h"
#include "srt_util.h"

#define WHO "sentinel-dev"
#define DEV_PATH "/dev/sentinel"

static resmgr_connect_funcs_t connect_funcs;
static resmgr_io_funcs_t io_funcs;
static iofunc_attr_t attr;

/* Status snapshot taken when a reader starts at offset 0, so a `cat` that
 * reads in several chunks sees one consistent text. */
static char status_buf[SRT_STATUS_TEXT_MAX];
static size_t status_len;

static void refresh_status(void)
{
    srt_status_reply_t r;
    if (ctl_request(SRT_CMD_NONE, &r, 200) == 0)
        snprintf(status_buf, sizeof status_buf, "%s", r.text);
    else
        snprintf(status_buf, sizeof status_buf, "state: UNREACHABLE\n");
    status_len = strlen(status_buf);
}

/* Presence: a status query every 500 ms, tagged SRT_CLIENT_DEV_RESMGR, so the
 * sentinel can report in its telemetry that /dev/sentinel is being served
 * (between `cat`s the resource manager would otherwise never talk to it). */
static void *presence_thread(void *arg)
{
    (void)arg;
    for (;;) {
        srt_status_reply_t r;
        (void)ctl_request(SRT_CMD_NONE, &r, 200);
        usleep(500 * 1000);
    }
    return NULL;
}

static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (status != EOK)
        return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;

    if (ocb->offset == 0)
        refresh_status();
    size_t off = (size_t)ocb->offset;
    size_t left = off < status_len ? status_len - off : 0;
    size_t nbytes = _IO_READ_GET_NBYTES(msg);
    if (nbytes > left)
        nbytes = left;

    /* as in the guide's sample: MsgSend() returns what _IO_SET_READ_NBYTES
     * set; the data goes back as ctp->iov[0] (nparts_max = 1) */
    _IO_SET_READ_NBYTES(ctp, nbytes);
    if (nbytes > 0) {
        SETIOV(ctp->iov, status_buf + off, nbytes);
        ocb->offset += (off_t)nbytes;
        ocb->attr->flags |= IOFUNC_ATTR_ATIME;
        return _RESMGR_NPARTS(1);
    }
    return _RESMGR_NPARTS(0); /* EOF */
}

static int io_write(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb)
{
    int status = iofunc_write_verify(ctp, msg, ocb, NULL);
    if (status != EOK)
        return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE)
        return ENOSYS;

    size_t nbytes = _IO_WRITE_GET_NBYTES(msg);
    /* The guide's sample io_write: "Filter out malicious write requests that
     * attempt to write more data than they provide in the message."
     * (Same test, done in signed arithmetic so a short message cannot wrap.) */
    int64_t avail =
        (int64_t)ctp->info.srcmsglen - (int64_t)ctp->offset - (int64_t)sizeof(io_write_t);
    if (avail < 0 || (uint64_t)nbytes > (uint64_t)avail)
        return EBADMSG;
    char buf[64];
    size_t n = nbytes < sizeof buf - 1 ? nbytes : sizeof buf - 1;
    /* The data follows the io_write header; resmgr_msgget() copies what is
     * already in the receive buffer and MsgRead()s the rest (the docs prefer
     * it to resmgr_msgread()). It returns the number of bytes copied. */
    ssize_t got = resmgr_msgget(ctp, buf, n, sizeof(msg->i));
    if (got == -1)
        return errno;
    buf[(size_t)got < n ? (size_t)got : n] = '\0';

    int cmd = ctl_parse(buf);
    if (cmd <= 0)
        return EINVAL; /* only estop | reset | hold are writable */
    srt_status_reply_t r;
    int rc = ctl_request((srt_cmd_t)cmd, &r, 500);
    if (rc != 0)
        return EIO; /* sentinel unreachable */
    if (r.result == -EBUSY)
        return EBUSY; /* RESET refused: stop-level condition still active */
    srt_log(WHO, "%s -> state %s", buf, srt_state_name((srt_state_t)r.state));

    _IO_SET_WRITE_NBYTES(ctp, nbytes);
    ocb->attr->flags |= IOFUNC_ATTR_MTIME | IOFUNC_ATTR_CTIME;
    return _RESMGR_NPARTS(0); /* the guide's sample: success, no reply data */
}

int main(int argc, char **argv)
{
    (void)argv;
    if (argc > 1) {
        fprintf(stderr, "usage: sentinel-dev   (registers " DEV_PATH ")\n");
        return 2;
    }
    dispatch_t *dpp = dispatch_create();
    if (!dpp) {
        srt_log(WHO, "dispatch_create: %s", strerror(errno));
        return 1;
    }
    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof rattr);
    rattr.nparts_max = 1;
    rattr.msg_max_size = 2048;

    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
    io_funcs.read = io_read;
    io_funcs.read64 = io_read; /* as in the QNX 8.0 guide's sample io_read */
    io_funcs.write = io_write;
    iofunc_attr_init(&attr, S_IFCHR | 0666, NULL, NULL);
    attr.nbytes = 0;

    if (resmgr_attach(dpp, &rattr, DEV_PATH, _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &attr) ==
        -1) {
        srt_log(WHO, "resmgr_attach %s: %s (needs root / PROCMGR_AID_PATHSPACE)", DEV_PATH,
                strerror(errno));
        return 1;
    }
    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    if (!ctp) {
        srt_log(WHO, "dispatch_context_alloc: %s", strerror(errno));
        return 1;
    }
    ctl_set_client_kind(SRT_CLIENT_DEV_RESMGR);
    pthread_t presence;
    if (pthread_create(&presence, NULL, presence_thread, NULL) == 0)
        pthread_detach(presence);
    srt_pidfile_write("sentinel-dev");
    srt_log(WHO, "serving " DEV_PATH);
    for (;;) {
        dispatch_context_t *next = dispatch_block(ctp);
        if (!next) {
            if (errno == EINTR)
                continue;
            srt_log(WHO, "dispatch_block: %s", strerror(errno));
            break;
        }
        ctp = next;
        dispatch_handler(ctp);
    }
    srt_pidfile_remove("sentinel-dev");
    return 1;
}

#else
typedef int resmgr_qnx_unused_t;
#endif
