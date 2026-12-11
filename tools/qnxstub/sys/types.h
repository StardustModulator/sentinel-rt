/* STUB for `make qnx-check` only (see ../README.md). Wraps the host
 * <sys/types.h> and adds the QNX iov_t / SETIOV() that the docs place here.
 * Doc: https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/s/setiov.html
 *   #include <sys/types.h>, #include <unistd.h>
 *   void SETIOV(iov_t *msg, void *addr, size_t len);
 *   void SETIOV_CONST(iov_t *msg, const void *addr, size_t len);
 * PLACEHOLDER: iov_t's definition (i/iov_t.html is a 404); the host struct
 * iovec stands in for it. */
#pragma once
#include_next <sys/types.h>
#include <bits/types/struct_iovec.h>

typedef struct iovec iov_t; /* placeholder layout */
/* argument types checked like the documented "function" signature */
#define SETIOV(msg, addr, len)                                                                     \
    ((void)((iov_t *){(msg)}->iov_base = (void *){(addr)}), (void)((msg)->iov_len = (size_t)(len)))
#define SETIOV_CONST(msg, addr, len)                                                               \
    ((void)((iov_t *){(msg)}->iov_base = (void *)(const void *){(addr)}),                          \
     (void)((msg)->iov_len = (size_t)(len)))
