#include "ctl_client.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "sentinel_ipc.h"
#include "srt_util.h"

static int g_client_kind = SRT_CLIENT_ANY;

void ctl_set_client_kind(int kind)
{
    g_client_kind = kind;
}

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
    m.hdr.subtype = (uint16_t)g_client_kind;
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

int ctl_note(srt_note_msg_t *m, int timeout_ms)
{
    sipc_conn_t *c;
    int rc = sipc_connect(SRT_NAME_SENTINEL, &c);
    if (rc != 0)
        return rc;
    m->hdr.type = SRT_MSG_NOTE;
    m->hdr.subtype = (uint16_t)g_client_kind;
    m->id[sizeof m->id - 1] = m->profile[sizeof m->profile - 1] = '\0';
    m->title[sizeof m->title - 1] = m->text[sizeof m->text - 1] = '\0';
    rc = sipc_send(c, m, sizeof *m, NULL, 0, (int64_t)timeout_ms * SRT_NS_PER_MS);
    sipc_disconnect(c);
    return rc < 0 ? rc : 0;
}

int ctl_note_fault(const char *text, int timeout_ms)
{
    srt_note_msg_t m;
    memset(&m, 0, sizeof m);
    m.kind = SRT_NOTE_FAULT;
    snprintf(m.text, sizeof m.text, "%s", text);
    return ctl_note(&m, timeout_ms);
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
