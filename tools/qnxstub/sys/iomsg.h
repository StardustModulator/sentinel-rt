/* STUB for `make qnx-check` only (see ../README.md). NOT the QNX header.
 * Base URL: https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/
 * The docs have no page for <sys/iomsg.h> itself, io_read_t or io_write_t
 * (i/io_read_t.html, i/io_write_t.html are 404s). What is here is what our
 * code and the Resource Manager guide samples use. */
#pragma once
#include <stddef.h>
#include <stdint.h>

/* n/name_attach.html: "message types in the reserved system range 0 to _IO_MAX
 * (0 to 511)" -- the value 511 is stated there. */
#define _IO_MAX 511
/* c/connectattach.html: "an _IO_DUP message (with 0x115 ...)" -- value stated */
#define _IO_DUP 0x115
/* Named in r/resmgr_attach.html and r/resmgr_connect_funcs_t.html; VALUE IS A
 * PLACEHOLDER (only "<= _IO_MAX" is implied, as it is a system message). */
#define _IO_CONNECT 0x100

/* Resource Manager guide samples (read_write_Sample_IO_READ.html,
 * read_write_Sample_IO_WRITE.html):
 *   if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;
 *   _IO_READ_GET_NBYTES(msg), msg->i.nbytes > 0, sizeof(msg->i)
 * Names from there; values, member types and layout are PLACEHOLDERS. */
#define _IO_XTYPE_MASK 0xff
#define _IO_XTYPE_NONE 0
typedef struct {
    struct {
        uint16_t type;
        uint16_t combine_len;
        uint32_t xtype;
        size_t nbytes;
    } i;
} io_read_t;
typedef struct {
    struct {
        uint16_t type;
        uint16_t combine_len;
        uint32_t xtype;
        size_t nbytes;
    } i;
} io_write_t;
#define _IO_READ_GET_NBYTES(msg) ((size_t)((io_read_t *){(msg)})->i.nbytes)
#define _IO_WRITE_GET_NBYTES(msg) ((size_t)((io_write_t *){(msg)})->i.nbytes)

/* Message types that appear only as parameter types in the documented
 * resmgr_io_funcs_t / resmgr_connect_funcs_t (r/resmgr_io_funcs_t.html,
 * r/resmgr_connect_funcs_t.html). Opaque here. */
typedef struct _io_stat io_stat_t;
typedef struct _io_notify io_notify_t;
typedef struct _io_devctl io_devctl_t;
typedef struct _io_pulse io_pulse_t;
typedef struct _io_pathconf io_pathconf_t;
typedef struct _io_lseek io_lseek_t;
typedef struct _io_chmod io_chmod_t;
typedef struct _io_chown io_chown_t;
typedef struct _io_utime io_utime_t;
typedef struct _io_openfd io_openfd_t;
typedef struct _io_fdinfo io_fdinfo_t;
typedef struct _io_lock io_lock_t;
typedef struct _io_space io_space_t;
typedef struct _io_shutdown io_shutdown_t;
typedef struct _io_mmap io_mmap_t;
typedef struct _io_msg io_msg_t;
typedef struct _io_dup io_dup_t;
typedef struct _io_close io_close_t;
typedef struct _io_sync io_sync_t;
typedef struct _io_power io_power_t;
typedef struct _io_acl io_acl_t;
typedef struct _io_open io_open_t;
typedef struct _io_unlink io_unlink_t;
typedef struct _io_rename io_rename_t;
typedef struct _io_rename_extra io_rename_extra_t;
typedef struct _io_mknod io_mknod_t;
typedef struct _io_readlink io_readlink_t;
typedef struct _io_link io_link_t;
typedef struct _io_link_extra io_link_extra_t;
typedef struct _io_mount io_mount_t;
typedef struct _io_mount_extra io_mount_extra_t;
typedef union _resmgr_iomsgs resmgr_iomsgs_t;
