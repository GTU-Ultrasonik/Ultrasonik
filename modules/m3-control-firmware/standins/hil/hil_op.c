#include "hil_op.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hil_rig.h" /* hil_new_session */

/* ---------------- JSON readers */

static const char *find_key(const char *s, size_t n, const char *key)
{
    char pat[64];
    int k = snprintf(pat, sizeof pat, "\"%s\":", key);
    if (k <= 0 || (size_t)k >= sizeof pat) return NULL;
    for (size_t i = 0; i + (size_t)k <= n; i++)
        if (!memcmp(s + i, pat, (size_t)k)) {
            for (i += (size_t)k; i < n && s[i] == ' '; i++) {} /* a config file has spaces */
            return s + i;
        }
    return NULL;
}

bool hil_json_num(const char *s, size_t n, const char *key, double *out)
{
    const char *v = find_key(s, n, key);
    if (!v) return false;
    char *end;
    double d = strtod(v, &end);
    if (end == v) return false;
    *out = d;
    return true;
}

bool hil_json_str(const char *s, size_t n, const char *key, char *out, size_t cap)
{
    const char *v = find_key(s, n, key);
    if (!v || *v != '"' || cap == 0) return false;
    size_t i = 0;
    for (v++; v < s + n && *v != '"'; v++)
        if (i + 1 < cap) out[i++] = *v;
    out[i] = '\0';
    return v < s + n;
}

bool hil_json_bool(const char *s, size_t n, const char *key, bool *out)
{
    const char *v = find_key(s, n, key);
    if (!v) return false;
    if ((size_t)(s + n - v) >= 4 && !memcmp(v, "true", 4)) { *out = true; return true; }
    if ((size_t)(s + n - v) >= 5 && !memcmp(v, "false", 5)) { *out = false; return true; }
    return false;
}

void hil_dgram_push(hil_dgrams_t *out, const char *s, int len)
{
    if (len <= 0 || (size_t)len >= HIL_DGRAM_MAX || out->n >= HIL_DGRAMS) return;
    memcpy(out->d[out->n], s, (size_t)len);
    out->len[out->n++] = (size_t)len;
}

/* ---------------- operator (M5) */

void hil_op_init(hil_op_t *o)
{
    memset(o, 0, sizeof *o);
    o->session = hil_new_session();
    o->next_id = 1;
    o->next_try = 0.05;
}

void hil_op_schedule(hil_op_t *o, double at, const char *cmd, const char *fields)
{
    unsigned i = 0;
    while (i < o->n_extra && !o->extra[i].done) i++; /* a sent one's place, or a new one */
    if (i >= HIL_OP_EXTRA) return;
    o->extra[i].at = at;
    snprintf(o->extra[i].cmd, sizeof o->extra[0].cmd, "%s", cmd);
    snprintf(o->extra[i].fields, sizeof o->extra[0].fields, "%s", fields ? fields : "");
    o->extra[i].done = false;
    if (i == o->n_extra) o->n_extra++;
}

static void command(hil_op_t *o, double now, const char *cmd, const char *fields, hil_dgrams_t *out)
{
    char buf[HIL_DGRAM_MAX];
    uint32_t rid = o->next_id++;
    snprintf(o->sent[rid % HIL_OP_RID], sizeof o->sent[0], "%s", cmd);
    int n = snprintf(buf, sizeof buf,
                     "{\"type\":\"command\",\"src\":\"m5\",\"session\":%lu,\"t\":%ld,\"request_id\":%lu,"
                     "\"cmd\":\"%s\"%s%s}",
                     (unsigned long)o->session, (long)(now * 1000.0), (unsigned long)rid, cmd,
                     fields && *fields ? "," : "", fields ? fields : "");
    hil_dgram_push(out, buf, n);
}

