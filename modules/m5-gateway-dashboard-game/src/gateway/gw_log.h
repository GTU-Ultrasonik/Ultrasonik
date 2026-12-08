/*
 * Session log: JSON lines, every message at full rate with the gateway receive time.
 *
 * Records are formatted straight into a 256 KB buffer and written with one fwrite when it
 * fills or at least every 0.5 s, so logging costs one memcpy-sized append per message and
 * almost no system calls. The reader streams a log line by line for replay and the tools.
 */
#ifndef GW_LOG_H
#define GW_LOG_H

#include <stddef.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GW_LOG_BUF (256 * 1024)

typedef struct {
    FILE *f;
    char path[1024];
    char buf[GW_LOG_BUF];
    size_t len;
    double last_flush;
    long lines;
} gw_log;

/* Opens logs/session_<started>.jsonl (suffix _1, _2 ... if it exists) and writes the header.
 * extra_json: extra header members without braces (e.g. "\"replay_of\":\"x.jsonl\""), or NULL. */
int gw_log_open(gw_log *l, const char *dir, const char *extra_json);
/* {"rx":<ms, 3 decimals>,"dir":...,"peer":...,"msg":<msg_json>} */
void gw_log_write(gw_log *l, double rx_ms, const char *dir, const char *peer, const char *msg_json, size_t msg_len);
void gw_log_flush(gw_log *l);
void gw_log_close(gw_log *l);

/* Line reader (lines up to 1 MB). */
typedef struct {
    FILE *f;
    char *line;
    size_t cap;
} gw_lines;
int gw_lines_open(gw_lines *r, const char *path);
/* Returns the line length (without the newline) or -1 at the end. */
long gw_lines_next(gw_lines *r);
void gw_lines_close(gw_lines *r);

#ifdef __cplusplus
}
#endif
#endif
