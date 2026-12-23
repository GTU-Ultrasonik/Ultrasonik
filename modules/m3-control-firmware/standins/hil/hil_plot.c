#include "hil_plot.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COLS 10
#define W 1100.0
#define X0 70.0
#define X1 1080.0

typedef struct { /* a CSV of numbers; empty fields are NaN, a state name is its index */
    double *v;   /* rows x COLS */
    size_t rows;
} table_t;

static double field(const char *s)
{
    static const char *const STATES[4] = {"Idle", "Launch", "Run", "Fault"};
    for (int i = 0; i < 4; i++)
        if (!strcmp(s, STATES[i])) return i;
    char *end;
    double v = strtod(s, &end);
    return end == s ? NAN : v;
}

static bool load(table_t *t, const char *path)
{
    char line[512];
    size_t cap = 0;
    memset(t, 0, sizeof *t);
    FILE *f = fopen(path, "r");
    if (!f) return false;
    if (!fgets(line, sizeof line, f)) line[0] = '\0'; /* header */
    while (fgets(line, sizeof line, f)) {
        if (t->rows == cap) {
            cap = cap ? 2 * cap : 4096;
            double *v = realloc(t->v, cap * COLS * sizeof *v);
            if (!v) break;
            t->v = v;
        }
        double *row = t->v + t->rows * COLS;
        char *p = line;
        for (int c = 0; c < COLS; c++) {
            char *end = p + strcspn(p, ",\r\n");
            bool more = *end == ',';
            *end = '\0';
            row[c] = field(p);
            p = more ? end + 1 : end;
        }
        if (!isnan(row[0])) t->rows++;
    }
    fclose(f);
    if (t->rows > 1) return true;
    free(t->v);
    return false;
}

typedef struct { /* one plot area */
    double y0, y1, lo, hi, t1;
} axes_t;

static double px(const axes_t *a, double t) { return X0 + (X1 - X0) * t / a->t1; }
static double py(const axes_t *a, double v)
{
    double c = v < a->lo ? a->lo : v > a->hi ? a->hi : v;
    return a->y1 - (a->y1 - a->y0) * (c - a->lo) / (a->hi - a->lo);
}

static void head(FILE *f, double h, const char *title)
{
    fprintf(f, "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 %.0f %.0f\" font-family=\"sans-serif\" "
               "font-size=\"13\"><rect width=\"100%%\" height=\"100%%\" fill=\"#fff\"/>"
               "<text x=\"%.0f\" y=\"24\" font-size=\"17\">%s</text>\n", W, h, X0, title);
}

static void grid(FILE *f, const axes_t *a, double step, const char *label, bool time_labels)
{
    for (double v = a->lo; v <= a->hi + 1e-9; v += step)
        fprintf(f, "<path d=\"M%.0f %.1fH%.0f\" stroke=\"#ddd\"/><text x=\"%.0f\" y=\"%.1f\" text-anchor=\"end\">%g</text>\n",
                X0, py(a, v), X1, X0 - 6, py(a, v) + 4, v);
    double ts = 1.0;
    while (a->t1 / ts > 12.0) ts *= a->t1 / ts > 24.0 && ts < 10.0 ? 5.0 : 2.0;
    for (double t = 0.0; t <= a->t1 + 1e-9; t += ts) {
        fprintf(f, "<path d=\"M%.1f %.0fV%.0f\" stroke=\"#eee\"/>", px(a, t), a->y0, a->y1);
        if (time_labels) fprintf(f, "<text x=\"%.1f\" y=\"%.0f\" text-anchor=\"middle\">%g s</text>\n", px(a, t), a->y1 + 18, t);
    }
    fprintf(f, "<text transform=\"translate(18 %.0f) rotate(-90)\" text-anchor=\"middle\">%s</text>\n",
            (a->y0 + a->y1) / 2, label);
}

/* A line through one column, at most about 2 points per pixel (each bucket's lowest and highest). */
static void curve(FILE *f, const table_t *t, const axes_t *a, int col, const char *style)
{
    size_t bucket = t->rows / 1000 + 1;
    bool pen = false;
    fputs("<path fill=\"none\" d=\"", f);
    for (size_t i = 0; i < t->rows; i += bucket) {
        size_t lo = t->rows, hi = 0;
        for (size_t k = i; k < i + bucket && k < t->rows; k++) {
            double v = t->v[k * COLS + col];
            if (isnan(v)) continue;
            if (lo == t->rows || v < t->v[lo * COLS + col]) lo = k;
            if (lo == k || v > t->v[hi * COLS + col]) hi = k;
        }
        if (lo == t->rows) {
            pen = false; /* a gap stays a gap */
            continue;
        }
        size_t first = lo < hi ? lo : hi, second = lo < hi ? hi : lo;
        fprintf(f, "%c%.1f %.1f", pen ? 'L' : 'M', px(a, t->v[first * COLS]), py(a, t->v[first * COLS + col]));
        if (second != first) fprintf(f, "L%.1f %.1f", px(a, t->v[second * COLS]), py(a, t->v[second * COLS + col]));
        pen = true;
    }
    fprintf(f, "\" %s/>\n", style);
}