void hil_op_step(hil_op_t *o, double now, hil_dgrams_t *out)
{
    if (!o->started && now >= o->next_try) {
        o->next_try = now + HIL_OP_RETRY_S;
        command(o, now, o->reset_ok ? "start" : "reset", "", out);
    }
    for (unsigned i = 0; i < o->n_extra; i++)
        if (!o->extra[i].done && o->extra[i].at <= now) {
            o->extra[i].done = true;
            command(o, now, o->extra[i].cmd, o->extra[i].fields, out);
        }
}

static void receive_one(hil_op_t *o, double now, const char *d, size_t n)
{
    char type[16];
    if (n < 2 || d[0] != '{' || d[n - 1] != '}' || !hil_json_str(d, n, "type", type, sizeof type)) {
        o->bad_json++;
        return;
    }
    if (!strcmp(type, "status")) {
        memcpy(o->status, d, n);
        o->status[n] = '\0';
        o->status_len = n;
        o->have_status = true;
        if (!hil_json_str(d, n, "state", o->state, sizeof o->state)) o->state[0] = '\0';
        if (!hil_json_str(d, n, "fault", o->fault, sizeof o->fault)) o->fault[0] = '\0';
        o->status_rx_s = now;
        double t_ms = 0.0;
        hil_json_num(d, n, "t", &t_ms); /* the first "t": the status' own, before diag */
        o->status_t_s = t_ms / 1000.0;
        o->have_target = hil_json_num(d, n, "target_mm", &o->target_mm);
        o->n_status++;
    } else if (!strcmp(type, "ack")) {
        /* the ack as received, with the receive time added: {"rx_s":..,<ack fields>} */
        char prefix[48];
        int k = snprintf(prefix, sizeof prefix, "%s{\"rx_s\":%.3f,", o->n_acks ? "," : "", now);
        if (k > 0 && o->acks_len + (size_t)k + n < HIL_OP_ACKS_CAP) {
            memcpy(o->acks + o->acks_len, prefix, (size_t)k);
            memcpy(o->acks + o->acks_len + k, d + 1, n - 1);
            o->acks_len += (size_t)k + n - 1;
            o->acks[o->acks_len] = '\0';
            o->n_acks++;
        }
        double rid;
        bool ok = false;
        char reason[32] = "";
        {
            hil_ack_t *a = &o->ack_log[o->n_acks_seen++ % HIL_OP_ACK_LOG];
            memset(a, 0, sizeof *a);
            hil_json_str(d, n, "cmd", a->cmd, sizeof a->cmd);
            hil_json_str(d, n, "param", a->param, sizeof a->param);
            hil_json_str(d, n, "reason", a->reason, sizeof a->reason);
            hil_json_bool(d, n, "ok", &a->ok);
            a->have_applied = hil_json_num(d, n, "applied", &a->applied);
        }
        if (!hil_json_num(d, n, "request_id", &rid)) return;
        hil_json_bool(d, n, "ok", &ok);
        hil_json_str(d, n, "reason", reason, sizeof reason);
        const char *cmd = o->sent[(uint32_t)rid % HIL_OP_RID];
        if (!strcmp(cmd, "reset") && (ok || !strcmp(reason, "wrong_state")))
            o->reset_ok = true; /* wrong_state: already Idle (after a Stop), Start is next */
        if (!strcmp(cmd, "start") && ok && !o->started) {
            o->started = true;
            o->started_at = now;
            if (o->n_starts < sizeof o->start_times / sizeof o->start_times[0]) o->start_times[o->n_starts] = now;
            o->n_starts++;
        }
    }
}

void hil_op_receive(hil_op_t *o, double now, const char *udp, size_t len)
{
    size_t start = 0;
    for (size_t i = 0; i < len; i++)
        if (udp[i] == '\n') {
            if (i > start) receive_one(o, now, udp + start, i - start);
            start = i + 1;
        }
}

void hil_op_manual(hil_op_t *o) { o->next_try = INFINITY; }

void hil_op_restart(hil_op_t *o, double now)
{
    o->started = false;
    o->reset_ok = false;
    o->next_try = now;
}

/* ---------------- hold level (M4) */

