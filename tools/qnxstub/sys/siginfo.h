/* STUB for `make qnx-check` only (see ../README.md).
 * Doc: https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/s/sigevent.html
 *   "#include <sys/siginfo.h>": union sigval, struct sigevent, SIGEV_* macros.
 * (s/sigev_pulse_init.html and s/sigev_pulse_int_init.html are 404s; the
 * macros are documented on the sigevent page only.)
 *
 * struct sigevent and union sigval come from the HOST <signal.h> here: their
 * QNX layouts (sigev_coid, sigev_priority, sigev_code, sival_long) are on the
 * page but cannot replace glibc's definitions in the same translation unit.
 * Code that touches sigevent members directly is therefore NOT checked; ours
 * only uses the SIGEV_*_INIT() macros. */
#pragma once
#include <signal.h>

/* Names documented on s/sigevent.html; VALUES ARE PLACEHOLDERS. */
#define SIGEV_PULSE 4                      /* QNX extension: send a pulse */
#define SIGEV_UNBLOCK 5                    /* QNX extension */
#define SIGEV_PULSE_PRIO_INHERIT (-1)      /* "run at the initial priority of the process" */
#define SIGEV_FLAG_SIVAL_INT 0x20000000    /* set by the SIGEV_*_INT_INIT() macros */

/* SIGEV_PULSE fields per the page: int sigev_coid, short sigev_priority,
 * short sigev_code, int sival_int / void *sival_ptr. The stub macros only
 * type-check their arguments against those member types (a struct passed by
 * value, a pointer as coid, ... fail to compile); they store nothing. */
#define QNXSTUB_SIGEV_PULSE_ARGS(e, coid, prio, code)                                            \
    (void)(struct sigevent *){(e)}, (void)(int){(coid)}, (void)(short){(prio)},                    \
        (void)(short){(code)}

/* "SIGEV_PULSE_INT_INIT(&event, coid, priority, code, value): Store the value
 * in sigev_value.sival_int and set the SIGEV_FLAG_SIVAL_INT bit" */
#define SIGEV_PULSE_INT_INIT(e, coid, prio, code, value)                                           \
    (QNXSTUB_SIGEV_PULSE_ARGS(e, coid, prio, code), (void)(int){(value)})
/* "SIGEV_PULSE_INIT(&event, coid, priority, code, value): Store the value in
 * sigev_value.sival_ptr". STRICTER than the real macro (which may cast): an
 * integer value is rejected here, because the documented storage is a
 * pointer -- use SIGEV_PULSE_INT_INIT for integers. */
#define SIGEV_PULSE_INIT(e, coid, prio, code, value)                                               \
    (QNXSTUB_SIGEV_PULSE_ARGS(e, coid, prio, code), (void)(const volatile void *){(value)})
/* "SIGEV_PULSE_PTR_INIT(...): Store the value in sigev_value.sival_ptr" */
#define SIGEV_PULSE_PTR_INIT(e, coid, prio, code, value) SIGEV_PULSE_INIT(e, coid, prio, code, value)
