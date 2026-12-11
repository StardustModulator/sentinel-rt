/* STUB for `make qnx-check` only (see README.md). Wraps the host <signal.h>.
 *
 * t/timer_create.html declares timer_create(..., struct sigevent *, ...) with
 * only <signal.h> and <time.h>, while s/sigevent.html puts struct sigevent and
 * the SIGEV_*_INIT() macros in <sys/siginfo.h>; so on QNX <signal.h> must make
 * <sys/siginfo.h> visible. (Inferred from those two synopses; the docs do not
 * state the include chain.) */
#pragma once
#include_next <signal.h>
#include <sys/siginfo.h>
