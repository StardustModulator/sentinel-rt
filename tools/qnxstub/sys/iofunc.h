/* STUB for `make qnx-check` only (see ../README.md). Prototypes from the QNX
 * SDP 8.0 library reference; structures and values are placeholders. */
#pragma once
#include <sys/dispatch.h>
#include <sys/iomsg.h>
#include <sys/resmgr.h>
#include <sys/stat.h>

typedef struct _iofunc_attr {
    unsigned flags;
    off_t nbytes;
} iofunc_attr_t;
typedef struct _iofunc_ocb {
    iofunc_attr_t *attr;
    off_t offset;
} iofunc_ocb_t;
#define RESMGR_OCB_T iofunc_ocb_t
#define RESMGR_HANDLE_T iofunc_attr_t
struct _client_info;
typedef struct {
    struct {
        uint16_t type, combine_len;
        uint32_t xtype;
        size_t nbytes;
    } i;
} io_read_t;
typedef struct {
    struct {
        uint16_t type, combine_len;
        uint32_t xtype;
        size_t nbytes;
    } i;
} io_write_t;
typedef struct {
    unsigned nfuncs;
} resmgr_connect_funcs_t;
typedef struct {
    unsigned nfuncs;
    int (*read)(resmgr_context_t *, io_read_t *, RESMGR_OCB_T *);
    int (*write)(resmgr_context_t *, io_write_t *, RESMGR_OCB_T *);
} resmgr_io_funcs_t;
enum _file_type { _FTYPE_ANY = 0 };
#define _RESMGR_CONNECT_NFUNCS 8
#define _RESMGR_IO_NFUNCS 32
#define IOFUNC_ATTR_ATIME 0x1
#define IOFUNC_ATTR_MTIME 0x2
#define IOFUNC_ATTR_CTIME 0x4
#define _IO_READ_GET_NBYTES(m) ((m)->i.nbytes)
#define _IO_WRITE_GET_NBYTES(m) ((m)->i.nbytes)
#define _IO_SET_READ_NBYTES(c, n) ((c)->status = (int)(n))
#define _IO_SET_WRITE_NBYTES(c, n) ((c)->status = (int)(n))

/* i/iofunc_func_init.html */
void iofunc_func_init(unsigned nconnect, resmgr_connect_funcs_t *connect, unsigned nio,
                      resmgr_io_funcs_t *io);
/* i/iofunc_attr_init.html: iofunc_attr_init(attr, mode, dattr, info) is a macro
 * over iofunc_attr_init_sized() */
void iofunc_attr_init_sized(iofunc_attr_t *attr, mode_t mode, iofunc_attr_t *dattr,
                            struct _client_info *info, size_t size);
#define iofunc_attr_init(attr, mode, dattr, info)                                              \
    iofunc_attr_init_sized((attr), (mode), (dattr), (info), sizeof(iofunc_attr_t))
/* i/iofunc_read_verify.html, i/iofunc_write_verify.html */
int iofunc_read_verify(resmgr_context_t *ctp, io_read_t *msg, iofunc_ocb_t *ocb, int *nonblock);
int iofunc_write_verify(resmgr_context_t *ctp, io_write_t *msg, iofunc_ocb_t *ocb, int *nonblock);
/* r/resmgr_attach.html (needs PROCMGR_AID_PATHSPACE) */
int resmgr_attach(dispatch_t *dpp, resmgr_attr_t *attr, const char *path, enum _file_type file_type,
                  unsigned flags, const resmgr_connect_funcs_t *connect_funcs,
                  const resmgr_io_funcs_t *io_funcs, RESMGR_HANDLE_T *handle);
