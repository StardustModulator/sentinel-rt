/*
 * Monotonic time, real-time scheduling helpers and small utilities shared by
 * every Sentinel-RT process. POSIX only; behaves the same on QNX and Linux.
 */
#ifndef SRT_UTIL_H
#define SRT_UTIL_H

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#define SRT_NS_PER_US 1000LL
#define SRT_NS_PER_MS 1000000LL
#define SRT_NS_PER_S 1000000000LL

/* ---- time (CLOCK_MONOTONIC, nanoseconds) ---- */
int64_t srt_now_ns(void);
struct timespec srt_ns_to_ts(int64_t ns);
int64_t srt_ts_to_ns(const struct timespec *ts);
/* Absolute sleep on CLOCK_MONOTONIC (clock_nanosleep TIMER_ABSTIME), EINTR-safe
 * unless *stop becomes true. Returns 0, or -1 if interrupted by stop. */
int srt_sleep_until(int64_t abs_ns, volatile const int *stop);
void srt_sleep_ms(int ms);
void srt_busy_wait_ns(int64_t ns);

/* ---- real-time scheduling ---- */
/* Put the calling thread at SCHED_FIFO/prio and lock memory. Falls back
 * gracefully (warns once, returns -1) when not permitted, e.g. non-root Linux. */
int srt_rt_self(int prio, const char *who);
/* Start a thread at SCHED_FIFO/prio; falls back to default scheduling when the
 * explicit policy is refused. prio <= 0 means default scheduling. */
int srt_thread_start(pthread_t *th, int prio, void *(*fn)(void *), void *arg, const char *who);
/* Initialise a mutex with PTHREAD_PRIO_INHERIT where supported. */
int srt_mutex_init_pi(pthread_mutex_t *m);

/* ---- process plumbing ---- */
/* Directory for pid files and the Linux /dev/sentinel shim:
 * $SENTINEL_RUN_DIR or /tmp/sentinel-rt-<ns>. Created on demand. */
const char *srt_run_dir(void);
/* Namespace that isolates concurrent instances (tests): $SENTINEL_NS or "main". */
const char *srt_ns(void);
int srt_pidfile_write(const char *name);
void srt_pidfile_remove(const char *name);
int srt_pidfile_read(const char *name, int *pid);
/* Install SIGINT/SIGTERM handlers that set *flag = 1 (no SA_RESTART). */
void srt_install_stop_handler(volatile int *flag);

/* ---- logging ---- */
void srt_log(const char *who, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
extern int srt_log_quiet;

/* ---- parsing helpers ---- */
/* "host:port" -> host buffer + port. Returns 0 on success. */
int srt_parse_hostport(const char *s, char *host, size_t hostlen, int *port);
/* Minimal JSON field extraction for flat telemetry lines (no nesting search). */
int srt_json_num(const char *line, const char *key, double *out);
int srt_json_str(const char *line, const char *key, char *out, size_t outlen);

/* ---- statistics ---- */
/* Sorts v in place; returns the q-quantile (0..1), nearest-rank. */
double srt_quantile(double *v, size_t n, double q);

#endif
