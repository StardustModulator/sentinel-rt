/* STUB for `make qnx-check` only (see ../README.md). NOT the QNX header.
 * Base URL: https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/
 *
 * <sys/iofunc.h> must provide resmgr_context_t, io_read_t and io_write_t:
 * i/iofunc_read_verify.html declares iofunc_read_verify(resmgr_context_t *,
 * io_read_t *, iofunc_ocb_t *, int *) with only "#include <sys/iofunc.h>".
 * And it must set RESMGR_HANDLE_T / RESMGR_OCB_T before <sys/resmgr.h> is
 * read (r/resmgr_attach.html note). Hence: define them, then include
 * <sys/resmgr.h>. */
#pragma once
#include <pthread.h>
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#include <sys/stat.h>
#include <sys/types.h>

/* "IOFUNC_MOUNT_T manifest" / "IOFUNC_ATTR_T manifest" (i/iofunc_attr_t.html,
 * i/iofunc_ocb_t.html): redefinable by the resource manager. */
#ifndef IOFUNC_MOUNT_T
#define IOFUNC_MOUNT_T struct _iofunc_mount
#endif
#ifndef IOFUNC_ATTR_T
#define IOFUNC_ATTR_T struct _iofunc_attr
#endif
#ifndef IOFUNC_OCB_T
#define IOFUNC_OCB_T struct _iofunc_ocb
#endif
#ifndef RESMGR_HANDLE_T
#define RESMGR_HANDLE_T IOFUNC_ATTR_T
#endif
#ifndef RESMGR_OCB_T
#define RESMGR_OCB_T IOFUNC_OCB_T
#endif

/* i/iofunc_attr_t.html: members, types and order as on the page for the
 * 64-bit-offset case (_IOFUNC_OFFSET_BITS unset/64, __OFF_BITS__ 64). */
typedef struct _iofunc_attr {
    IOFUNC_MOUNT_T *mount;
    struct _iofunc_mmap_list *mmap_list;
    struct _iofunc_lock_list *lock_list;
    void *acl;
    union {
        void *lockobj;
        pthread_mutex_t lock;
    };
    uint32_t flags; /* IOFUNC_ATTR_* */
    uint16_t count;
    uint16_t rcount;
    uint16_t wcount;
    uint16_t rlocks;
    uint16_t wlocks;
    uint16_t reserved;
    off_t nbytes;
    ino_t inode;
    uid_t uid;
    gid_t gid;
    time_t mtime;
    time_t atime;
    time_t ctime;
    mode_t mode;
    nlink_t nlink;
    dev_t rdev;
    unsigned mtime_ns;
    unsigned atime_ns;
    unsigned ctime_ns;
} iofunc_attr_t;

/* i/iofunc_ocb_t.html: members, types and order as on the page (64-bit
 * offsets). */
typedef struct _iofunc_ocb {
    IOFUNC_ATTR_T *attr;
    int32_t ioflag;
    off_t offset;
    uint16_t sflag;
    uint16_t flags;
    void *reserved;
} iofunc_ocb_t;

/* Flag names from i/iofunc_attr_t.html ("flags ... a combination of the
 * following"); VALUES ARE PLACEHOLDERS. */
#define IOFUNC_ATTR_ATIME 0x00000002u
#define IOFUNC_ATTR_CTIME 0x00000004u
#define IOFUNC_ATTR_MTIME 0x00000008u

#include <sys/resmgr.h>

struct _client_info; /* opaque here */

/* i/iofunc_func_init.html */
void iofunc_func_init(unsigned nconnect, resmgr_connect_funcs_t *connect, unsigned nio,
                      resmgr_io_funcs_t *io);
/* i/iofunc_attr_init.html: "void iofunc_attr_init_sized(...)" plus
 * "#define iofunc_attr_init(attr, mode, dattr, info) ..." (body not shown;
 * this expansion is a PLACEHOLDER). i/iofunc_attr_init_sized.html is a 404. */
void iofunc_attr_init_sized(iofunc_attr_t *attr, mode_t mode, iofunc_attr_t *dattr,
                            struct _client_info *info, size_t size);
#define iofunc_attr_init(attr, mode, dattr, info)                                                  \
    iofunc_attr_init_sized((attr), (mode), (dattr), (info), sizeof(iofunc_attr_t))
/* i/iofunc_read_verify.html */
int iofunc_read_verify(resmgr_context_t *ctp, io_read_t *msg, iofunc_ocb_t *ocb, int *nonblock);
/* i/iofunc_write_verify.html */
int iofunc_write_verify(resmgr_context_t *ctp, io_write_t *msg, iofunc_ocb_t *ocb, int *nonblock);
