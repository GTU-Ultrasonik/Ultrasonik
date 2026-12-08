/* File-format validators; see uc_files.h. */
#include "uc_files.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "uc_json.h"
#include "uc_msg.h"

static void say(uc_report_fn fn, void *ctx, int *count, const char *fmt, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 4, 5)))
#endif
    ;

#include <stdarg.h>
static void say(uc_report_fn fn, void *ctx, int *count, const char *fmt, ...)
{
    char buf[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    (*count)++;
    if (fn) fn(ctx, buf);
}

int uc_log_file_name(const char *started, char *out, size_t cap)
{
    size_t n = 0;
    const char *pre = "session_";
    for (const char *p = pre; *p; p++) {
        if (n + 1 >= cap) return 0;
        out[n++] = *p;
    }
    for (const char *p = started; *p; p++) {
        char c = *p == 'T' ? '_' : *p == ':' ? '-' : *p;
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' ||
              c == '-'))
            return 0; /* never a character Windows forbids */
        if (n + 1 >= cap) return 0;
        out[n++] = c;
    }
    const char *ext = ".jsonl";
    for (const char *p = ext; *p; p++) {
        if (n + 1 >= cap) return 0;
        out[n++] = *p;
    }
    out[n] = '\0';
    return 1;
}

/* ------------------------------------------------------------------ session log */

void uc_logcheck_init(uc_logcheck *c, int check_messages, uc_report_fn report, void *ctx)
{
    c->line = 0;
    c->last_rx = -INFINITY;
    c->check_messages = check_messages;
    c->problems = 0;
    c->report = report;
    c->ctx = ctx;
}

void uc_logcheck_line(uc_logcheck *c, const char *line, size_t n)
{
    static uj_tok toks[4096];
    uj_doc d;
    c->line++;
    while (n && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' ')) n--;
    size_t s = 0;
    while (s < n && (line[s] == ' ' || line[s] == '\t')) s++;
    if (s == n) return;
    if (uj_parse(&d, line + s, n - s, toks, 4096) != UJ_OK) {
        say(c->report, c->ctx, &c->problems, "line %ld: not json", c->line);
        return;
    }
    if (c->line == 1) {
        if (d.tok[0].type != UJ_OBJ || !uj_str_eq(&d, uj_get(&d, 0, "log"), UC_LOG_KIND) ||
            uj_get(&d, 0, "contract") < 0)
            say(c->report, c->ctx, &c->problems, "line 1: missing session header");
        return;
    }
    if (d.tok[0].type != UJ_OBJ) {
        say(c->report, c->ctx, &c->problems, "line %ld: not an object", c->line);
        return;
    }
    int rx = uj_get(&d, 0, "rx");
    if (!uj_is_num(&d, rx)) {
        say(c->report, c->ctx, &c->problems, "line %ld: rx missing", c->line);
        return;
    }
    double v = uj_num(&d, rx);
    if (v < c->last_rx) say(c->report, c->ctx, &c->problems, "line %ld: rx goes backwards", c->line);
    c->last_rx = v;
    int dir = uj_get(&d, 0, "dir");
    int in_out = uj_str_eq(&d, dir, "in") || uj_str_eq(&d, dir, "out");
    if (!in_out && !uj_str_eq(&d, dir, "note"))
        say(c->report, c->ctx, &c->problems, "line %ld: dir must be one of ('in', 'out', 'note')", c->line);
    int msg = uj_get(&d, 0, "msg");
    if (msg < 0 || d.tok[msg].type != UJ_OBJ) {
        say(c->report, c->ctx, &c->problems, "line %ld: msg missing", c->line);
    } else if (c->check_messages && in_out && !uj_str_eq(&d, uj_get(&d, 0, "peer"), "browser")) {
        uc_problem p[8];
        int np = uc_validate(&d, msg, p, 8);
        for (int k = 0; k < np && k < 8; k++) say(c->report, c->ctx, &c->problems, "line %ld: %s", c->line, p[k].text);
    }
}

/* ------------------------------------------------------------------ dataset (CSV) */

#define NCOL 12
static const char *const COLS[NCOL] = {"t_ms", "test", "run", "cmd_rpm", "top_level", "direct_pwm_pm",
                                        "rpm", "bottom_power_pm", "top_power_pm", "m1_state", "height_mm",
                                        "height_valid"};
static const int COL_INT[NCOL] = {1, 0, 1, 1, 1, 0, 1, 1, 1, 1, 0, 1};
static const int COL_EMPTY_OK[NCOL] = {0, 0, 0, 1, 0, 1, 0, 0, 0, 0, 1, 0};

/* splits one CSV line (no quoting is used in these files) */
static int split(const char *s, size_t n, const char **cell, size_t *len, int max)
{
    int k = 0;
    size_t start = 0;
    for (size_t i = 0; i <= n; i++) {
        if (i == n || s[i] == ',') {
            if (k < max) {
                cell[k] = s + start;
                len[k] = i - start;
            }
            k++;
            start = i + 1;
        }
    }
    return k;
}

