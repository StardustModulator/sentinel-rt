/* STUB for `make qnx-check` only (see ../README.md). Prototypes from the QNX
 * SDP 8.0 library reference; structures are placeholders. */
#pragma once
#include <sys/neutrino.h>
#include <sys/uio.h>

typedef struct _dispatch dispatch_t;
/* n/name_attach.html */
typedef struct _name_attach {
    dispatch_t *dpp;
    int chid;
    int mntid;
    int zero[2];
} name_attach_t;
name_attach_t *name_attach(dispatch_t *dpp, const char *path, unsigned flags);
int name_detach(name_attach_t *attach, unsigned flags);
/* n/name_open.html, n/name_close.html */
int name_open(const char *name, int flags);
int name_close(int coid);

typedef struct {
    unsigned flags;
    unsigned nparts_max;
    size_t msg_max_size;
} resmgr_attr_t;
typedef struct _resmgr_context {
    rcvid_t rcvid;
    int status;
    struct iovec iov[1];
} resmgr_context_t;
typedef resmgr_context_t dispatch_context_t;
/* d/dispatch_create.html (needs PROCMGR_AID_PUBLIC_CHANNEL) */
dispatch_t *dispatch_create(void);
/* d/dispatch_context_alloc.html, r/resmgr_context_alloc.html */
dispatch_context_t *dispatch_context_alloc(dispatch_t *dpp);
resmgr_context_t *resmgr_context_alloc(dispatch_t *dpp);
/* d/dispatch_block.html, d/dispatch_handler.html */
dispatch_context_t *dispatch_block(dispatch_context_t *ctp);
int dispatch_handler(dispatch_context_t *ctp);

#define SETIOV(iov, a, n) ((iov)->iov_base = (void *)(a), (iov)->iov_len = (n))
/* r/_resmgr_nparts.html: returns the negative of num */
#define _RESMGR_NPARTS(n) (-(n))
