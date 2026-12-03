/*
 * sentinelctl: talk to the sentinel over its channel (works on QNX and host).
 *
 *   sentinelctl status                print the status text
 *   sentinelctl state                 print just the state name
 *   sentinelctl estop|reset|hold      operator command (exit 3 if refused)
 *   sentinelctl wait STATE [MS]       wait until the state is STATE (exit 1 on timeout)
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ctl_client.h"
#include "sentinel_core.h"
#include "srt_util.h"

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: sentinelctl status|state|estop|reset|hold|wait STATE [MS]\n");
        return 2;
    }
    srt_status_reply_t r;
    if (strcmp(argv[1], "wait") == 0 && argc >= 3) {
        int ms = argc >= 4 ? atoi(argv[3]) : 5000;
        int64_t t0 = srt_now_ns(), end = t0 + (int64_t)ms * SRT_NS_PER_MS;
        const char *last = "unreachable";
        do {
            if (ctl_request(SRT_CMD_NONE, &r, 200) == 0) {
                last = srt_state_name((srt_state_t)r.state);
                if (strcmp(last, argv[2]) == 0) {
                    printf("%s after %.0f ms\n", last, (double)(srt_now_ns() - t0) / 1e6);
                    return 0;
                }
            }
            srt_sleep_ms(5);
        } while (srt_now_ns() < end);
        fprintf(stderr, "sentinelctl: timed out after %d ms waiting for %s (state %s)\n", ms,
                argv[2], last);
        return 1;
    }
    int cmd = strcmp(argv[1], "state") == 0 ? SRT_CMD_NONE : ctl_parse(argv[1]);
    if (cmd < 0) {
        fprintf(stderr, "sentinelctl: unknown command '%s'\n", argv[1]);
        return 2;
    }
    int rc = ctl_request((srt_cmd_t)cmd, &r, 1000);
    if (rc != 0) {
        fprintf(stderr, "sentinelctl: sentinel unreachable: %s\n", strerror(-rc));
        return 1;
    }
    if (strcmp(argv[1], "state") == 0) {
        printf("%s\n", srt_state_name((srt_state_t)r.state));
        return 0;
    }
    fputs(r.text, stdout);
    if (r.result == -EBUSY) {
        fprintf(stderr, "sentinelctl: RESET refused: a stop-level condition is still active\n");
        return 3;
    }
    return 0;
}
