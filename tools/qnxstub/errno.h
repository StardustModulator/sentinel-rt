/* STUB for `make qnx-check` only (see README.md). Wraps the host <errno.h>
 * and adds what QNX 8.0 documents in it.
 * Doc: https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/e/errno.html
 * ("EOK  0  No error" in the errno table; synopsis #include <errno.h>). */
#pragma once
#include_next <errno.h>

#define EOK 0 /* value documented on e/errno.html */
