/*
 * WebSocket client (RFC 6455), blocking with timeouts: used by watch and by the tests,
 * which connect to the gateway like a browser. Answers pings by itself.
 */
#ifndef WSCLIENT_H
#define WSCLIENT_H

#include <stddef.h>
#include <stdint.h>

#include "ev.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    ev_sock sock;
    uint8_t *buf;
    size_t len, cap;
    size_t consumed; /* bytes of the last returned frame, removed on the next call */
    uint32_t mask_state;
} wsc;

/* Called repeatedly while the client waits (connect, receive), when set. The tests use it to
 * run the gateway's event loop in the same thread while a test browser waits for it. */
extern void (*wsc_idle_hook)(void *ud);
extern void *wsc_idle_ud;

/* url: ws://host:port/path. Returns 0 when the handshake succeeded. */
int wsc_connect(wsc *c, const char *url, int timeout_ms);
/* Sends one text message (masked, as a client must). */
int wsc_send_text(wsc *c, const char *text, size_t n);
/* Waits up to timeout_ms for the next text message. Returns 1 and sets *msg and *n (valid until
 * the next call; not NUL-terminated), 0 on timeout, -1 when the connection closed. */
int wsc_recv(wsc *c, int timeout_ms, const char **msg, size_t *n);
void wsc_close(wsc *c);

#ifdef __cplusplus
}
#endif
#endif
