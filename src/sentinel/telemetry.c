#include "telemetry.h"

#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/utsname.h>
#include <unistd.h>

#include "srt_util.h"

#define TEL_RING 256
#define TEL_MARKS 32
#define TEL_LAT_KEEP 4096

struct tel {
    int sock;
    struct sockaddr_storage dst[TEL_MAX_DEST];
    socklen_t dstlen[TEL_MAX_DEST];
    int ndst;
    FILE *csv;
    int period_ms;

    pthread_t th;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    volatile int stop;

    /* shared, under mu */
    tel_snapshot_t snap;
    bool snap_new;
    tel_event_t ring[TEL_RING];
    unsigned head, tail;
    tel_mark_t marks[TEL_MARKS];
    unsigned mhead, mtail;

    /* telemetry-thread private */
    double lat[TEL_LAT_KEEP];
    uint32_t nlat;
};

static int fmt3(char *b, size_t n, const double v[3])
{
    return snprintf(b, n, "[%.5f,%.5f,%.5f]", v[0], v[1], v[2]);
}

static const char *ack_state_name(int a)
{
    static const char *n[] = {"pending", "ok", "unreachable", "superseded", "timeout", "none"};
    return a >= 0 && a <= SRT_ACK_NONE ? n[a] : "?";
}

static void sanitize(char *dst, size_t n, const char *src)
{
    size_t i = 0;
    for (; src && src[i] && i + 1 < n; i++) {
        unsigned char c = (unsigned char)src[i];
        dst[i] = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                         c == ' ' || c == '.' || c == '_' || c == '+' || c == '-' || c == ',' || c == '(' ||
                         c == ')'
                     ? (char)c
                     : '_';
    }
    if (n)
        dst[i] = '\0';
}

void tel_platform_detect(tel_platform_t *p, const char *ipc, bool rt, int prio, int timers)
{
    memset(p, 0, sizeof *p);
    struct utsname u;
    if (uname(&u) == 0) {
        sanitize(p->os, sizeof p->os, u.sysname);
        sanitize(p->release, sizeof p->release, u.release);
        sanitize(p->machine, sizeof p->machine, u.machine);
    } else {
        snprintf(p->os, sizeof p->os, "unknown");
    }
    sanitize(p->ipc, sizeof p->ipc, ipc ? ipc : "unknown");
    sanitize(p->virt, sizeof p->virt, getenv("SRT_VM_LABEL"));
    p->rt = rt;
    p->prio = rt ? prio : 0;
    p->timers = timers;
}

int tel_json_str(char *dst, size_t n, const char *s)
{
    size_t o = 0;
#define PUT(ch)                \
    do {                       \
        if (o + 1 < n)         \
            dst[o] = (char)(ch); \
        o++;                   \
    } while (0)
    PUT('"');
    for (const unsigned char *c = (const unsigned char *)(s ? s : ""); *c; c++) {
        if (*c == '"' || *c == '\\') {
            PUT('\\');
            PUT(*c);
        } else if (*c < 0x20 || *c >= 0x7f) {
            PUT('?'); /* control / non-ASCII: never break the JSON */
        } else {
            PUT(*c);
        }
    }
    PUT('"');
#undef PUT
    if (n)
        dst[o < n ? o : n - 1] = '\0';
    return (int)o;
}

static const char *dev_kind_name(int k)
{
    return k == SRT_CLIENT_DEV_SHIM ? "shim" : k == SRT_CLIENT_DEV_RESMGR ? "resmgr" : "none";
}

static const char *note_kind_name(int k)
{
    return k == SRT_NOTE_SCENARIO ? "scenario" : k == SRT_NOTE_STEP ? "step"
                                               : k == SRT_NOTE_FAULT ? "fault" : "note";
}

int tel_format_mark(const tel_mark_t *m, char *buf, size_t len)
{
    char text[3 * sizeof m->text];
    tel_json_str(text, sizeof text, m->text);
    return snprintf(buf, len, "{\"type\":\"mark\",\"id\":%u,\"t\":%.6f,\"kind\":\"%s\",\"text\":%s}\n",
                    m->id, (double)m->t_ns / 1e9, note_kind_name(m->kind), text);
}

