/* STUB for `make qnx-check` only (see ../README.md). */
#pragma once
#include <sys/dispatch.h>
#include <sys/types.h>
/* r/resmgr_msgget.html */
ssize_t resmgr_msgget(resmgr_context_t *const ctp, void *msg, size_t size, size_t offset);
/* r/resmgr_msgread.html */
ssize_t resmgr_msgread(resmgr_context_t *ctp, void *msg, size_t size, size_t offset);
/* r/resmgr_msgwrite.html */
ssize_t resmgr_msgwrite(resmgr_context_t *ctp, const void *msg, size_t size, size_t offset);
