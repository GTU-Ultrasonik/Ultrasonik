/* Dashboard-to-ball trace computation (IT-07); see gw_trace.h. */
#include "gw_trace.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gw_log.h"
#include "uc_json.h"

const char *const GW_TRACE_EVENTS[GW_TRACE_NEV] = {"command", "ack", "target_change", "speed_change", "ball_at_target"};
#define BALL_TOL_MM 20.0
#define TARGET_TOL_MM 1.0

static void push(gw_series *s, double t, double v)
{
    if (s->n == s->cap) {
        s->cap = s->cap ? s->cap * 2 : 1024;
        s->t = (double *)realloc(s->t, sizeof(double) * (size_t)s->cap);
        s->v = (double *)realloc(s->v, sizeof(double) * (size_t)s->cap);
    }
    s->t[s->n] = t;
    s->v[s->n] = v;
    s->n++;
}

static int height_of(const uj_doc *d, int m, double *out)
{
    if (uj_bool(d, uj_get(d, m, "filt_valid")) && uj_is_num(d, uj_get(d, m, "filt_mm"))) {
        *out = uj_num(d, uj_get(d, m, "filt_mm"));
        return 1;
    }
    if (uj_bool(d, uj_get(d, m, "raw_valid")) && uj_is_num(d, uj_get(d, m, "raw_mm"))) {
        *out = uj_num(d, uj_get(d, m, "raw_mm"));
        return 1;
    }
    return 0;
}


int gw_trace(const char *log, const char *param, long want_rid, int occurrence, gw_trace_result *res)
{
    memset(res, 0, sizeof *res);
    static uj_tok tok[4096];
    gw_lines r;
    /* pass 1: the command, and the last status before it */
    if (gw_lines_open(&r, log) != 0) return -1;
    double t_cmd = -1, target0 = NAN, rpm0 = NAN, last_target = NAN, last_rpm = NAN;
    long rid = -1;
    char module[8] = "", pname[64] = "", pvalue[64] = "";
    int seen = 0;
    long n;
    while ((n = gw_lines_next(&r)) >= 0) {
        uj_doc d;
        if (n == 0 || uj_parse(&d, r.line, (size_t)n, tok, 4096) != UJ_OK) continue;
        int m = uj_get(&d, 0, "msg");
        if (m < 0) continue;
        int ty = uj_get(&d, m, "type");
        if (uj_str_eq(&d, ty, "status")) {
            int tm = uj_get(&d, m, "target_mm");
            last_target = uj_is_num(&d, tm) ? uj_num(&d, tm) : NAN;
            last_rpm = uj_is_num(&d, uj_get(&d, m, "rpm")) ? uj_num(&d, uj_get(&d, m, "rpm")) : NAN;
        }
        if (!uj_str_eq(&d, uj_get(&d, 0, "dir"), "out") || !uj_str_eq(&d, ty, "command")) continue;
        long this_rid = (long)uj_i64(&d, uj_get(&d, m, "request_id"));
        if (want_rid >= 0 && this_rid != want_rid) continue;
        if (param && !uj_str_eq(&d, uj_get(&d, m, "param"), param)) continue;
        if (seen++ < occurrence) continue;
        t_cmd = uj_num(&d, uj_get(&d, 0, "rx"));
        rid = this_rid;
        uj_str(&d, uj_get(&d, 0, "peer"), module, sizeof module);
        int pt = uj_get(&d, m, "param");
        if (pt >= 0) uj_str(&d, pt, pname, sizeof pname);
        int vt = uj_get(&d, m, "value");
        if (vt >= 0) {
            size_t vl;
            const char *raw = uj_raw(&d, vt, &vl);
            snprintf(pvalue, sizeof pvalue, "%.*s", (int)vl, raw);
        }
        target0 = last_target;
        rpm0 = last_rpm;
        break;
    }
    gw_lines_close(&r);
    if (t_cmd < 0) return -2;
    /* pass 2: events and the samples for the graph */
    double times[GW_TRACE_NEV] = {t_cmd, -1, -1, -1, -1};
    double new_target = NAN;
    gw_series *s_target = &res->target, *s_rpm = &res->rpm, *s_height = &res->height;
    gw_lines_open(&r, log);
    while ((n = gw_lines_next(&r)) >= 0) {
        uj_doc d;
        if (n == 0 || uj_parse(&d, r.line, (size_t)n, tok, 4096) != UJ_OK) continue;
        int m = uj_get(&d, 0, "msg");
        if (m < 0) continue;
        double rx = uj_num(&d, uj_get(&d, 0, "rx"));
        int ty = uj_get(&d, m, "type");
        int is_status = uj_str_eq(&d, ty, "status"), is_height = uj_str_eq(&d, ty, "height");
        double h;
        int keep = rx >= t_cmd - 1500 && rx <= t_cmd + 15000; /* graph window */
        if (is_status && keep) {
            int tm = uj_get(&d, m, "target_mm");
            if (uj_is_num(&d, tm)) push(s_target, rx, uj_num(&d, tm));
            push(s_rpm, rx, uj_num(&d, uj_get(&d, m, "rpm")));
        } else if (is_height && keep && height_of(&d, m, &h)) {
            push(s_height, rx, h);
        }
        if (rx < t_cmd) continue;
        if (times[1] < 0 && uj_str_eq(&d, ty, "ack") && (long)uj_i64(&d, uj_get(&d, m, "request_id")) == rid &&
            uj_str_eq(&d, uj_get(&d, 0, "peer"), module))
            times[1] = rx;
        if (is_status && times[1] >= 0) {
            int tt = uj_get(&d, m, "target_mm");
            int have_tm = uj_is_num(&d, tt);
            double tm = uj_num(&d, tt);
            if (times[2] < 0 && have_tm && !isnan(target0) && fabs(tm - target0) > TARGET_TOL_MM) {
                times[2] = rx;
                new_target = tm;
            }
            int rt = uj_get(&d, m, "rpm");
            double rpm = uj_num(&d, rt);
            double lim = fabs(rpm0) * 0.03 > 50.0 ? fabs(rpm0) * 0.03 : 50.0;
            if (times[3] < 0 && times[2] >= 0 && uj_is_num(&d, rt) && !isnan(rpm0) && fabs(rpm - rpm0) > lim)
                times[3] = rx;
            if (!isnan(new_target) && have_tm) new_target = tm;
        }
        if (is_height && times[3] >= 0 && times[4] < 0 && !isnan(new_target) && height_of(&d, m, &h) &&
            fabs(h - new_target) <= BALL_TOL_MM)
            times[4] = rx;
    }
    gw_lines_close(&r);

    res->rid = rid;
    res->t_cmd = t_cmd;
    res->new_target = new_target;
    memcpy(res->times, times, sizeof times);
    snprintf(res->param, sizeof res->param, "%s", pname);
    snprintf(res->value, sizeof res->value, "%s", pvalue);
    snprintf(res->module, sizeof res->module, "%s", module);
    res->complete = 1;
    res->in_order = 1;
    for (int k = 0; k < GW_TRACE_NEV; k++) res->complete &= times[k] >= 0;
    for (int k = 1; k < GW_TRACE_NEV; k++) res->in_order &= res->complete && times[k - 1] <= times[k];
    return 0;
}

void gw_trace_free(gw_trace_result *r)
{
    free(r->target.t); free(r->target.v); free(r->rpm.t); free(r->rpm.v); free(r->height.t); free(r->height.v);
    memset(r, 0, sizeof *r);
}