/* ,"scenario":{...}|null,"profile":{...}|null */
static int fmt_notes(const tel_snapshot_t *s, char *buf, size_t len)
{
    char scn[1200] = "null", prof[96] = "null";
    if (s->scn_active) {
        char id[3 * sizeof s->scn_id], title[3 * sizeof s->scn_title],
            cap[3 * sizeof s->scn_caption];
        tel_json_str(id, sizeof id, s->scn_id);
        tel_json_str(title, sizeof title, s->scn_title);
        tel_json_str(cap, sizeof cap, s->scn_caption);
        snprintf(scn, sizeof scn, "{\"id\":%s,\"title\":%s,\"caption\":%s,\"t0\":%.6f}", id,
                 title, cap, (double)s->scn_t0_ns / 1e9);
    }
    if (s->profile[0]) {
        char name[3 * sizeof s->profile];
        tel_json_str(name, sizeof name, s->profile);
        snprintf(prof, sizeof prof, "{\"name\":%s,\"ack_bound_us\":%d}", name, (int)s->bound_us);
    }
    return snprintf(buf, len, ",\"scenario\":%s,\"profile\":%s", scn, prof);
}

/* ,"platform":{...},"ipc":{...},"dev":{...} */
static int fmt_evidence(const tel_snapshot_t *s, char *buf, size_t len)
{
    const tel_platform_t *p = s->platform;
    char plat[400];
    if (p) {
        char os[80], rel[112], mach[80], ipc[48], virt[160], vpart[200] = "";
        tel_json_str(os, sizeof os, p->os);
        tel_json_str(rel, sizeof rel, p->release);
        tel_json_str(mach, sizeof mach, p->machine);
        tel_json_str(ipc, sizeof ipc, p->ipc);
        if (p->virt[0]) {
            tel_json_str(virt, sizeof virt, p->virt);
            snprintf(vpart, sizeof vpart, ",\"virt\":%s", virt);
        }
        snprintf(plat, sizeof plat,
                 "{\"os\":%s,\"release\":%s,\"machine\":%s,\"ipc\":%s,\"sched\":\"%s\","
                 "\"prio\":%d,\"timers\":%d%s}",
                 os, rel, mach, ipc, p->rt ? "SCHED_FIFO" : "default", p->prio, p->timers, vpart);
    } else {
        snprintf(plat, sizeof plat, "null");
    }
    return snprintf(buf, len,
                    ",\"platform\":%s,\"ipc\":{\"msgs\":%llu,\"pulses\":%llu,\"hb_pulses\":%llu,"
                    "\"timer_pulses\":%llu,\"deadline_pulses\":%llu,\"ack_pulses\":%llu,"
                    "\"cmd_pulses\":%llu},\"dev\":{\"kind\":\"%s\",\"age_ms\":%.1f}",
                    plat, (unsigned long long)s->rx_msgs, (unsigned long long)s->rx_pulses,
                    (unsigned long long)s->hb_pulses, (unsigned long long)s->timer_pulses,
                    (unsigned long long)s->deadline_pulses, (unsigned long long)s->ack_pulses,
                    (unsigned long long)s->cmd_pulses, dev_kind_name(s->dev_kind),
                    s->dev_kind ? s->dev_age_ms : -1.0);
}

int tel_format_event(const tel_event_t *e, char *buf, size_t len)
{
    double late = e->t_deadline_ns > 0 ? (double)(e->t_detect_ns - e->t_deadline_ns) / 1e3 : -1;
    return snprintf(buf, len,
                    "{\"type\":\"event\",\"id\":%u,\"t\":%.6f,\"from\":\"%s\",\"to\":\"%s\","
                    "\"cause\":\"%s\",\"value\":%.6g,\"unit\":\"%s\",\"t_detect_ns\":%lld,"
                    "\"t_deadline_ns\":%lld,\"timer_late_us\":%.3f,\"cmd\":\"%s\",\"ack\":%s,"
                    "\"ack_state\":\"%s\",\"latency_us\":%.3f}\n",
                    e->id, (double)e->t_detect_ns / 1e9, srt_state_name((srt_state_t)e->from),
                    srt_state_name((srt_state_t)e->to), srt_rule_name((srt_rule_t)e->cause),
                    e->value, srt_rule_unit((srt_rule_t)e->cause), (long long)e->t_detect_ns,
                    (long long)e->t_deadline_ns, late,
                    e->cmd_mode >= 0 ? srt_arm_mode_name(e->cmd_mode) : "none",
                    e->ack ? "true" : "false", ack_state_name(e->ack_state), e->latency_us);
}

