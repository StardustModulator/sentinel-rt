/*
 * sentinel-dev (Linux host): stand-in for the QNX /dev/sentinel resource
 * manager so scripts behave the same on both platforms.
 *
 *   <dir>/sentinel       status text, refreshed every 100 ms  (cat it)
 *   <dir>/sentinel.ctl   FIFO accepting "estop", "reset", "hold" (echo into it)
 *
 * <dir> is $SENTINEL_DEV_DIR or $SENTINEL_RUN_DIR/dev. On QNX the same
 * operations are `cat /dev/sentinel` and `echo estop > /dev/sentinel`.
 */
#ifndef __QNXNTO__

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ctl_client.h"
#include "sentinel_core.h"
#include "srt_util.h"

#define WHO "sentinel-dev"

static volatile int g_stop;

static void write_status(const char *path)
{
    srt_status_reply_t r;
    char tmp[600];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    if (ctl_request(SRT_CMD_NONE, &r, 100) == 0)
        fputs(r.text, f);
    else
        fputs("state: UNREACHABLE\n", f);
    fclose(f);
    rename(tmp, path);
}

static void handle_line(char *line)
{
    int cmd = ctl_parse(line);
    if (cmd <= 0) {
        if (cmd < 0 && line[strspn(line, " \t\r")] != '\0')
            srt_log(WHO, "ignoring '%s' (accepted: estop, reset, hold)", line);
        return;
    }
    srt_status_reply_t r;
    int rc = ctl_request((srt_cmd_t)cmd, &r, 500);
    if (rc != 0)
        srt_log(WHO, "'%s' failed: sentinel unreachable (%s)", line, strerror(-rc));
    else
        srt_log(WHO, "'%s' -> state %s%s", line, srt_state_name((srt_state_t)r.state),
                r.result == -EBUSY ? " (RESET refused: stop-level condition active)" : "");
}

int main(int argc, char **argv)
{
    (void)argv;
    if (argc > 1) {
        fprintf(stderr, "usage: sentinel-dev   (env: SENTINEL_DEV_DIR, SENTINEL_RUN_DIR)\n");
        return 2;
    }
    char dir[400], status[512], ctl[512];
    const char *env = getenv("SENTINEL_DEV_DIR");
    if (env && *env)
        snprintf(dir, sizeof dir, "%s", env);
    else
        snprintf(dir, sizeof dir, "%s/dev", srt_run_dir());
    mkdir(dir, 0775);
    snprintf(status, sizeof status, "%s/sentinel", dir);
    snprintf(ctl, sizeof ctl, "%s/sentinel.ctl", dir);
    unlink(ctl);
    if (mkfifo(ctl, 0660) != 0) {
        srt_log(WHO, "mkfifo %s: %s", ctl, strerror(errno));
        return 1;
    }
    /* O_RDWR keeps the FIFO open across writers (no EOF storms) */
    int fd = open(ctl, O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        srt_log(WHO, "open %s: %s", ctl, strerror(errno));
        return 1;
    }
    srt_install_stop_handler(&g_stop);
    ctl_set_client_kind(SRT_CLIENT_DEV_SHIM); /* the sentinel reports us in its telemetry */
    srt_pidfile_write("sentinel-dev");
    srt_log(WHO, "status: cat %s   control: echo estop|reset|hold > %s", status, ctl);

    char buf[512];
    size_t have = 0;
    int64_t next = 0;
    while (!g_stop) {
        struct pollfd p = {fd, POLLIN, 0};
        int pr = poll(&p, 1, 100);
        if (pr > 0 && (p.revents & POLLIN)) {
            ssize_t n = read(fd, buf + have, sizeof buf - 1 - have);
            if (n > 0) {
                have += (size_t)n;
                buf[have] = '\0';
                char *nl;
                while ((nl = strchr(buf, '\n')) != NULL) {
                    *nl = '\0';
                    handle_line(buf);
                    size_t used = (size_t)(nl - buf) + 1;
                    memmove(buf, nl + 1, have - used + 1);
                    have -= used;
                }
                if (have == sizeof buf - 1)
                    have = 0; /* garbage without newline: drop */
                next = 0; /* refresh status right after a command */
            }
        }
        int64_t now = srt_now_ns();
        if (now >= next) {
            write_status(status);
            next = now + 100 * SRT_NS_PER_MS;
        }
    }
    close(fd);
    unlink(ctl);
    unlink(status);
    srt_pidfile_remove("sentinel-dev");
    return 0;
}

#else
typedef int devshim_unused_t;
#endif
