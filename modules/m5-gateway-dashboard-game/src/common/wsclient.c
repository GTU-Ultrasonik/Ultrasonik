/* WebSocket client; see wsclient.h. */
#include "wsclient.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <poll.h>
#endif

#include "wsproto.h"

void (*wsc_idle_hook)(void *ud);
void *wsc_idle_ud;

static int poll_once(ev_sock s, int timeout_ms);

static int wait_readable(ev_sock s, int timeout_ms)
{
    if (wsc_idle_hook) {
        double end = ev_now_ms() + timeout_ms;
        for (;;) {
            if (poll_once(s, 0)) return 1;
            if (ev_now_ms() >= end) return 0;
            wsc_idle_hook(wsc_idle_ud);
        }
    }
    return poll_once(s, timeout_ms);
}

static int poll_once(ev_sock s, int timeout_ms)
{
#ifdef _WIN32
    WSAPOLLFD p;
    p.fd = s;
    p.events = POLLIN;
    p.revents = 0;
    return WSAPoll(&p, 1, timeout_ms) > 0;
#else
    struct pollfd p;
    p.fd = s;
    p.events = POLLIN;
    p.revents = 0;
    return poll(&p, 1, timeout_ms) > 0;
#endif
}

static int send_all(ev_sock s, const void *data, size_t n)
{
    const uint8_t *p = (const uint8_t *)data;
    double end = ev_now_ms() + 5000.0;
    while (n) {
        long r = ev_send(s, p, n);
        if (r < 0) return -1;
        if (r == 0) {
            if (ev_now_ms() > end) return -1;
            if (wsc_idle_hook) wsc_idle_hook(wsc_idle_ud);
            else ev_sleep_ms(1);
            continue;
        }
        p += r;
        n -= (size_t)r;
    }
    return 0;
}

static uint32_t next_mask(wsc *c)
{
    c->mask_state = c->mask_state * 1664525u + 1013904223u;
    return c->mask_state;
}

int wsc_connect(wsc *c, const char *url, int timeout_ms)
{
    memset(c, 0, sizeof *c);
    c->sock = EV_BADSOCK;
    char host[128] = "127.0.0.1", path[256] = "/";
    unsigned port = 80;
    const char *p = strncmp(url, "ws://", 5) == 0 ? url + 5 : url;
    const char *colon = strchr(p, ':'), *slash = strchr(p, '/');
    if (colon && (!slash || colon < slash)) {
        snprintf(host, sizeof host, "%.*s", (int)(colon - p), p);
        port = (unsigned)atoi(colon + 1);
    } else if (slash) {
        snprintf(host, sizeof host, "%.*s", (int)(slash - p), p);
    }
    if (slash) snprintf(path, sizeof path, "%s", slash);
    c->sock = ev_tcp_connect(host, (uint16_t)port, timeout_ms);
    if (c->sock == EV_BADSOCK) return -1;
    c->mask_state = ev_random32();
    uint8_t keyraw[16];
    for (int i = 0; i < 16; i += 4) {
        uint32_t r = next_mask(c);
        memcpy(keyraw + i, &r, 4);
    }
    char key[32], req[512];
    ws_base64(keyraw, 16, key);
    int n = snprintf(req, sizeof req,
                     "GET %s HTTP/1.1\r\nHost: %s:%u\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                     "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n",
                     path, host, port, key);
    if (send_all(c->sock, req, (size_t)n) != 0) return -1;
    c->cap = 256 * 1024;
    c->buf = (uint8_t *)malloc(c->cap);
    if (!c->buf) return -1;
    double end = ev_now_ms() + timeout_ms;
    while (ev_now_ms() < end) {
        if (!wait_readable(c->sock, 50)) continue;
        long r = ev_recv(c->sock, c->buf + c->len, c->cap - c->len - 1);
        if (r < 0) return -1;
        c->len += (size_t)r;
        c->buf[c->len] = '\0';
        char *e = strstr((char *)c->buf, "\r\n\r\n");
        if (!e) continue;
        char accept[32];
        ws_accept_key(key, strlen(key), accept);
        if (strncmp((char *)c->buf, "HTTP/1.1 101", 12) != 0 || !strstr((char *)c->buf, accept)) return -1;
        size_t hl = (size_t)(e + 4 - (char *)c->buf);
        memmove(c->buf, c->buf + hl, c->len - hl);
        c->len -= hl;
        return 0;
    }
    return -1;
}

static int send_frame(wsc *c, int opcode, const void *data, size_t n)
{
    uint32_t m = next_mask(c);
    uint8_t mask[4];
    memcpy(mask, &m, 4);
    uint8_t hdr[14];
    size_t hl = ws_frame_header(hdr, opcode, n, mask);
    uint8_t stack[4096];
    uint8_t *tmp = n + hl <= sizeof stack ? stack : (uint8_t *)malloc(n + hl);
    if (!tmp) return -1;
    memcpy(tmp, hdr, hl);
    memcpy(tmp + hl, data, n);
    ws_mask(tmp + hl, n, mask, 0);
    int r = send_all(c->sock, tmp, n + hl);
    if (tmp != stack) free(tmp);
    return r;
}

int wsc_send_text(wsc *c, const char *text, size_t n) { return send_frame(c, WS_TEXT, text, n); }

int wsc_recv(wsc *c, int timeout_ms, const char **msg, size_t *n)
{
    if (c->consumed) {
        memmove(c->buf, c->buf + c->consumed, c->len - c->consumed);
        c->len -= c->consumed;
        c->consumed = 0;
    }
    double end = ev_now_ms() + timeout_ms;
    for (;;) {
        ws_frame f;
        long fl = ws_parse_frame(c->buf, c->len, &f, c->cap - 16);
        if (fl < 0) return -1;
        if (fl > 0) {
            if (f.opcode == WS_TEXT && f.fin) {
                *msg = (const char *)f.payload;
                *n = (size_t)f.len;
                c->consumed = (size_t)fl;
                return 1;
            }
            if (f.opcode == WS_PING) send_frame(c, WS_PONG, f.payload, (size_t)f.len);
            if (f.opcode == WS_CLOSE) return -1;
            memmove(c->buf, c->buf + fl, c->len - (size_t)fl);
            c->len -= (size_t)fl;
            continue;
        }
        double left = end - ev_now_ms();
        if (left < 0) left = 0; /* still look once: a zero timeout means "only what is there" */
        if (!wait_readable(c->sock, (int)(left + 0.999))) return 0;
        if (c->len >= c->cap - 16) return -1;
        long r = ev_recv(c->sock, c->buf + c->len, c->cap - c->len - 16);
        if (r < 0) return -1;
        c->len += (size_t)r;
    }
}

void wsc_close(wsc *c)
{
    if (c->sock != EV_BADSOCK) {
        static const uint8_t code[2] = {0x03, 0xE8};
        send_frame(c, WS_CLOSE, code, 2);
        ev_close(c->sock);
    }
    free(c->buf);
    c->buf = NULL;
    c->sock = EV_BADSOCK;
}
