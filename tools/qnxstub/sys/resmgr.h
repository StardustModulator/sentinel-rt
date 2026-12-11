/* STUB for `make qnx-check` only (see ../README.md). NOT the QNX header.
 * Base URL: https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/
 *
 * r/resmgr_attach.html and r/resmgr_io_funcs_t.html: "To correctly define
 * RESMGR_HANDLE_T [RESMGR_OCB_T], #include <sys/iofunc.h> before
 * <sys/resmgr.h>." Modelled here: if <sys/iofunc.h> has not defined them,
 * they default to void (the default itself is a PLACEHOLDER: the docs do not
 * say what it is), and io handlers taking iofunc_ocb_t * then no longer match
 * resmgr_io_funcs_t, so the wrong include order fails `make qnx-check`. */
#pragma once
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#include <sys/neutrino.h>
#include <sys/types.h>

#ifndef RESMGR_HANDLE_T
#define RESMGR_HANDLE_T void
#endif
#ifndef RESMGR_OCB_T
#define RESMGR_OCB_T void
#endif

/* r/resmgr_context_t.html (#include <sys/iofunc.h>, <sys/resmgr.h>):
 * members, types and order as on the page. Note `status` is a long. */
struct _extended_context; /* body on the page references _xendian_context */
struct _resmgr_context {
    rcvid_t rcvid;
    struct _msg_info info;
    resmgr_iomsgs_t *msg;
    dispatch_t *dpp;
    int id;
    struct _extended_context *extra;
    size_t msg_max_size;
    long status;
    size_t offset;
    size_t size;
    iov_t iov[1];
};

/* r/resmgr_connect_funcs_t.html: members as on the page */
typedef struct _resmgr_connect_funcs {
    unsigned nfuncs;
    int (*open)(resmgr_context_t *ctp, io_open_t *msg, RESMGR_HANDLE_T *handle, void *extra);
    int (*unlink)(resmgr_context_t *ctp, io_unlink_t *msg, RESMGR_HANDLE_T *handle, void *reserved);
    int (*rename)(resmgr_context_t *ctp, io_rename_t *msg, RESMGR_HANDLE_T *handle,
                  io_rename_extra_t *extra);
    int (*mknod)(resmgr_context_t *ctp, io_mknod_t *msg, RESMGR_HANDLE_T *handle, void *reserved);
    int (*readlink)(resmgr_context_t *ctp, io_readlink_t *msg, RESMGR_HANDLE_T *handle,
                    void *reserved);
    int (*link)(resmgr_context_t *ctp, io_link_t *msg, RESMGR_HANDLE_T *handle,
                io_link_extra_t *extra);
    int (*unblock)(resmgr_context_t *ctp, io_pulse_t *msg, RESMGR_HANDLE_T *handle,
                   void *reserved);
    int (*mount)(resmgr_context_t *ctp, io_mount_t *msg, RESMGR_HANDLE_T *handle,
                 io_mount_extra_t *extra);
} resmgr_connect_funcs_t;

/* r/resmgr_io_funcs_t.html: members as on the page (8.0 adds read64,
 * write64, notify64, utime64; the guide's io_read sample sets read64 too). */