int tel_format_state(const tel_snapshot_t *s, double p50, double p99, double mx, uint32_t n,
                     char *buf, size_t len)
{
    char q[64], qd[64], sh[64], el[64], tip[64], c[64], qmin[64], qmax[64];
    fmt3(q, sizeof q, s->q);
    fmt3(qd, sizeof qd, s->qd);
    fmt3(sh, sizeof sh, s->pts.shoulder);
    fmt3(el, sizeof el, s->pts.elbow);
    fmt3(tip, sizeof tip, s->pts.tip);
    fmt3(c, sizeof c, s->nofly_c);
    fmt3(qmin, sizeof qmin, s->q_min);
    fmt3(qmax, sizeof qmax, s->q_max);
    char rules[256];
    int off = snprintf(rules, sizeof rules, "{");
    for (int i = 0; i < SRT_RULE_COUNT && off < (int)sizeof rules; i++)
        off += snprintf(rules + off, sizeof rules - (size_t)off, "%s\"%s\":\"%s\"", i ? "," : "",
                        srt_rule_name((srt_rule_t)i), srt_state_name((srt_state_t)s->rule_level[i]));
    if (off < (int)sizeof rules)
        snprintf(rules + off, sizeof rules - (size_t)off, "}");

    int w = snprintf(
        buf, len,
        "{\"type\":\"state\",\"seq\":%llu,\"t\":%.6f,\"state\":\"%s\",\"demand\":\"%s\","
        "\"latched\":\"%s\",\"cause\":\"%s\",\"q\":%s,\"qd\":%s,\"base\":[0,0,0],"
        "\"shoulder\":%s,\"elbow\":%s,\"tip\":%s,\"arm_mode\":\"%s\",\"teleop_age_ms\":%.3f,"
        "\"ctrl_age_ms\":%.3f,\"rules\":%s,\"nofly\":{\"enabled\":%s,\"c\":%s,\"r\":%.4f,"
        "\"hold\":%.4f,\"warn\":%.4f,\"dist\":%.5f},\"limits\":{\"q_min\":%s,\"q_max\":%s},"
        "\"arm\":{\"overruns\":%u,\"jitter_max_us\":%.1f,\"ticks\":%llu},\"events\":%u,"
        "\"lat_us\":{\"n\":%u,\"p50\":%.3f,\"p99\":%.3f,\"max\":%.3f},"
        "\"thresholds\":{\"teleop_ms\":[%.1f,%.1f,%.1f],\"ctrl_ms\":[%.1f,%.1f],"
        "\"qd\":[%.3f,%.3f,%.3f],\"q_warn\":%.3f,\"q_estop\":%.3f},"
        "\"cmd\":{\"brake\":%s,\"outstanding\":%s,\"rtt_us\":%.1f,\"ack_timeout_ms\":%.1f,"
        "\"keepalive_ms\":%.1f,\"escalations\":%u},\"loop_gap_max_ms\":%.2f",
        (unsigned long long)s->seq, (double)s->t_ns / 1e9, srt_state_name((srt_state_t)s->state),
        srt_state_name((srt_state_t)s->demand), srt_state_name((srt_state_t)s->latched),
        srt_rule_name((srt_rule_t)s->cause), q, qd, sh, el, tip,
        s->arm_mode >= 0 ? srt_arm_mode_name(s->arm_mode) : "UNKNOWN", s->teleop_age_ms,
        s->ctrl_age_ms, rules, s->nofly_enabled ? "true" : "false", c, s->nofly_r,
        s->nofly_r + s->nofly_hold, s->nofly_r + s->nofly_warn, s->nofly_clearance + s->nofly_r,
        qmin, qmax, s->overruns, s->jitter_max_us, (unsigned long long)s->ticks, s->events, n, p50,
        p99, mx, s->teleop_th_ms[0], s->teleop_th_ms[1], s->teleop_th_ms[2], s->ctrl_th_ms[0],
        s->ctrl_th_ms[1], s->qd_th[0], s->qd_th[1], s->qd_th[2], s->q_warn_margin,
        s->q_estop_margin, s->brake ? "true" : "false", s->cmd_outstanding ? "true" : "false",
        s->cmd_rtt_us, s->ack_timeout_ms, s->keepalive_ms, s->escalations, s->loop_gap_max_ms);
    if (w < 0)
        return w;
    size_t at = (size_t)w < len ? (size_t)w : (len ? len - 1 : 0);
    w += fmt_evidence(s, buf + at, len - at);
    at = (size_t)w < len ? (size_t)w : (len ? len - 1 : 0);
    w += fmt_notes(s, buf + at, len - at);
    at = (size_t)w < len ? (size_t)w : (len ? len - 1 : 0);
    w += snprintf(buf + at, len - at, "}\n");
    return w;
}

