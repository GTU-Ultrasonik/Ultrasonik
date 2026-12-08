/* Session log writer and line reader; see gw_log.h. */
#include "gw_log.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "ev.h"
#include "uc_files.h"
#include "uc_json.h"
#include "uc_tables.h"

static void append(gw_log *l, const char *s, size_t n)
{
    if (l->len + n > sizeof l->buf) gw_log_flush(l);
    if (n > sizeof l->buf) { /* larger than the whole buffer: write directly */
        fwrite(s, 1, n, l->f);
        return;
    }
    memcpy(l->buf + l->len, s, n);
    l->len += n;
}

int gw_log_open(gw_log *l, const char *dir, const char *extra_json)
{
    memset(l, 0, sizeof *l);
    ev_mkdirs(dir);
    char started[32], name[96];
    ev_local_time(started, sizeof started);
    if (!uc_log_file_name(started, name, sizeof name)) return -1;
    snprintf(l->path, sizeof l->path, "%s/%s", dir, name);
    for (int k = 1; ev_file_exists(l->path) && k < 1000; k++) { /* two gateways started in the same second */
        char alt[128];
        snprintf(alt, sizeof alt, "%.*s_%d.jsonl", (int)(strlen(name) - 6), name, k);
        snprintf(l->path, sizeof l->path, "%s/%s", dir, alt);
    }
    l->f = fopen(l->path, "wb");
    if (!l->f) return -1;
    for (char *p = started; *p; p++)
        if (*p == ':') *p = '-';
    char head[512];
    int n = snprintf(head, sizeof head, "{\"log\": \"%s\", \"contract\": \"%s\", \"started\": \"%s\"%s%s}\n",
                     UC_LOG_KIND, UC_VERSION_STR, started, extra_json ? ", " : "", extra_json ? extra_json : "");
    append(l, head, (size_t)n);
    gw_log_flush(l);
    return 0;
}

void gw_log_write(gw_log *l, double rx_ms, const char *dir, const char *peer, const char *msg, size_t msg_len)
{
    if (!l || !l->f) return;
    char head[160];
    char rx[40];
    uj_fmt_double(rx, floor(rx_ms * 1000.0 + 0.5) / 1000.0);
    int n = snprintf(head, sizeof head, "{\"rx\":%s,\"dir\":\"%s\",\"peer\":\"%s\",\"msg\":", rx, dir, peer);
    append(l, head, (size_t)n);
    append(l, msg, msg_len);
    append(l, "}\n", 2);
    l->lines++;
    double now = ev_now_ms();
    if (now - l->last_flush > 500.0) gw_log_flush(l);
}

void gw_log_flush(gw_log *l)
{
    if (!l->f) return;
    if (l->len) fwrite(l->buf, 1, l->len, l->f);
    l->len = 0;
    fflush(l->f);
    l->last_flush = ev_now_ms();
}

void gw_log_close(gw_log *l)
{
    if (!l->f) return;
    gw_log_flush(l);
    fclose(l->f);
    l->f = NULL;
}

int gw_lines_open(gw_lines *r, const char *path)
{
    r->f = fopen(path, "rb");
    r->cap = 1 << 20;
    r->line = r->f ? (char *)malloc(r->cap) : NULL;
    if (r->f && !r->line) {
        fclose(r->f);
        r->f = NULL;
    }
    if (r->f) setvbuf(r->f, NULL, _IOFBF, 1 << 16);
    return r->f ? 0 : -1;
}

long gw_lines_next(gw_lines *r)
{
    if (!r->f || !fgets(r->line, (int)r->cap, r->f)) return -1;
    size_t n = strlen(r->line);
    while (n && (r->line[n - 1] == '\n' || r->line[n - 1] == '\r')) r->line[--n] = '\0';
    return (long)n;
}

void gw_lines_close(gw_lines *r)
{
    if (r->f) fclose(r->f);
    free(r->line);
    r->f = NULL;
    r->line = NULL;
}