static void legend(FILE *f, double x, double y, const char *colour, const char *text)
{
    fprintf(f, "<path d=\"M%.0f %.0fh22\" stroke=\"%s\" stroke-width=\"3\"/><text x=\"%.0f\" y=\"%.0f\">%s</text>\n", x,
            y - 4, colour, x + 28, y, text);
}

bool hil_plot_trace(const char *csv_path, const char *svg_path, const char *title)
{
    static const char *const SHADE[4] = {"#eeeeee", "#d8e4f8", "#d8f0d8", "#f8d8d8"};
    static const char *const NAMES[4] = {"Idle", "Launch", "Run", "Fault"};
    table_t t;
    if (!load(&t, csv_path)) return false;
    FILE *f = fopen(svg_path, "w");
    if (!f) {
        free(t.v);
        return false;
    }
    double t1 = t.v[(t.rows - 1) * COLS];
    axes_t h = {60, 400, 0, 1000, t1}, n = {430, 640, 0, 6000, t1};
    head(f, 700, title);
    size_t from = 0;
    unsigned labels = 0;
    for (size_t i = 1; i <= t.rows; i++) { /* board states */
        double s = t.v[from * COLS + 8];
        if (i < t.rows && (t.v[i * COLS + 8] == s || (isnan(s) && isnan(t.v[i * COLS + 8])))) continue;
        if (!isnan(s)) {
            double a = px(&h, t.v[from * COLS]), b = px(&h, t.v[(i < t.rows ? i : t.rows - 1) * COLS]);
            fprintf(f, "<path d=\"M%.1f %.0fH%.1fV%.0fH%.1fz\" fill=\"%s\"/><text x=\"%.1f\" y=\"%.0f\" font-size=\"11\">%s</text>\n",
                    a, h.y0, b, n.y1, a, SHADE[(int)s & 3], a + 3, h.y0 + 13 + 14 * (labels++ % 3u), NAMES[(int)s & 3]);
        }
        from = i;
    }
    grid(f, &h, 200, "height (mm)", false);
    grid(f, &n, 2000, "speed (rpm)", true);
    curve(f, &t, &h, 2, "stroke=\"#ef8a17\" stroke-width=\"1\"");
    curve(f, &t, &h, 4, "stroke=\"#777\" stroke-dasharray=\"6 4\"");
    curve(f, &t, &h, 3, "stroke=\"#1f77b4\" stroke-width=\"1.5\"");
    curve(f, &t, &h, 1, "stroke=\"#111\" stroke-width=\"1.8\"");
    curve(f, &t, &n, 6, "stroke=\"#c0392b\" stroke-width=\"1.3\"");
    curve(f, &t, &n, 5, "stroke=\"#1e8449\" stroke-width=\"1.6\"");
    legend(f, 70, 48, "#111", "ball (simulated)");
    legend(f, 215, 48, "#ef8a17", "height sent by M2");
    legend(f, 380, 48, "#1f77b4", "board's target");
    legend(f, 520, 48, "#777", "reference");
    legend(f, 70, 684, "#c0392b", "blower target in M1");
    legend(f, 250, 684, "#1e8449", "blower speed");
    fputs("</svg>\n", f);
    free(t.v);
    return fclose(f) == 0;
}

bool hil_plot_fan_timing(const char *csv_path, const char *svg_path, const char *title)
{
    table_t t;
    if (!load(&t, csv_path)) return false;
    FILE *f = fopen(svg_path, "w");
    if (!f) {
        free(t.v);
        return false;
    }
    double top = 14.0;
    for (size_t i = 0; i < t.rows; i++)
        if (t.v[i * COLS + 3] > top) top = ceil(t.v[i * COLS + 3] / 10.0) * 10.0;
    axes_t a = {60, 400, 0, top, t.v[(t.rows - 1) * COLS]};
    head(f, 450, title);
    grid(f, &a, top > 20.0 ? 10 : 2, "time since the last fan_cmd (ms)", true);
    curve(f, &t, &a, 3, "stroke=\"#1f77b4\" stroke-width=\"1\"");
    fprintf(f, "<path d=\"M%.0f %.1fH%.0f\" stroke=\"#c0392b\" stroke-width=\"2\" stroke-dasharray=\"8 5\"/>\n", X0,
            py(&a, 12.0), X1);
    legend(f, 70, 48, "#1f77b4", "interval");
    legend(f, 170, 48, "#c0392b", "limit 12 ms (R3.4)");
    fputs("</svg>\n", f);
    free(t.v);
    return fclose(f) == 0;
}