int uc_validate_dataset_text(const char *text, size_t n, uc_report_fn report, void *ctx)
{
    int problems = 0, rows = 0;
    size_t pos = 0;
    long line = 0;
    /* last t_ms per (test, run) */
    enum { MAXKEY = 256 };
    static char keys[MAXKEY][96];
    static long last_t[MAXKEY];
    int nkeys = 0;
    while (pos < n) {
        size_t e = pos;
        while (e < n && text[e] != '\n') e++;
        size_t ln = e - pos;
        if (ln && text[pos + ln - 1] == '\r') ln--;
        const char *s = text + pos;
        pos = e + 1;
        line++;
        if (line == 1) {
            if (ln != strlen(UC_DATASET_COLUMNS) || memcmp(s, UC_DATASET_COLUMNS, ln) != 0) {
                say(report, ctx, &problems, "header must be %s", UC_DATASET_COLUMNS);
                return problems;
            }
            continue;
        }
        if (ln == 0) continue;
        rows++;
        const char *cell[NCOL + 4];
        size_t len[NCOL + 4];
        int nc = split(s, ln, cell, len, NCOL + 4);
        if (nc != NCOL) {
            say(report, ctx, &problems, "row %ld: %d columns", line, nc);
            continue;
        }
        for (int c = 0; c < NCOL; c++) {
            char v[64];
            size_t l = len[c] < 63 ? len[c] : 63;
            memcpy(v, cell[c], l);
            v[l] = '\0';
            if (c == 1) {
                if (!l) say(report, ctx, &problems, "row %ld: test empty", line);
                continue;
            }
            if (!l && COL_EMPTY_OK[c]) continue;
            char *end;
            double num = strtod(v, &end);
            if (!l || *end) {
                say(report, ctx, &problems, "row %ld: %s not a number", line, COLS[c]);
                continue;
            }
            if (!isfinite(num) || (COL_INT[c] && num != floor(num)))
                say(report, ctx, &problems, "row %ld: %s bad value '%s'", line, COLS[c], v);
        }
        if (!(len[4] == 1 && cell[4][0] >= '0' && cell[4][0] <= '3'))
            say(report, ctx, &problems, "row %ld: top_level must be 0..3", line);
        char key[96];
        snprintf(key, sizeof key, "%.*s\x1f%.*s", (int)(len[1] < 40 ? len[1] : 40), cell[1],
                 (int)(len[2] < 40 ? len[2] : 40), cell[2]);
        char tv[32];
        size_t tl = len[0] < 31 ? len[0] : 31;
        memcpy(tv, cell[0], tl);
        tv[tl] = '\0';
        char *end;
        long t = strtol(tv, &end, 10);
        if (tl && !*end) {
            int k = 0;
            for (; k < nkeys; k++)
                if (strcmp(keys[k], key) == 0) break;
            if (k < nkeys) {
                if (t < last_t[k])
                    say(report, ctx, &problems, "row %ld: t_ms goes backwards in ('%.*s', '%.*s')", line, (int)len[1],
                        cell[1], (int)len[2], cell[2]);
                last_t[k] = t;
            } else if (nkeys < MAXKEY) {
                strcpy(keys[nkeys], key);
                last_t[nkeys++] = t;
            }
        }
    }
    if (line == 0) say(report, ctx, &problems, "header must be %s", UC_DATASET_COLUMNS);
    else if (rows == 0) say(report, ctx, &problems, "no rows");
    return problems;
}

/* ------------------------------------------------------------------ model file */

int uc_validate_model_text(const char *text, size_t n, uc_report_fn report, void *ctx)
{
    static uj_tok toks[8192];
    uj_doc d;
    int problems = 0;
    if (uj_parse(&d, text, n, toks, 8192) != UJ_OK) {
        say(report, ctx, &problems, "not json");
        return problems;
    }
    if (d.tok[0].type != UJ_OBJ || !uj_str_eq(&d, uj_get(&d, 0, "model"), UC_MODEL_KIND)) {
        say(report, ctx, &problems, "model must be '%s'", UC_MODEL_KIND);
        return problems;
    }
    int ver = uj_get(&d, 0, "version");
    if (!uj_is_num(&d, ver) || uj_num(&d, ver) != 1.0) {
        say(report, ctx, &problems, "version must be 1");
        return problems;
    }
    int co = uj_get(&d, 0, "coefficients");
    if (co < 0 || d.tok[co].type != UJ_OBJ || d.tok[co].size == 0) {
        say(report, ctx, &problems, "coefficients missing");
        return problems;
    }
    for (int k = uj_first(&d, co); k >= 0; k = uj_next_key(&d, co, k)) {
        if (!uj_is_num(&d, k + 1)) {
            char name[128];
            uj_str(&d, k, name, sizeof name);
            say(report, ctx, &problems, "coefficient %s: finite number expected", name);
        }
    }
    return problems;
}
