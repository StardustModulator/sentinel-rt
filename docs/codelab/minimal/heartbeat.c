/*
 * heartbeat.c: the client for watchdog.c (codelab part A).
 *
 *   qcc -Vgcc_ntox86_64 -Wall -o heartbeat heartbeat.c
 *   ./heartbeat [BEATS(300)] [STALL_AT(100)] [STALL_MS(200)]
 *
 * Sends one pulse every 10 ms. After beat STALL_AT it goes silent for
 * STALL_MS (a "network stall"), then carries on. MsgSendPulse() never blocks:
 * a pulse is queued by the kernel and the sender keeps running, which is what
 * you want from "I am alive".
 *
 * Status: syntax-checked against stub headers (make qnx-check). Built with qcc
 * (-Wall -Wextra, docs/qnx-run/build-qnx.log) and run on QNX 8.0.0 x86pc in an
 * emulated QEMU VM, no KVM, on 2026-12-12 (docs/qnx-run/minimal.txt).
 * Not run on hardware.
 */
#include <stdio.h>
#include <stdlib.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <time.h>

#define WD_NAME "wd_demo"
#define PULSE_HEARTBEAT (_PULSE_CODE_MINAVAIL + 1)
#define PERIOD_MS 10

static void sleep_ms(long ms)
{
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}

int main(int argc, char **argv)
{
    long beats = argc > 1 ? atol(argv[1]) : 300;
    long stall_at = argc > 2 ? atol(argv[2]) : 100;
    long stall_ms = argc > 3 ? atol(argv[3]) : 200;

    int coid = name_open(WD_NAME, 0); /* finds /dev/name/local/wd_demo */
    if (coid == -1) {
        perror("name_open (is ./watchdog running?)");
        return 1;
    }
    for (long i = 1; i <= beats; i++) {
        /* priority -1: deliver at this thread's priority */
        if (MsgSendPulse(coid, -1, PULSE_HEARTBEAT, i) == -1) {
            perror("MsgSendPulse");
            return 1;
        }
        if (i == stall_at) {
            printf("heartbeat: beat %ld sent, now silent for %ld ms\n", i, stall_ms);
            fflush(stdout);
            sleep_ms(stall_ms);
        } else {
            sleep_ms(PERIOD_MS);
        }
    }
    printf("heartbeat: %ld beats sent\n", beats);
    name_close(coid);
    return 0;
}
