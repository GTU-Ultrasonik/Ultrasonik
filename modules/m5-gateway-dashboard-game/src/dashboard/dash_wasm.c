/* WebAssembly host for Studio. The DOM adapter supplies the clock,
 * WebSocket, chart and WebGL bindings and file downloads. */
#include <stddef.h>
#include <stdint.h>

#include "dash.h"

#define EXPORT(name) __attribute__((export_name(#name))) __attribute__((used))
#define IMPORT(name) __attribute__((import_module("env"), import_name(#name)))

IMPORT(js_ws_send) void js_ws_send(const char *p, size_t n);
IMPORT(js_download) void js_download(const char *name, size_t nl, const void *data, size_t dl, const char *mime,
                                     size_t ml);
IMPORT(js_stamp) size_t js_stamp(char *p, size_t cap);

/* ---- the few C library functions the compiler itself may call ---- */
void *memcpy(void *d, const void *s, size_t n)
{
    unsigned char *a = (unsigned char *)d;
    const unsigned char *b = (const unsigned char *)s;
    while (n--) *a++ = *b++;
    return d;
}
void *memmove(void *d, const void *s, size_t n)
{
    unsigned char *a = (unsigned char *)d;
    const unsigned char *b = (const unsigned char *)s;
    if (a < b)
        while (n--) *a++ = *b++;
    else
        while (n--) a[n] = b[n];
    return d;
}
void *memset(void *d, int c, size_t n)
{
    unsigned char *a = (unsigned char *)d;
    while (n--) *a++ = (unsigned char)c;
    return d;
}
int memcmp(const void *x, const void *y, size_t n)
{
    const unsigned char *a = (const unsigned char *)x, *b = (const unsigned char *)y;
    for (; n; n--, a++, b++)
        if (*a != *b) return *a - *b;
    return 0;
}

static size_t cstrlen(const char *s)
{
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

/* ---- host functions for the core ---- */
void host_ws_send(const char *text, size_t n) { js_ws_send(text, n); }
void host_download(const char *name, const void *data, size_t n, const char *mime)
{
    js_download(name, cstrlen(name), data, n, mime, cstrlen(mime));
}
void host_stamp(char *out, size_t cap)
{
    size_t n = js_stamp(out, cap - 1);
    out[n < cap ? n : cap - 1] = '\0';
}

/* ---- incoming messages ---- */
static char inbuf[2 * 1024 * 1024];

EXPORT(dash_wasm_inbuf) char *dash_wasm_inbuf(int n) { return n > 0 && (size_t)n <= sizeof inbuf ? inbuf : 0; }
EXPORT(dash_wasm_message) void dash_wasm_message(int n, double now) { dash_on_message(inbuf, (size_t)n, now); }
EXPORT(dash_wasm_conn) void dash_wasm_conn(int state, double now) { dash_on_conn(state, now); }
