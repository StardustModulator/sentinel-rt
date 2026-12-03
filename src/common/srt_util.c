#include "srt_util.h"
#include "srt_types.h"

#include <errno.h>
#include <sched.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

int srt_log_quiet = 0;

int64_t srt_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return srt_ts_to_ns(&ts);
}

struct timespec srt_ns_to_ts(int64_t ns)
{
    struct timespec ts;
    if (ns < 0)
        ns = 0;
    ts.tv_sec = (time_t)(ns / SRT_NS_PER_S);
    ts.tv_nsec = (long)(ns % SRT_NS_PER_S);
    return ts;
}

int64_t srt_ts_to_ns(const struct timespec *ts)
{
    return (int64_t)ts->tv_sec * SRT_NS_PER_S + ts->tv_nsec;
}

int srt_sleep_until(int64_t abs_ns, volatile const int *stop)
{
    struct timespec ts = srt_ns_to_ts(abs_ns);
    for (;;) {
        int rc = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
        if (rc == 0)
            return 0;
        if (rc != EINTR)
            return 0; /* should not happen with a valid timespec */
        if (stop && *stop)
            return -1;
    }
}

void srt_sleep_ms(int ms)
{
    srt_sleep_until(srt_now_ns() + (int64_t)ms * SRT_NS_PER_MS, NULL);
}

void srt_busy_wait_ns(int64_t ns)
{
    int64_t end = srt_now_ns() + ns;
    while (srt_now_ns() < end) {
    }
}

/* ------------------------------------------------------------------ */

int srt_rt_self(int prio, const char *who)
{
    if (prio <= 0)
        return 0;
    struct sched_param sp;
    memset(&sp, 0, sizeof sp);
    sp.sched_priority = prio;
    int rc = pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    if (rc != 0) {
        srt_log(who, "SCHED_FIFO/%d not permitted (%s); running with default scheduling", prio,
                strerror(rc));
        return -1;
    }
    if (mlockall(MCL_CURRENT | MCL_FUTURE) != 0)
        srt_log(who, "mlockall failed (%s); continuing", strerror(errno));
    return 0;
}

int srt_thread_start(pthread_t *th, int prio, void *(*fn)(void *), void *arg, const char *who)
{
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    if (prio > 0) {
        struct sched_param sp;
        memset(&sp, 0, sizeof sp);
        sp.sched_priority = prio;
        pthread_attr_setinheritsched(&attr, PTHREAD_EXPLICIT_SCHED);
        pthread_attr_setschedpolicy(&attr, SCHED_FIFO);
        pthread_attr_setschedparam(&attr, &sp);
        int rc = pthread_create(th, &attr, fn, arg);
        pthread_attr_destroy(&attr);
        if (rc == 0)
            return 0;
        if (rc != EPERM && rc != EINVAL)
            return -rc;
        srt_log(who, "thread at SCHED_FIFO/%d not permitted (%s); using default scheduling", prio,
                strerror(rc));
        pthread_attr_init(&attr);
    }
    int rc = pthread_create(th, &attr, fn, arg);
    pthread_attr_destroy(&attr);
    return rc == 0 ? 0 : -rc;
}

int srt_mutex_init_pi(pthread_mutex_t *m)
{
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    /* QNX 8.0 supports PTHREAD_PRIO_INHERIT (pthread_mutexattr_setprotocol);
     * its docs do not state the default, so ask for it explicitly. */
#if defined(__QNXNTO__) || (defined(_POSIX_THREAD_PRIO_INHERIT) && _POSIX_THREAD_PRIO_INHERIT > 0)
    pthread_mutexattr_setprotocol(&a, PTHREAD_PRIO_INHERIT);
#endif
    int rc = pthread_mutex_init(m, &a);
    pthread_mutexattr_destroy(&a);
    return rc;
}

/* ------------------------------------------------------------------ */

const char *srt_ns(void)
{
    const char *ns = getenv("SENTINEL_NS");
    return (ns && *ns) ? ns : "main";
}

