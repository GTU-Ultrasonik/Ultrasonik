/*
 * Browser host for the dashboard core (WebAssembly, no C library).
 *
 * The page's small script (web/dashboard.js) owns only what C cannot reach in a browser:
 * the WebSocket, mouse events, the canvas and file downloads. Everything else - state,
 * protocol, layout, drawing, CSV and PNG encoding - runs here, in C.
 *
 * Exports (called by the script)        Imports (provided by the script)
 *   dash_wasm_init                         js_ws_send(ptr, len)
 *   dash_wasm_inbuf(n) -> ptr              js_download(name, nlen, data, dlen, mime, mlen)
 *   dash_wasm_message(n, now)              js_stamp(ptr, cap) -> len
 *   dash_wasm_conn(state, now)
 *   dash_wasm_mouse(x, y, buttons, now), dash_wasm_wheel(x, y, dy), dash_wasm_key(k)
 *   dash_wasm_frame(w, h, now) -> ptr to RGBA pixels, or 0 when nothing changed
 *   dash_wasm_twin(i) -> twin box x, y, w, h for i = 0..3
 */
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

EXPORT(dash_wasm_init) void dash_wasm_init(void) { dash_init(); }
EXPORT(dash_wasm_inbuf) char *dash_wasm_inbuf(int n) { return n > 0 && (size_t)n <= sizeof inbuf ? inbuf : 0; }
EXPORT(dash_wasm_message) void dash_wasm_message(int n, double now) { dash_on_message(inbuf, (size_t)n, now); }
EXPORT(dash_wasm_conn) void dash_wasm_conn(int state, double now) { dash_on_conn(state, now); }
EXPORT(dash_wasm_mouse) void dash_wasm_mouse(int x, int y, int buttons, double now) { dash_mouse(x, y, buttons, now); }
EXPORT(dash_wasm_wheel) void dash_wasm_wheel(int x, int y, double dy) { dash_wheel(x, y, dy); }
EXPORT(dash_wasm_key) void dash_wasm_key(int k) { dash_key(k); }

/* ---- frame buffer: grown at the end of linear memory, reused while it is big enough ---- */
static uint32_t *fb;
static size_t fb_bytes;
static rs_canvas canvas;

EXPORT(dash_wasm_frame) uint32_t *dash_wasm_frame(int w, int h, double now)
{
    if (w < 320) w = 320;
    if (h < 240) h = 240;
    size_t need = (size_t)w * (size_t)h * 4;
    if (need > fb_bytes) {
        size_t have_pages = __builtin_wasm_memory_size(0);
        if (!fb) fb = (uint32_t *)(have_pages * 65536);
        size_t end = (size_t)fb + need;
        size_t want_pages = (end + 65535) / 65536;
        if (want_pages > have_pages && __builtin_wasm_memory_grow(0, want_pages - have_pages) == (size_t)-1) return 0;
        fb_bytes = need;
    }
    if (canvas.px != fb || canvas.w != w || canvas.h != h) rs_init(&canvas, fb, w, h);
    return dash_render(&canvas, now) ? fb : 0;
}

EXPORT(dash_wasm_twin) int dash_wasm_twin(int i)
{
    int r[4];
    dash_twin_rect(&r[0], &r[1], &r[2], &r[3]);
    return i >= 0 && i < 4 ? r[i] : 0;
}