static void send_line(tel_t *t, const char *line, int n)
{
    if (n <= 0 || n >= TEL_LINE_MAX)
        return; /* did not fit: drop it rather than send a cut-off line */
    for (int i = 0; i < t->ndst; i++)
        sendto(t->sock, line, (size_t)n, MSG_DONTWAIT, (struct sockaddr *)&t->dst[i], t->dstlen[i]);
}

static void *tel_thread(void *arg)
{
    tel_t *t = arg;
    char line[TEL_LINE_MAX];
    tel_event_t ev[TEL_RING];
    tel_mark_t mk[TEL_MARKS];
    for (;;) {
        pthread_mutex_lock(&t->mu);
        if (!t->stop && t->head == t->tail && t->mhead == t->mtail) {
            struct timespec ts = srt_ns_to_ts(srt_now_ns() + (int64_t)t->period_ms * SRT_NS_PER_MS);
            pthread_cond_timedwait(&t->cv, &t->mu, &ts);
        }
        int stop = t->stop;
        unsigned nev = 0;
        while (t->tail != t->head)
            ev[nev++] = t->ring[t->tail++ % TEL_RING];
        unsigned nmk = 0;
        while (t->mtail != t->mhead)
            mk[nmk++] = t->marks[t->mtail++ % TEL_MARKS];
        tel_snapshot_t s = t->snap;
        bool have_snap = t->snap_new;
        t->snap_new = false;
        pthread_mutex_unlock(&t->mu);

        for (unsigned i = 0; i < nmk; i++)
            send_line(t, line, tel_format_mark(&mk[i], line, sizeof line));
        for (unsigned i = 0; i < nev; i++) {
            send_line(t, line, tel_format_event(&ev[i], line, sizeof line));
            if (ev[i].latency_us >= 0)
                t->lat[t->nlat++ % TEL_LAT_KEEP] = ev[i].latency_us;
            if (t->csv) {
                fprintf(t->csv, "%u,%.6f,%s,%s,%s,%.6g,%s,%lld,%lld,%.3f,%s,%d,%.3f,%s\n", ev[i].id,
                        (double)ev[i].t_detect_ns / 1e9, srt_state_name((srt_state_t)ev[i].from),
                        srt_state_name((srt_state_t)ev[i].to), srt_rule_name((srt_rule_t)ev[i].cause),
                        ev[i].value, srt_rule_unit((srt_rule_t)ev[i].cause),
                        (long long)ev[i].t_detect_ns, (long long)ev[i].t_deadline_ns,
                        ev[i].t_deadline_ns > 0
                            ? (double)(ev[i].t_detect_ns - ev[i].t_deadline_ns) / 1e3
                            : -1.0,
                        ev[i].cmd_mode >= 0 ? srt_arm_mode_name(ev[i].cmd_mode) : "none",
                        ev[i].ack ? 1 : 0, ev[i].latency_us, ack_state_name(ev[i].ack_state));
                fflush(t->csv);
            }
        }
        if (have_snap) {
            uint32_t n = t->nlat < TEL_LAT_KEEP ? t->nlat : TEL_LAT_KEEP;
            static double tmp[TEL_LAT_KEEP];
            memcpy(tmp, t->lat, n * sizeof(double));
            double p50 = srt_quantile(tmp, n, 0.50), p99 = srt_quantile(tmp, n, 0.99);
            double mx = n ? tmp[n - 1] : 0; /* sorted by srt_quantile */
            send_line(t, line, tel_format_state(&s, p50, p99, mx, n, line, sizeof line));
        }
        if (stop)
            return NULL;
    }
}