typedef struct _resmgr_io_funcs {
    unsigned nfuncs;
    int (*read)(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb);
    int (*write)(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb);
    int (*close_ocb)(resmgr_context_t *ctp, void *reserved, RESMGR_OCB_T *ocb);
    int (*stat)(resmgr_context_t *ctp, io_stat_t *msg, RESMGR_OCB_T *ocb);
    int (*notify)(resmgr_context_t *ctp, io_notify_t *msg, RESMGR_OCB_T *ocb);
    int (*devctl)(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb);
    int (*unblock)(resmgr_context_t *ctp, io_pulse_t *msg, RESMGR_OCB_T *ocb);
    int (*pathconf)(resmgr_context_t *ctp, io_pathconf_t *msg, RESMGR_OCB_T *ocb);
    int (*lseek)(resmgr_context_t *ctp, io_lseek_t *msg, RESMGR_OCB_T *ocb);
    int (*chmod)(resmgr_context_t *ctp, io_chmod_t *msg, RESMGR_OCB_T *ocb);
    int (*chown)(resmgr_context_t *ctp, io_chown_t *msg, RESMGR_OCB_T *ocb);
    int (*utime)(resmgr_context_t *ctp, io_utime_t *msg, RESMGR_OCB_T *ocb);
    int (*openfd)(resmgr_context_t *ctp, io_openfd_t *msg, RESMGR_OCB_T *ocb);
    int (*fdinfo)(resmgr_context_t *ctp, io_fdinfo_t *msg, RESMGR_OCB_T *ocb);
    int (*lock)(resmgr_context_t *ctp, io_lock_t *msg, RESMGR_OCB_T *ocb);
    int (*space)(resmgr_context_t *ctp, io_space_t *msg, RESMGR_OCB_T *ocb);
    int (*shutdown)(resmgr_context_t *ctp, io_shutdown_t *msg, RESMGR_OCB_T *ocb);
    int (*mmap)(resmgr_context_t *ctp, io_mmap_t *msg, RESMGR_OCB_T *ocb);
    int (*msg)(resmgr_context_t *ctp, io_msg_t *msg, RESMGR_OCB_T *ocb);
    int (*check_msg)(resmgr_context_t const *ctp, resmgr_iomsgs_t const *msg, _Bool combine,
                     RESMGR_OCB_T const *ocb);
    int (*dup)(resmgr_context_t *ctp, io_dup_t *msg, RESMGR_OCB_T *ocb);
    int (*close_dup)(resmgr_context_t *ctp, io_close_t *msg, RESMGR_OCB_T *ocb);
    int (*lock_ocb)(resmgr_context_t *ctp, void *reserved, RESMGR_OCB_T *ocb);
    int (*unlock_ocb)(resmgr_context_t *ctp, void *reserved, RESMGR_OCB_T *ocb);
    int (*sync)(resmgr_context_t *ctp, io_sync_t *msg, RESMGR_OCB_T *ocb);
    int (*power)(resmgr_context_t *ctp, io_power_t *msg, RESMGR_OCB_T *ocb);
    int (*acl)(resmgr_context_t *ctp, io_acl_t *msg, RESMGR_OCB_T *ocb);
    int (*pause)(resmgr_context_t *ctp, void *reserved, RESMGR_OCB_T *ocb);
    int (*unpause)(resmgr_context_t *ctp, io_pulse_t *msg, RESMGR_OCB_T *ocb);
    int (*read64)(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb);
    int (*write64)(resmgr_context_t *ctp, io_write_t *msg, RESMGR_OCB_T *ocb);
    int (*notify64)(resmgr_context_t *ctp, io_notify_t *msg, RESMGR_OCB_T *ocb);
    int (*utime64)(resmgr_context_t *ctp, io_utime_t *msg, RESMGR_OCB_T *ocb);
} resmgr_io_funcs_t;

/* PLACEHOLDER values: i/iofunc_func_init.html says you "typically" pass these;
 * here they are the member counts of the two tables above. */
#define _RESMGR_CONNECT_NFUNCS 8u
#define _RESMGR_IO_NFUNCS 33u

/* r/resmgr_attach.html: "usually, _FTYPE_ANY". The enum's header and values
 * are not stated: PLACEHOLDER. */
enum _file_type { _FTYPE_ANY = 0 };

/* r/resmgr_attach.html (#include <sys/iofunc.h>, <sys/resmgr.h>,
 * <sys/dispatch.h>; needs PROCMGR_AID_PATHSPACE) */
int resmgr_attach(dispatch_t *dpp, resmgr_attr_t *attr, const char *path, enum _file_type file_type,
                  unsigned flags, const resmgr_connect_funcs_t *connect_funcs,
                  const resmgr_io_funcs_t *io_funcs, RESMGR_HANDLE_T *handle);
/* r/resmgr_msgget.html (#include <sys/resmgr.h>) */
ssize_t resmgr_msgget(resmgr_context_t *const ctp, void *msg, size_t size, size_t offset);
/* r/resmgr_msgread.html */
ssize_t resmgr_msgread(resmgr_context_t *ctp, void *msg, size_t size, size_t offset);
/* r/resmgr_msgwrite.html */
ssize_t resmgr_msgwrite(resmgr_context_t *ctp, const void *msg, size_t size, size_t offset);

/* r/_resmgr_nparts.html: "#define _RESMGR_NPARTS( int num ) ...", returns
 * "The negative of num". */
#define _RESMGR_NPARTS(num) (-(int){(num)})

/* Guide samples: "_IO_SET_READ_NBYTES(ctp, nbytes)" / "_IO_SET_WRITE_NBYTES"
 * store nbytes in the context ("the library takes this nbytes and passes it
 * as the second parameter to MsgReplyv()", i.e. ctp->status).
 * i/_io_set_read_nbytes.html and i/_io_set_write_nbytes.html are 404s, so the
 * header is not documented: PLACEHOLDER location. */
#define _IO_SET_READ_NBYTES(ctp, nbytes) ((void)(((resmgr_context_t *){(ctp)})->status = (long)(nbytes)))
#define _IO_SET_WRITE_NBYTES(ctp, nbytes)                                                          \
    ((void)(((resmgr_context_t *){(ctp)})->status = (long)(nbytes)))
