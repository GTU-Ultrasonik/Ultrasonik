/*
 * Dashboard-to-ball trace (IT-07, T5.9b).
 *
 * For one parameter change in a session log it finds five events, all on the gateway's
 * receive clock:
 *   1. the command sent to the module      (dir out, type command)
 *   2. its ack                             (same request_id, from that module)
 *   3. the target change in M3's status    (target_mm moves by more than 1 mm)
 *   4. the blower-speed change in status   (rpm moves by more than max(50 rpm, 3 %))
 *   5. the ball within 20 mm of the new target in height (filtered, else raw)
 *
 *   trace LOG [--param target_mm | --request-id N] [--occurrence K] [--out DIR]
 *
 * Writes trace_<request_id>.md, .csv and .png (the five events on one graph, drawn by the
 * built-in renderer). The log is streamed twice; only the samples near the change are kept.
 * The times show order and spacing; on their own they support, but do not prove, that the
 * change caused the movement.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ev.h"
#include "gw_trace.h"
#include "raster.h"
#include "uc_json.h"

int main(int argc, char **argv)
{
    const char *log = NULL, *param = NULL, *outdir = ".";
    long want_rid = -1;
    int occurrence = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--param") && i + 1 < argc) param = argv[++i];
        else if (!strcmp(argv[i], "--request-id") && i + 1 < argc) want_rid = atol(argv[++i]);
        else if (!strcmp(argv[i], "--occurrence") && i + 1 < argc) occurrence = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--out") && i + 1 < argc) outdir = argv[++i];
        else if (argv[i][0] != '-' && !log) log = argv[i];
        else log = NULL, i = argc;
    }
    if (!log) {
        printf("usage: trace LOG [--param NAME | --request-id N] [--occurrence K] [--out DIR]\n");
        return 2;
    }
    static gw_trace_result R;
    int r = gw_trace(log, param, want_rid, occurrence, &R);
    if (r == -1) {
        printf("cannot read %s\n", log);
        return 1;
    }
    if (r == -2) {
        printf("no matching command in the log\n");
        return 1;
    }
    double *times = R.times, t_cmd = R.t_cmd, new_target = R.new_target;
    long rid = R.rid;
    const char *pname = R.param, *pvalue = R.value;
    int complete = R.complete, in_order = R.in_order;
    ev_mkdirs(outdir);
    char path[1200];
    snprintf(path, sizeof path, "%s/trace_%ld.csv", outdir, rid);
    FILE *f = fopen(path, "w");
    if (f) {
        fprintf(f, "event,rx_ms,since_command_ms\n");
        for (int k = 0; k < GW_TRACE_NEV; k++) {
            if (times[k] < 0) fprintf(f, "%s,,\n", GW_TRACE_EVENTS[k]);
            else fprintf(f, "%s,%.1f,%.1f\n", GW_TRACE_EVENTS[k], times[k], times[k] - t_cmd);
        }
        fclose(f);
        printf("%s\n", path);
    }
    snprintf(path, sizeof path, "%s/trace_%ld.md", outdir, rid);
    f = fopen(path, "w");
    if (f) {
        char nt[32];
        if (isnan(new_target)) snprintf(nt, sizeof nt, "None");
        else uj_fmt_double(nt, new_target);
        fprintf(f, "# Dashboard-to-ball trace \xe2\x80\x94 request %ld\n\n", rid);
        fprintf(f, "Change: `%s` \xe2\x86\x92 %s; new target %s mm. All times on the gateway's receive clock.\n\n",
                pname[0] ? pname : "None", pvalue[0] ? pvalue : "None", nt);
        fprintf(f, "| # | Event | rx (ms) | since command (ms) |\n|---|---|---|---|\n");
        for (int k = 0; k < GW_TRACE_NEV; k++) {
            if (times[k] < 0) fprintf(f, "| %d | %s | \xe2\x80\x94 | \xe2\x80\x94 |\n", k + 1, GW_TRACE_EVENTS[k]);
            else fprintf(f, "| %d | %s | %.1f | %.1f |\n", k + 1, GW_TRACE_EVENTS[k], times[k], times[k] - t_cmd);
        }
        fprintf(f, "\nComplete: %s; in order: %s.\n", complete ? "yes" : "no", in_order ? "yes" : "no");
        fclose(f);
        printf("%s\n", path);
    }

    /* graph */
    enum { W = 1265, H = 495 };
    static uint32_t px[W * H];
    rs_canvas c;
    rs_init(&c, px, W, H);
    rs_clear(&c, RS_HEX(0xFFFFFF));
    double last = t_cmd;
    for (int k = 0; k < GW_TRACE_NEV; k++)
        if (times[k] > last) last = times[k];
    rs_axes ax = {-1000, last - t_cmd + 1500, 0, 1, 70, 40, 900, 395};
    double lo = 1e9, hi = -1e9;
    for (int k = 0; k < R.target.n; k++) { lo = fmin(lo, R.target.v[k]); hi = fmax(hi, R.target.v[k]); }
    for (int k = 0; k < R.height.n; k++) { lo = fmin(lo, R.height.v[k]); hi = fmax(hi, R.height.v[k]); }
    if (lo > hi) { lo = 0; hi = 1000; }
    double pad = (hi - lo) * 0.08 + 5;
    ax.y0 = lo - pad;
    ax.y1 = hi + pad;
    rs_axes ax2 = ax;
    double rlo = 1e9, rhi = -1e9;
    for (int k = 0; k < R.rpm.n; k++) { rlo = fmin(rlo, R.rpm.v[k]); rhi = fmax(rhi, R.rpm.v[k]); }
    if (rlo > rhi) { rlo = 0; rhi = 1; }
    ax2.y0 = rlo - (rhi - rlo) * 0.08 - 1;
    ax2.y1 = rhi + (rhi - rlo) * 0.08 + 1;
    uint32_t ink = RS_HEX(0x222222), grid = RS_HEX(0xE6E6E6);
    char lab[160];
    for (int k = 0; k <= 5; k++) { /* grid and ticks */
        double yv = ax.y0 + (ax.y1 - ax.y0) * k / 5.0;
        int y = (int)rs_map_y(&ax, yv);
        rs_hline(&c, ax.px, ax.px + ax.pw, y, grid);
        snprintf(lab, sizeof lab, "%.0f", yv);
        rs_text_right(&c, &font_small, ax.px - 6, y - 7, lab, ink);
        double rv = ax2.y0 + (ax2.y1 - ax2.y0) * k / 5.0;
        snprintf(lab, sizeof lab, "%.0f", rv);
        rs_text(&c, &font_small, ax.px + ax.pw + 6, y - 7, lab, RS_HEX(0x777777));
    }
    for (int k = 0; k <= 8; k++) {
        double xv = ax.x0 + (ax.x1 - ax.x0) * k / 8.0;
        int x = (int)rs_map_x(&ax, xv);
        rs_vline(&c, x, ax.py, ax.py + ax.ph, grid);
        snprintf(lab, sizeof lab, "%.0f", xv);
        rs_text_center(&c, &font_small, x, ax.py + ax.ph + 4, lab, ink);
    }
    rs_rect(&c, ax.px, ax.py, ax.pw + 1, ax.ph + 1, RS_HEX(0x999999));
    for (int k = 0; k < R.target.n; k++) R.target.t[k] -= t_cmd;
    for (int k = 0; k < R.height.n; k++) R.height.t[k] -= t_cmd;
    for (int k = 0; k < R.rpm.n; k++) R.rpm.t[k] -= t_cmd;
    rs_series(&c, &ax2, R.rpm.t, R.rpm.v, R.rpm.n, RS_HEX(0x9A9A9A), 1.0, 1);
    rs_series(&c, &ax, R.target.t, R.target.v, R.target.n, RS_HEX(0x1F77B4), 1.6, 0);
    rs_series(&c, &ax, R.height.t, R.height.v, R.height.n, RS_HEX(0xFF7F0E), 1.6, 0);
    static const uint32_t ev_col[GW_TRACE_NEV] = {RS_HEX(0x2CA02C), RS_HEX(0xD62728), RS_HEX(0x9467BD), RS_HEX(0x8C564B),
                                         RS_HEX(0xE377C2)};
    int ly = 60;
    rs_text(&c, &font_bold, 1000, 40, "Legend", ink);
    rs_hline(&c, 1000, 1024, ly + 7, RS_HEX(0x1F77B4));
    rs_text(&c, &font_small, 1030, ly, "target (mm)", ink);
    ly += 18;
    rs_hline(&c, 1000, 1024, ly + 7, RS_HEX(0xFF7F0E));
    rs_text(&c, &font_small, 1030, ly, "height (mm)", ink);
    ly += 18;
    rs_hline_dashed(&c, 1000, 1024, ly + 7, RS_HEX(0x9A9A9A), 4, 3);
    rs_text(&c, &font_small, 1030, ly, "blower (rpm)", ink);
    ly += 24;
    for (int k = 0; k < GW_TRACE_NEV; k++) {
        if (times[k] < 0) continue;
        double x = times[k] - t_cmd;
        rs_vline_dashed(&c, (int)rs_map_x(&ax, x), ax.py, ax.py + ax.ph, ev_col[k], 5, 4);
        rs_vline_dashed(&c, 1012, ly, ly + 13, ev_col[k], 3, 2);
        snprintf(lab, sizeof lab, "%d %s (+%.0f ms)", k + 1, GW_TRACE_EVENTS[k], x);
        rs_text(&c, &font_small, 1030, ly, lab, ink);
        ly += 18;
    }
    snprintf(lab, sizeof lab, "IT-07 trace: %s \xe2\x86\x92 %s", pname[0] ? pname : "None", pvalue[0] ? pvalue : "None");
    rs_text_center(&c, &font_bold, ax.px + ax.pw / 2, 12, lab, ink);
    rs_text_center(&c, &font_small, ax.px + ax.pw / 2, ax.py + ax.ph + 24, "ms since command (gateway clock)", ink);
    rs_text_up(&c, &font_small, 14, ax.py + ax.ph / 2 + 10, "mm", ink);
    size_t cap = rs_png_bound(W, H);
    uint8_t *png = (uint8_t *)malloc(cap);
    size_t pn = png ? rs_png(&c, png, cap) : 0;
    snprintf(path, sizeof path, "%s/trace_%ld.png", outdir, rid);
    f = pn ? fopen(path, "wb") : NULL;
    if (f) {
        fwrite(png, 1, pn, f);
        fclose(f);
        printf("%s\n", path);
    }
    free(png);
    printf("%s%s\n", complete ? "complete" : "INCOMPLETE", in_order ? " in order" : "");
    gw_trace_free(&R);
    return complete && in_order ? 0 : 1;
}