static int add_dest(tel_t *t, const char *spec)
{
    char host[128];
    int port;
    if (srt_parse_hostport(spec, host, sizeof host, &port) != 0)
        return -EINVAL;
    struct addrinfo hints, *ai = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    char ps[16];
    snprintf(ps, sizeof ps, "%d", port);
    if (getaddrinfo(host, ps, &hints, &ai) != 0 || !ai)
        return -EINVAL;
    memcpy(&t->dst[t->ndst], ai->ai_addr, ai->ai_addrlen);
    t->dstlen[t->ndst] = (socklen_t)ai->ai_addrlen;
    t->ndst++;
    freeaddrinfo(ai);
    return 0;
}

int tel_start(tel_t **out, const char *const *dests, int ndest, const char *csv_path, int prio,
              int period_ms)
{
    tel_t *t = calloc(1, sizeof *t);
    if (!t)
        return -ENOMEM;
    t->period_ms = period_ms > 0 ? period_ms : 20;
    t->sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (t->sock < 0) {
        free(t);
        return -errno;
    }
    for (int i = 0; i < ndest && t->ndst < TEL_MAX_DEST; i++)
        if (add_dest(t, dests[i]) != 0)
            srt_log("telemetry", "ignoring bad destination '%s' (want host:port)", dests[i]);
    if (csv_path) {
        t->csv = fopen(csv_path, "w");
        if (t->csv)
            fprintf(t->csv, "id,t_s,from,to,cause,value,unit,t_detect_ns,t_deadline_ns,"
                            "timer_late_us,cmd,ack,latency_us,ack_state\n");
        else
            srt_log("telemetry", "cannot open %s: %s", csv_path, strerror(errno));
    }
    srt_mutex_init_pi(&t->mu);
    pthread_condattr_t ca;
    pthread_condattr_init(&ca);
    pthread_condattr_setclock(&ca, CLOCK_MONOTONIC);
    pthread_cond_init(&t->cv, &ca);
    pthread_condattr_destroy(&ca);
    int rc = srt_thread_start(&t->th, prio, tel_thread, t, "telemetry");
    if (rc != 0) {
        close(t->sock);
        free(t);
        return rc;
    }
    *out = t;
    return 0;
}

void tel_publish_state(tel_t *t, const tel_snapshot_t *s)
{
    pthread_mutex_lock(&t->mu);
    t->snap = *s;
    t->snap_new = true;
    pthread_mutex_unlock(&t->mu);
}

void tel_publish_mark(tel_t *t, const tel_mark_t *m)
{
    pthread_mutex_lock(&t->mu);
    if (t->mhead - t->mtail < TEL_MARKS)
        t->marks[t->mhead++ % TEL_MARKS] = *m;
    pthread_cond_signal(&t->cv);
    pthread_mutex_unlock(&t->mu);
}

void tel_publish_event(tel_t *t, const tel_event_t *e)
{
    pthread_mutex_lock(&t->mu);
    if (t->head - t->tail < TEL_RING) /* drop on overflow rather than block */
        t->ring[t->head++ % TEL_RING] = *e;
    pthread_cond_signal(&t->cv);
    pthread_mutex_unlock(&t->mu);
}

void tel_stop(tel_t *t)
{
    if (!t)
        return;
    pthread_mutex_lock(&t->mu);
    t->stop = 1;
    pthread_cond_signal(&t->cv);
    pthread_mutex_unlock(&t->mu);
    pthread_join(t->th, NULL);
    if (t->csv)
        fclose(t->csv);
    close(t->sock);
    pthread_mutex_destroy(&t->mu);
    pthread_cond_destroy(&t->cv);
    free(t);
}