void hil_level_init(hil_level_t *l, double level_mm, uint64_t clock_seed)
{
    memset(l, 0, sizeof *l);
    l->session = hil_new_session();
    l->clock_offset_ms = 1000000 + (int64_t)(clock_seed % 100000u);
    hil_rng_seed(&l->rng, clock_seed ^ 0x9e3779b97f4a7c15ull);
    l->changes[0].at = -1e9;
    l->changes[0].mm = level_mm;
    l->n_changes = 1;
}

void hil_level_set(hil_level_t *l, double at, double mm)
{
    if (l->n_changes >= HIL_LEVEL_CHANGES) { /* forget the oldest */
        memmove(&l->changes[0], &l->changes[1], sizeof l->changes - sizeof l->changes[0]);
        l->changes[0].at = -1e9;
        l->n_changes--;
    }
    unsigned i = l->n_changes++;
    while (i > 0 && l->changes[i - 1].at > at) { /* keep them in time order */
        l->changes[i] = l->changes[i - 1];
        i--;
    }
    l->changes[i].at = at;
    l->changes[i].mm = mm;
}

void hil_level_wave(hil_level_t *l, double from_s, double amp_mm, double freq_hz, double max_delay_s)
{
    l->wave_from_s = from_s;
    l->amp_mm = amp_mm;
    l->freq_hz = freq_hz;
    l->max_delay_s = max_delay_s;
    l->next_send = from_s; /* first points when the wave starts */
}

double hil_level_at(const hil_level_t *l, double t)
{
    double mm = l->changes[0].mm;
    for (unsigned i = 0; i < l->n_changes; i++)
        if (l->changes[i].at <= t) mm = l->changes[i].mm;
    if (l->amp_mm != 0.0 && t >= l->wave_from_s)
        mm += l->amp_mm * sin(2.0 * 3.14159265358979323846 * l->freq_hz * (t - l->wave_from_s));
    return mm;
}

static void level_send(hil_level_t *l, double now);

void hil_level_step(hil_level_t *l, double now, hil_dgrams_t *out)
{
    if (now >= l->next_send) level_send(l, now);
    for (;;) { /* deliver what is due, earliest first */
        int k = -1;
        for (unsigned i = 0; i < l->n_in_flight; i++)
            if (l->in_flight[i].due <= now && (k < 0 || l->in_flight[i].due < l->in_flight[k].due)) k = (int)i;
        if (k < 0) break;
        hil_dgram_push(out, l->in_flight[k].d, (int)l->in_flight[k].len);
        l->in_flight[k] = l->in_flight[--l->n_in_flight];
    }
}

static void level_send(hil_level_t *l, double now)
{
    l->next_send += 1.0 / 30.0;
    char buf[HIL_DGRAM_MAX];
    int n = snprintf(buf, sizeof buf, "{\"type\":\"target_points\",\"src\":\"m4\",\"session\":%lu,\"t\":%ld,\"points\":[",
                     (unsigned long)l->session, (long)((long long)(now * 1000.0) + l->clock_offset_ms));
    for (int k = 0; k < 7 && n > 0 && (size_t)n < sizeof buf; k++) { /* now .. now + 200 ms */
        double ts = now + k * 0.0333;
        n += snprintf(buf + n, sizeof buf - (size_t)n, "%s{\"t\":%ld,\"h\":%.1f,\"ff\":0,\"top\":0}", k ? "," : "",
                      (long)((long long)(ts * 1000.0) + l->clock_offset_ms), hil_level_at(l, ts));
    }
    if (n > 0 && (size_t)n + 2 < sizeof buf) {
        n += snprintf(buf + n, sizeof buf - (size_t)n, "]}");
        if (l->n_in_flight < HIL_LEVEL_IN_FLIGHT) {
            unsigned i = l->n_in_flight++;
            l->in_flight[i].due = now + (l->max_delay_s > 0.0 ? hil_rng_uniform(&l->rng) * l->max_delay_s : 0.0);
            memcpy(l->in_flight[i].d, buf, (size_t)n);
            l->in_flight[i].len = (size_t)n;
        }
        l->sent++;
    }
}
