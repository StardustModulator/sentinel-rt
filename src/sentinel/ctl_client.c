#include "ctl_client.h"

#include <ctype.h>
#include <errno.h>
#include <string.h>
#include <strings.h>

#include "sentinel_ipc.h"
#include "srt_util.h"

int ctl_request(srt_cmd_t cmd, srt_status_reply_t *r, int timeout_ms)
{
    sipc_conn_t *c;
    int rc = sipc_connect(SRT_NAME_SENTINEL, &c);
    if (rc != 0)
        return rc;
    union {
        srt_hdr_t hdr;
        srt_ctrl_msg_t ctrl;
    } m;
    memset(&m, 0, sizeof m);
    if (cmd == SRT_CMD_NONE) {
        m.hdr.type = SRT_MSG_STATUS;
    } else {
        m.ctrl.hdr.type = SRT_MSG_CTRL;
        m.ctrl.cmd = cmd;
    }
    memset(r, 0, sizeof *r);
    rc = sipc_send(c, &m, sizeof m, r, sizeof *r, (int64_t)timeout_ms * SRT_NS_PER_MS);
    sipc_disconnect(c);
    return rc < 0 ? rc : 0;
}

int ctl_events(uint32_t since_id, int64_t since_t_ns, srt_events_reply_t *r, int timeout_ms)
{
    sipc_conn_t *c;
    int rc = sipc_connect(SRT_NAME_SENTINEL, &c);
    if (rc != 0)
        return rc;
    srt_events_req_t q;
    memset(&q, 0, sizeof q);
    q.hdr.type = SRT_MSG_EVENTS;
    q.since_id = since_id;
    q.since_t_ns = since_t_ns;
    memset(r, 0, sizeof *r);
    rc = sipc_send(c, &q, sizeof q, r, sizeof *r, (int64_t)timeout_ms * SRT_NS_PER_MS);
    sipc_disconnect(c);
    return rc < 0 ? rc : 0;
}

int ctl_parse(const char *word)
{
    char w[32];
    size_t n = 0;
    while (*word && isspace((unsigned char)*word))
        word++;
    while (*word && !isspace((unsigned char)*word) && n + 1 < sizeof w)
        w[n++] = *word++;
    w[n] = '\0';
    if (strcasecmp(w, "estop") == 0)
        return SRT_CMD_ESTOP;
    if (strcasecmp(w, "reset") == 0)
        return SRT_CMD_RESET;
    if (strcasecmp(w, "hold") == 0)
        return SRT_CMD_HOLD;
    if (strcasecmp(w, "status") == 0)
        return SRT_CMD_NONE;
    return -1;
}
