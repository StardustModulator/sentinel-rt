/* Client side of the sentinel's operator interface (status + commands). */
#ifndef CTL_CLIENT_H
#define CTL_CLIENT_H

#include "srt_types.h"

/* cmd == SRT_CMD_NONE asks for status only. Returns 0 when the sentinel
 * answered (r->result then holds the command result), else -errno. */
int ctl_request(srt_cmd_t cmd, srt_status_reply_t *r, int timeout_ms);
/* "estop" | "reset" | "hold" (case-insensitive, surrounding whitespace ok)
 * -> command; "status" -> SRT_CMD_NONE; else -1. */
int ctl_parse(const char *word);

#endif