const char *srt_run_dir(void)
{
    static char dir[256];
    if (!dir[0]) {
        const char *env = getenv("SENTINEL_RUN_DIR");
        if (env && *env)
            snprintf(dir, sizeof dir, "%s", env);
        else
            snprintf(dir, sizeof dir, "/tmp/sentinel-rt-%s", srt_ns());
        mkdir(dir, 0775); /* EEXIST is fine */
    }
    return dir;
}

static void pidfile_path(char *buf, size_t len, const char *name)
{
    snprintf(buf, len, "%s/%s.pid", srt_run_dir(), name);
}

int srt_pidfile_write(const char *name)
{
    char path[320];
    pidfile_path(path, sizeof path, name);
    FILE *f = fopen(path, "w");
    if (!f)
        return -errno;
    fprintf(f, "%d\n", (int)getpid());
    fclose(f);
    return 0;
}

void srt_pidfile_remove(const char *name)
{
    char path[320];
    pidfile_path(path, sizeof path, name);
    int pid = 0;
    /* only remove our own pid file (a restarted instance may own it now) */
    if (srt_pidfile_read(name, &pid) == 0 && pid == (int)getpid())
        unlink(path);
}

int srt_pidfile_read(const char *name, int *pid)
{
    char path[320];
    pidfile_path(path, sizeof path, name);
    FILE *f = fopen(path, "r");
    if (!f)
        return -errno;
    int ok = fscanf(f, "%d", pid);
    fclose(f);
    return ok == 1 ? 0 : -EINVAL;
}

static volatile int *g_stop_flag;
static void on_stop_signal(int sig)
{
    (void)sig;
    if (g_stop_flag)
        *g_stop_flag = 1;
}

void srt_install_stop_handler(volatile int *flag)
{
    g_stop_flag = flag;
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_stop_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0; /* no SA_RESTART: blocking calls return EINTR */
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
}

void srt_log(const char *who, const char *fmt, ...)
{
    if (srt_log_quiet)
        return;
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    fprintf(stderr, "[%10.3f] %-9s %s\n", (double)srt_now_ns() / 1e9, who, msg);
}

/* ------------------------------------------------------------------ */

int srt_parse_hostport(const char *s, char *host, size_t hostlen, int *port)
{
    const char *colon = strrchr(s, ':');
    if (!colon || colon == s)
        return -1;
    size_t hl = (size_t)(colon - s);
    if (hl >= hostlen)
        return -1;
    memcpy(host, s, hl);
    host[hl] = '\0';
    char *end = NULL;
    long p = strtol(colon + 1, &end, 10);
    if (!end || *end || p <= 0 || p > 65535)
        return -1;
    *port = (int)p;
    return 0;
}

static const char *json_find(const char *line, const char *key)
{
    char pat[64];
    snprintf(pat, sizeof pat, "\"%s\":", key);
    const char *p = strstr(line, pat);
    return p ? p + strlen(pat) : NULL;
}

int srt_json_num(const char *line, const char *key, double *out)
{
    const char *p = json_find(line, key);
    if (!p)
        return -1;
    char *end = NULL;
    double v = strtod(p, &end);
    if (end == p)
        return -1;
    *out = v;
    return 0;
}

int srt_json_str(const char *line, const char *key, char *out, size_t outlen)
{
    const char *p = json_find(line, key);
    if (!p || *p != '"' || outlen == 0)
        return -1;
    p++;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < outlen)
        out[i++] = *p++;
    out[i] = '\0';
    return 0;
}

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

double srt_quantile(double *v, size_t n, double q)
{
    if (n == 0)
        return 0.0;
    qsort(v, n, sizeof *v, cmp_double);
    if (q <= 0)
        return v[0];
    if (q >= 1)
        return v[n - 1];
    size_t rank = (size_t)(q * (double)n + 0.999999); /* ceil, 1-based */
    if (rank < 1)
        rank = 1;
    if (rank > n)
        rank = n;
    return v[rank - 1];
}

const char *srt_arm_mode_name(int mode)
{
    static const char *names[] = {"RUN", "SLOW", "HOLD", "STOP"};
    return (mode >= 0 && mode < SRT_ARM_MODE_COUNT) ? names[mode] : "UNKNOWN";
}
