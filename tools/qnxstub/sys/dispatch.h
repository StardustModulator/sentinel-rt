/* STUB for `make qnx-check` only (see ../README.md). NOT the QNX header.
 * Base URL: https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/
 * The name_*(), dispatch_*() and resmgr_context_alloc() pages all give
 *   #include <sys/iofunc.h>
 *   #include <sys/dispatch.h>
 * and "Library: libc". The n/name_attach.html example includes only
 * <sys/dispatch.h> and still uses MsgReceive(), ConnectDetach(), MsgError(),
 * struct _pulse, _PULSE_CODE_* and _IO_MAX, so <sys/dispatch.h> must bring in
 * <sys/neutrino.h> and <sys/iomsg.h>: hence the two includes below. It does
 * NOT bring in <sys/resmgr.h> here, so that including <sys/resmgr.h> before
 * <sys/iofunc.h> breaks the build, as the docs warn it does on QNX. */
#pragma once
#include <sys/iomsg.h>
#include <sys/neutrino.h>
#include <sys/types.h>

typedef struct _dispatch dispatch_t; /* opaque */
/* PLACEHOLDER: the real dispatch_context_t is a union (d/dispatch_context_t.html
 * is a 404). Opaque here: the docs only ever pass it by pointer. Being a
 * distinct type from resmgr_context_t, mixing the two needs a cast, as it
 * would on QNX unless the real headers say otherwise. */
typedef union _dispatch_context dispatch_context_t;
typedef struct _resmgr_context resmgr_context_t; /* body in <sys/resmgr.h> */

/* n/name_attach.html: struct as on the page */
typedef struct _name_attach {
    dispatch_t *dpp;
    int chid;
    int mntid;
    int zero[2];
} name_attach_t;
name_attach_t *name_attach(dispatch_t *dpp, const char *path, unsigned flags);
/* n/name_detach.html */
int name_detach(name_attach_t *attach, unsigned flags);
/* n/name_open.html */
int name_open(const char *name, int flags);
/* n/name_close.html */
int name_close(int coid);

/* r/resmgr_attach.html: struct as on the page; its flags are "defined in
 * <sys/dispatch.h>" (RESMGR_FLAG_ATTACH_LOCAL, ...; values not stated). */
typedef struct _resmgr_attr {
    unsigned flags;
    unsigned nparts_max;
    size_t msg_max_size;
    int (*other_func)(resmgr_context_t *, void *msg);
    unsigned reserved[4];
} resmgr_attr_t;

/* d/dispatch_create.html (needs PROCMGR_AID_PUBLIC_CHANNEL) */
dispatch_t *dispatch_create(void);
/* d/dispatch_context_alloc.html */
dispatch_context_t *dispatch_context_alloc(dispatch_t *dpp);
/* r/resmgr_context_alloc.html ("simply calls dispatch_context_alloc()") */
resmgr_context_t *resmgr_context_alloc(dispatch_t *dpp);
/* d/dispatch_block.html */
dispatch_context_t *dispatch_block(dispatch_context_t *ctp);
/* d/dispatch_handler.html */
int dispatch_handler(dispatch_context_t *ctp);
