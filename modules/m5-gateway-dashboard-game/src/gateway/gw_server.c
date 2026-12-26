/* Gateway sockets, HTTP, WebSocket, replay; see gw_server.h. */
#include "gw_server.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "uc_json.h"
#include "uc_msg.h"
#include "uc_tables.h"
#include "wsproto.h"

#ifndef GW_MODULE_DIR
#define GW_MODULE_DIR "."
#endif
#ifndef GW_DEFAULT_WEB_DIR
#define GW_DEFAULT_WEB_DIR GW_MODULE_DIR "/build/web"
#endif

#define IN_CAP (128 * 1024)
#define HTTP_MAX_REQUEST (16 * 1024)

static void copy(char *dst, size_t cap, const char *src)
{
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

void gw_server_cfg_defaults(gw_server_cfg *c)
{
    memset(c, 0, sizeof *c);
    copy(c->bind_host, sizeof c->bind_host, "0.0.0.0");
    c->udp_port = UC_PORT_M5_GATEWAY;
    copy(c->http_host, sizeof c->http_host, "0.0.0.0");
    c->http_port = UC_PORT_HTTP_WEBSOCKET;
    snprintf(c->log_dir, sizeof c->log_dir, "%s/logs", GW_MODULE_DIR);
    copy(c->web_dir, sizeof c->web_dir, GW_DEFAULT_WEB_DIR);
    c->log_enabled = 1;
    c->forward_hz = 30.0;
    c->speed = 1.0;
    gw_config_defaults(&c->core);
}

static void dir_of(const char *path, char *out, size_t cap)
{
    copy(out, cap, path);
    char *slash = strrchr(out, '/');
    char *bs = strrchr(out, '\\');
    if (bs && (!slash || bs > slash)) slash = bs;
    if (slash) *slash = '\0';
    else copy(out, cap, ".");
}

int gw_server_load_config(gw_server_cfg *c, const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    static char text[64 * 1024];
    size_t n = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    static uj_tok t[4096];
    uj_doc d;
    if (uj_parse(&d, text, n, t, 4096) != UJ_OK || d.tok[0].type != UJ_OBJ) return -1;
    char base[1024], rel[1024];
    dir_of(path, base, sizeof base);
    int v;
    if ((v = uj_get(&d, 0, "bind_host")) >= 0) uj_str(&d, v, c->bind_host, sizeof c->bind_host);
    if ((v = uj_get(&d, 0, "http_host")) >= 0) uj_str(&d, v, c->http_host, sizeof c->http_host);
    if ((v = uj_get(&d, 0, "gateway_port")) >= 0) c->udp_port = (uint16_t)uj_i64(&d, v);
    if ((v = uj_get(&d, 0, "http_port")) >= 0) c->http_port = (uint16_t)uj_i64(&d, v);
    if ((v = uj_get(&d, 0, "forward_hz")) >= 0) c->forward_hz = uj_num(&d, v);
    if ((v = uj_get(&d, 0, "log_enabled")) >= 0) c->log_enabled = uj_bool(&d, v);
    if ((v = uj_get(&d, 0, "log_dir")) >= 0 && uj_str(&d, v, rel, sizeof rel) > 0)
        snprintf(c->log_dir, sizeof c->log_dir, "%s/%s", base, rel);
    if ((v = uj_get(&d, 0, "web_dir")) >= 0 && uj_str(&d, v, rel, sizeof rel) > 0)
        snprintf(c->web_dir, sizeof c->web_dir, "%s/%s", base, rel);
    int dests = uj_get(&d, 0, "destinations");
    if (dests >= 0 && d.tok[dests].type == UJ_OBJ) {
        for (int k = uj_first(&d, dests); k >= 0; k = uj_next_key(&d, dests, k)) {
            char mod[8];
            if (uj_str(&d, k, mod, sizeof mod) < 0) continue;
            int m = gw_module_index(mod);
            if (m < 0) continue;
            int h = uj_get(&d, k + 1, "host"), p = uj_get(&d, k + 1, "port");
            if (h >= 0) uj_str(&d, h, c->core.dest[m].host, sizeof c->core.dest[m].host);
            if (p >= 0) c->core.dest[m].port = (uint16_t)uj_i64(&d, p);
        }
    }
    return 0;
}

double gw_server_clock(gw_server *s) { return ev_now_ms() - s->t0; }

/* ---------------------------------------------------------------- connections */

static void conn_close(gw_server *s, gw_conn *c)
{
    if (!c->in_use) return;
    /* Disconnecting the controller broadcasts to the remaining browsers.
     * Exclude this socket before that callback can re-enter conn_close. */
    c->in_use = 0;
    ev_unwatch(s->loop, c->sock);
    ev_close(c->sock);
    if (c->is_ws && c->cid) gw_disconnect(&s->core, c->cid);
    free(c->in);
    free(c->frag);
    free(c->out);
    memset(c, 0, sizeof *c);
}

static void conn_flush(gw_server *s, gw_conn *c)
{
    while (c->out_len > c->out_off) {
        long r = ev_send(c->sock, c->out + c->out_off, c->out_len - c->out_off);
        if (r < 0) {
            conn_close(s, c);
            return;
        }
        if (r == 0) break;
        c->out_off += (size_t)r;
    }
    if (c->out_off == c->out_len) {
        c->out_off = c->out_len = 0;
        ev_watch_events(s->loop, c->sock, EV_READ);
        if (c->closing) conn_close(s, c);
    } else {
        ev_watch_events(s->loop, c->sock, EV_READ | EV_WRITE);
    }
}

/* appends bytes to the output; returns 0 if they do not fit within max */
static int conn_put(gw_conn *c, const void *a, size_t an, const void *b, size_t bn, size_t max)
{
    if (c->out_off && c->out_off == c->out_len) c->out_off = c->out_len = 0;
    size_t need = c->out_len + an + bn;
    if (need > c->out_cap) {
        if (c->out_off) { /* reclaim what was already sent */
            memmove(c->out, c->out + c->out_off, c->out_len - c->out_off);
            c->out_len -= c->out_off;
            c->out_off = 0;
            need = c->out_len + an + bn;
        }
        if (need > c->out_cap) {
            if (need > max) return 0;
            size_t cap = c->out_cap ? c->out_cap : 64 * 1024;
            while (cap < need) cap *= 2;
            if (cap > max) cap = max;
            uint8_t *nb = (uint8_t *)realloc(c->out, cap);
            if (!nb) return 0;
            c->out = nb;
            c->out_cap = cap;
        }
    }
    memcpy(c->out + c->out_len, a, an);
    if (bn) memcpy(c->out + c->out_len + an, b, bn);
    c->out_len += an + bn;
    return 1;
}

static void ws_send_frame(gw_server *s, gw_conn *c, int opcode, const void *data, size_t n)
{
    uint8_t hdr[14];
    size_t hl = ws_frame_header(hdr, opcode, n, NULL);
    if (!conn_put(c, hdr, hl, data, n, GW_WS_OUT_MAX)) {
        conn_close(s, c); /* hopelessly behind: an event could not be delivered */
        return;
    }
    s->frames_sent++;
    conn_flush(s, c);
}

/* gw_io callbacks */
static void io_send_udp(void *ctx, const char *data, size_t n, const char *host, uint16_t port)
{
    gw_server *s = (gw_server *)ctx;
    if (s->udp != EV_BADSOCK) ev_sendto(s->udp, data, n, host, port);
}

static void io_send_client(void *ctx, int cid, const char *json, size_t n)
{
    gw_server *s = (gw_server *)ctx;
    gw_conn *c = NULL;
    for (int k = 0; k < GW_MAX_CONN; k++)
        if (s->conns[k].in_use && s->conns[k].is_ws && s->conns[k].cid == cid) c = &s->conns[k];
    if (!c && s->connecting) {
        c = s->connecting; /* gw_connect sends the hello before it returns the id */
        c->cid = cid;
    }
    if (c) ws_send_frame(s, c, WS_TEXT, json, n);
}

static void io_broadcast(void *ctx, const char *json, size_t n, int droppable)
{
    gw_server *s = (gw_server *)ctx;
    uint8_t hdr[14];
    size_t hl = ws_frame_header(hdr, WS_TEXT, n, NULL); /* framed once for everybody */
    for (int k = 0; k < GW_MAX_CONN; k++) {
        gw_conn *c = &s->conns[k];
        if (!c->in_use || !c->is_ws || !c->cid || c->closing) continue;
        if (droppable && c->out_len - c->out_off > GW_DROP_BACKLOG) {
            s->frames_skipped++;
            continue;
        }
        if (!conn_put(c, hdr, hl, json, n, GW_WS_OUT_MAX)) {
            conn_close(s, c);
            continue;
        }
        s->frames_sent++;
        conn_flush(s, c);
    }
}

static double io_clock(void *ctx) { return gw_server_clock((gw_server *)ctx); }

/* ---------------------------------------------------------------- HTTP */

static int g_head_only; /* the request being answered is HEAD: headers only */

static void http_reply(gw_server *s, gw_conn *c, const char *status, const char *ctype, const void *body,
                       size_t n)
{
    char hdr[512];
    int hl = snprintf(hdr, sizeof hdr,
                      "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %lu\r\nCache-Control: no-cache\r\n"
                      "Connection: close\r\n\r\n",
                      status, ctype, (unsigned long)n);
    if (!conn_put(c, hdr, (size_t)hl, body, g_head_only ? 0 : n, 64u * 1024 * 1024)) {
        conn_close(s, c);
        return;
    }
    c->closing = 1;
    conn_flush(s, c);
}

static const char *content_type(const char *path)
{
    const char *dot = strrchr(path, '.');
    if (!dot) return "application/octet-stream";
    if (!strcmp(dot, ".html")) return "text/html; charset=utf-8";
    if (!strcmp(dot, ".js")) return "text/javascript; charset=utf-8";
    if (!strcmp(dot, ".css")) return "text/css; charset=utf-8";
    if (!strcmp(dot, ".wasm")) return "application/wasm";
    if (!strcmp(dot, ".png")) return "image/png";
    if (!strcmp(dot, ".svg")) return "image/svg+xml";
    if (!strcmp(dot, ".ico")) return "image/x-icon";
    if (!strcmp(dot, ".json")) return "application/json";
    return "application/octet-stream";
}

static void http_file(gw_server *s, gw_conn *c, const char *rel)
{
    /* no "..", no backslashes, no drive letters: only files inside web_dir */
    if (strstr(rel, "..") || strchr(rel, '\\') || strchr(rel, ':')) {
        http_reply(s, c, "404 Not Found", "text/plain", "not found\n", 10);
        return;
    }
    char path[2048];
    snprintf(path, sizeof path, "%s/%s", s->cfg.web_dir, rel);
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (!strcmp(rel, "index.html")) {
            static const char msg[] = "Ultrasonik gateway is running. Dashboard not built: run the build "
                                      "(cmake --build) so that the web directory exists.\n";
            http_reply(s, c, "200 OK", "text/plain; charset=utf-8", msg, sizeof msg - 1);
        } else {
            http_reply(s, c, "404 Not Found", "text/plain", "not found\n", 10);
        }
        return;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *body = (char *)malloc(sz > 0 ? (size_t)sz : 1);
    size_t got = body ? fread(body, 1, (size_t)(sz > 0 ? sz : 0), f) : 0;
    fclose(f);
    http_reply(s, c, "200 OK", content_type(rel), body, got);
    free(body);
}

/* case-insensitive header lookup in a request; returns the value (trimmed) */
static int header(const char *req, const char *name, char *out, size_t cap)
{
    size_t nl = strlen(name);
    const char *p = strstr(req, "\r\n");
    while (p && p[2] != '\r') {
        p += 2;
        size_t k = 0;
        while (k < nl && p[k] && ((p[k] | 32) == (name[k] | 32))) k++;
        if (k == nl && p[k] == ':') {
            const char *v = p + k + 1;
            while (*v == ' ' || *v == '\t') v++;
            const char *e = strstr(v, "\r\n");
            size_t vl = e ? (size_t)(e - v) : strlen(v);
            while (vl && (v[vl - 1] == ' ' || v[vl - 1] == '\t')) vl--;
            if (vl >= cap) vl = cap - 1;
            memcpy(out, v, vl);
            out[vl] = '\0';
            return 1;
        }
        p = strstr(p, "\r\n");
    }
    return 0;
}

static int contains_token(const char *v, const char *tok)
{
    size_t tl = strlen(tok);
    for (const char *p = v; *p; p++) {
        size_t k = 0;
        while (k < tl && p[k] && (p[k] | 32) == (tok[k] | 32)) k++;
        if (k == tl) return 1;
    }
    return 0;
}

static void handle_request(gw_server *s, gw_conn *c)
{
    char *req = (char *)c->in;
    char method[8] = "", target[1024] = "";
    sscanf(req, "%7s %1023s", method, target);
    char *q = strchr(target, '?');
    if (q) *q = '\0';
    g_head_only = strcmp(method, "HEAD") == 0;
    if (strcmp(method, "GET") != 0 && !g_head_only) {
        http_reply(s, c, "405 Method Not Allowed", "text/plain", "GET only\n", 9);
        return;
    }
    char upgrade[64] = "", key[128] = "";
    if (!strcmp(target, "/ws")) {
        if (!header(req, "Upgrade", upgrade, sizeof upgrade) || !contains_token(upgrade, "websocket") ||
            !header(req, "Sec-WebSocket-Key", key, sizeof key)) {
            http_reply(s, c, "400 Bad Request", "text/plain", "websocket expected\n", 19);
            return;
        }
        char accept[32];
        ws_accept_key(key, strlen(key), accept);
        char resp[256];
        int rl = snprintf(resp, sizeof resp,
                          "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                          "Sec-WebSocket-Accept: %s\r\n\r\n",
                          accept);
        conn_put(c, resp, (size_t)rl, NULL, 0, GW_WS_OUT_MAX);
        c->is_ws = 1;
        c->in_len = 0;
        c->last_rx = c->last_ping = ev_now_ms();
        s->connecting = c;
        int cid = gw_connect(&s->core);
        s->connecting = NULL;
        if (!cid) {
            conn_close(s, c);
            return;
        }
        c->cid = cid;
        conn_flush(s, c);
        return;
    }
    if (!strcmp(target, "/api/status")) {
        static char body[16 * 1024];
        size_t n = gw_status_json(&s->core, body, sizeof body, s->log_open ? s->log.path : NULL);
        http_reply(s, c, "200 OK", "application/json", body, n);
        return;
    }
    if (!strcmp(target, "/")) {
        http_file(s, c, "index.html");
        return;
    }
    if (!strcmp(target, "/favicon.ico")) {
        http_reply(s, c, "204 No Content", "image/x-icon", "", 0);
        return;
    }
    http_file(s, c, target + 1);
}

/* ---------------------------------------------------------------- WebSocket input */

static void handle_ws(gw_server *s, gw_conn *c)
{
    size_t pos = 0;
    while (pos < c->in_len) {
        ws_frame f;
        long n = ws_parse_frame(c->in + pos, c->in_len - pos, &f, 64 * 1024);
        if (n == 0) break;
        if (n < 0) {
            conn_close(s, c);
            return;
        }
        pos += (size_t)n;
        c->last_rx = ev_now_ms();
        switch (f.opcode) {
        case WS_TEXT:
        case WS_CONT:
        case WS_BINARY:
            if (f.opcode != WS_CONT) c->frag_len = 0;
            if (!c->frag) c->frag = (uint8_t *)malloc(64 * 1024);
            if (!c->frag || c->frag_len + f.len > 64 * 1024) {
                conn_close(s, c);
                return;
            }
            memcpy(c->frag + c->frag_len, f.payload, (size_t)f.len);
            c->frag_len += (size_t)f.len;
            if (f.fin) {
                gw_on_client(&s->core, c->cid, (const char *)c->frag, c->frag_len);
                if (!c->in_use) return; /* closed meanwhile */
                c->frag_len = 0;
            }
            break;
        case WS_PING:
            ws_send_frame(s, c, WS_PONG, f.payload, (size_t)f.len);
            if (!c->in_use) return;
            break;
        case WS_PONG:
            break;
        case WS_CLOSE:
            ws_send_frame(s, c, WS_CLOSE, f.payload, f.len >= 2 ? 2 : 0);
            if (!c->in_use) return;
            c->closing = 1;
            conn_flush(s, c);
            return;
        default:
            conn_close(s, c);
            return;
        }
    }
    if (pos) {
        memmove(c->in, c->in + pos, c->in_len - pos);
        c->in_len -= pos;
    }
}

/* ud is the server; the connection is found by its socket */
static void on_conn_io(void *ud, ev_sock sock, int events)
{
    gw_server *s = (gw_server *)ud;
    gw_conn *c = NULL;
    for (int k = 0; k < GW_MAX_CONN; k++)
        if (s->conns[k].in_use && s->conns[k].sock == sock) c = &s->conns[k];
    if (!c) return;
    if (events & EV_WRITE) {
        conn_flush(s, c);
        if (!c->in_use) return;
    }
    if (!(events & EV_READ)) return;
    for (;;) {
        if (c->in_len >= c->in_cap) {
            conn_close(s, c);
            return;
        }
        long r = ev_recv(c->sock, c->in + c->in_len, c->in_cap - c->in_len - 1);
        if (r < 0) {
            conn_close(s, c);
            return;
        }
        if (r == 0) break;
        c->in_len += (size_t)r;
        if (c->is_ws) {
            handle_ws(s, c);
            if (!c->in_use) return;
        } else {
            c->in[c->in_len] = '\0';
            if (strstr((char *)c->in, "\r\n\r\n")) {
                handle_request(s, c);
                if (!c->in_use) return;
                if (c->is_ws && c->in_len) handle_ws(s, c);
                if (!c->in_use) return;
            } else if (c->in_len > HTTP_MAX_REQUEST) {
                conn_close(s, c);
                return;
            }
        }
    }
}

static void on_accept(void *ud, ev_sock sock, int events)
{
    gw_server *s = (gw_server *)ud;
    (void)events;
    for (;;) {
        char peer[64];
        ev_sock c = ev_tcp_accept(sock, peer, sizeof peer);
        if (c == EV_BADSOCK) return;
        gw_conn *slot = NULL;
        for (int k = 0; k < GW_MAX_CONN; k++)
            if (!s->conns[k].in_use) {
                slot = &s->conns[k];
                break;
            }
        if (!slot) {
            ev_close(c);
            continue;
        }
        memset(slot, 0, sizeof *slot);
        slot->sock = c;
        slot->in_use = 1;
        copy(slot->peer, sizeof slot->peer, peer);
        slot->in_cap = IN_CAP;
        slot->in = (uint8_t *)malloc(IN_CAP);
        if (!slot->in) {
            ev_close(c);
            slot->in_use = 0;
            continue;
        }
        ev_watch(s->loop, c, EV_READ, on_conn_io, s);
    }
}

/* ---------------------------------------------------------------- UDP */

static void arm_ack(gw_server *s)
{
    double d = gw_next_deadline(&s->core);
    if (d < 0) ev_timer_stop(&s->ack);
    else ev_timer_arm(&s->ack, s->t0 + d);
}

static void on_udp(void *ud, ev_sock sock, int events)
{
    gw_server *s = (gw_server *)ud;
    (void)events;
    static char buf[65536];
    for (int k = 0; k < 4096; k++) { /* drain, but let timers run during a flood */
        char host[64];
        uint16_t port;
        long n = ev_recvfrom(sock, buf, sizeof buf, host, sizeof host, &port);
        if (n < 0) break;
        gw_on_datagram(&s->core, buf, (size_t)n, host, port);
    }
    arm_ack(s);
}

/* ---------------------------------------------------------------- timers */

static void on_tick(void *ud)
{
    gw_server *s = (gw_server *)ud;
    gw_tick(&s->core);
    arm_ack(s);
    double period = 1000.0 / (s->cfg.forward_hz > 0 ? s->cfg.forward_hz : 30.0);
    s->next_tick += period;
    double now = ev_now_ms();
    if (s->next_tick < now - period) s->next_tick = now; /* after a stall, do not burst */
    ev_timer_arm(&s->tick, s->next_tick);
}

static void on_ack_timer(void *ud)
{
    gw_server *s = (gw_server *)ud;
    gw_check_timeouts(&s->core);
    arm_ack(s);
}

static void on_house(void *ud)
{
    gw_server *s = (gw_server *)ud;
    double now = ev_now_ms();
    if (s->log_open && s->log.len) gw_log_flush(&s->log);
    for (int k = 0; k < GW_MAX_CONN; k++) {
        gw_conn *c = &s->conns[k];
        if (!c->in_use || !c->is_ws) continue;
        if (now - c->last_rx > 15000.0) { /* no answer to three pings */
            conn_close(s, c);
            continue;
        }
        if (now - c->last_ping >= 5000.0) {
            c->last_ping = now;
            ws_send_frame(s, c, WS_PING, "hb", 2);
        }
    }
    ev_timer_arm(&s->house, now + 500.0);
}

/* reads the next replay record; returns 0 at the end of the file */
static int replay_read(gw_server *s)
{
    for (;;) {
        long n = gw_lines_next(&s->lines);
        if (n < 0) return 0;
        if (n == 0) continue;
        static uj_tok t[4096];
        uj_doc d;
        if (uj_parse(&d, s->lines.line, (size_t)n, t, 4096) != UJ_OK || d.tok[0].type != UJ_OBJ) continue;
        if (uj_get(&d, 0, "log") >= 0) continue; /* header */
        int msg = uj_get(&d, 0, "msg");
        if (msg < 0 || d.tok[msg].type != UJ_OBJ) continue;
        double rx = uj_num(&d, uj_get(&d, 0, "rx"));
        if (!s->have_first) {
            s->replay_first = rx;
            s->have_first = 1;
        }
        s->pending_line = s->lines.line;
        s->pending_len = n;
        s->have_pending = 1;
        double due = s->replay_start + (rx - s->replay_first) / s->cfg.speed;
        ev_timer_arm(&s->replay, due);
        return 1;
    }
}

static int replay_begin(gw_server *s)
{
    if (s->replay_open) gw_lines_close(&s->lines);
    s->replay_open = gw_lines_open(&s->lines, s->cfg.replay_file) == 0;
    if (!s->replay_open) return 0;
    s->replay_start = ev_now_ms();
    s->have_first = 0;
    s->first_pending = 1;
    return replay_read(s);
}

static void on_replay(void *ud)
{
    gw_server *s = (gw_server *)ud;
    if (!s->have_pending) return;
    /* the replay clock starts when the first record really goes out: a slow start (browser
     * connecting, disk) must not shift every later message against it (R5.6) */
    if (s->first_pending) {
        s->first_pending = 0;
        s->replay_start = ev_now_ms();
    }
    static uj_tok t[4096];
    uj_doc d;
    if (uj_parse(&d, s->pending_line, (size_t)s->pending_len, t, 4096) == UJ_OK) {
        int msg = uj_get(&d, 0, "msg"), dir = uj_get(&d, 0, "dir");
        double now = gw_server_clock(s);
        if (uj_str_eq(&d, dir, "in")) {
            gw_on_message(&s->core, &d, msg, now);
        } else if (uj_str_eq(&d, dir, "out") && uj_str_eq(&d, uj_get(&d, msg, "type"), "marker")) {
            char canon[GW_RAW];
            uj_w w;
            uj_w_init(&w, canon, sizeof canon);
            uj_w_value(&w, &d, msg);
            int n = uj_w_finish(&w);
            if (n > 0) {
                gw_broadcast_event(&s->core, canon, (size_t)n, now);
                if (s->log_open) gw_log_write(&s->log, now, "out", "browser", canon, (size_t)n);
            }
        }
        s->replayed++;
    }
    s->have_pending = 0;
    if (!replay_read(s)) {
        if (s->cfg.loop_replay && replay_begin(s)) return;
        s->replay_done = 1;
    }
}

/* ---------------------------------------------------------------- start / stop */

int gw_server_start(gw_server *s, ev_loop *loop, const gw_server_cfg *cfg)
{
    memset(s, 0, sizeof *s);
    s->cfg = *cfg;
    s->loop = loop;
    s->udp = EV_BADSOCK;
    s->listener = EV_BADSOCK;
    s->t0 = ev_now_ms();
    s->cfg.core.replay = cfg->replay_file[0] != '\0';
    if (s->cfg.speed <= 0) s->cfg.speed = 1.0;
    if (cfg->log_enabled) {
        char extra[1200];
        const char *e = NULL;
        if (cfg->replay_file[0]) {
            const char *base = strrchr(cfg->replay_file, '/');
            const char *bs = strrchr(cfg->replay_file, '\\');
            if (bs && (!base || bs > base)) base = bs;
            base = base ? base + 1 : cfg->replay_file;
            snprintf(extra, sizeof extra, "\"replay_of\": \"%s\"", base);
            e = extra;
        }
        s->log_open = gw_log_open(&s->log, cfg->log_dir, e) == 0;
        if (!s->log_open) fprintf(stderr, "gateway: cannot open a session log in %s\n", cfg->log_dir);
    }
    gw_io io = {io_send_udp, io_send_client, io_broadcast, io_clock, s};
    gw_core_init(&s->core, &s->cfg.core, &io, s->log_open ? &s->log : NULL);

    if (!s->cfg.core.replay) {
        /* a larger receive buffer rides out bursts (Windows' default is small) */
        s->udp = ev_udp_open(cfg->bind_host, cfg->udp_port, &s->cfg.udp_port, 4 * 1024 * 1024);
        if (s->udp == EV_BADSOCK) {
            fprintf(stderr, "gateway: cannot open UDP port %u (already in use?)\n", cfg->udp_port);
            return -1;
        }
        ev_watch(loop, s->udp, EV_READ, on_udp, s);
    }
    s->listener = ev_tcp_listen(cfg->http_host, cfg->http_port, &s->cfg.http_port);
    if (s->listener == EV_BADSOCK) {
        fprintf(stderr, "gateway: cannot listen on HTTP port %u (already in use?)\n", cfg->http_port);
        gw_server_stop(s);
        return -1;
    }
    ev_watch(loop, s->listener, EV_READ, on_accept, s);
    ev_timer_add(loop, &s->tick, on_tick, s);
    ev_timer_add(loop, &s->ack, on_ack_timer, s);
    ev_timer_add(loop, &s->house, on_house, s);
    ev_timer_add(loop, &s->replay, on_replay, s);
    s->next_tick = ev_now_ms();
    ev_timer_arm(&s->tick, s->next_tick);
    ev_timer_arm(&s->house, ev_now_ms() + 500.0);
    if (s->cfg.core.replay && !replay_begin(s)) {
        fprintf(stderr, "gateway: cannot read %s\n", cfg->replay_file);
        gw_server_stop(s);
        return -1;
    }
    return 0;
}

void gw_server_stop(gw_server *s)
{
    /* close browser sockets first, telling them why */
    for (int k = 0; k < GW_MAX_CONN; k++) {
        gw_conn *c = &s->conns[k];
        if (!c->in_use) continue;
        if (c->is_ws) {
            static const char reason[] = "\x03\xe9gateway stopping"; /* 1001 going away */
            uint8_t hdr[14];
            size_t hl = ws_frame_header(hdr, WS_CLOSE, sizeof reason - 1, NULL);
            ev_send(c->sock, hdr, hl);
            ev_send(c->sock, reason, sizeof reason - 1);
        }
        conn_close(s, c);
    }
    if (s->listener != EV_BADSOCK) {
        ev_unwatch(s->loop, s->listener);
        ev_close(s->listener);
        s->listener = EV_BADSOCK;
    }
    if (s->udp != EV_BADSOCK) {
        ev_unwatch(s->loop, s->udp);
        ev_close(s->udp);
        s->udp = EV_BADSOCK;
    }
    ev_timer_remove(s->loop, &s->tick);
    ev_timer_remove(s->loop, &s->ack);
    ev_timer_remove(s->loop, &s->house);
    ev_timer_remove(s->loop, &s->replay);
    if (s->replay_open) gw_lines_close(&s->lines);
    s->replay_open = 0;
    if (s->log_open) gw_log_close(&s->log);
    s->log_open = 0;
}
