/*
 * Renders the dashboard natively against a running gateway (no browser): connects like a
 * browser, feeds every message to the dashboard core, optionally clicks, and saves the
 * frame as a PNG. Used to look at the UI and by the dashboard tests.
 *
 *   dash_shot [--url ws://127.0.0.1:8080/ws] [--seconds S] [--out shot.png] [--size WxH]
 *             [--click ID]... [--hover ID]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dash.h"
#include "ev.h"
#include "wsclient.h"

static wsc g_ws;
void host_ws_send(const char *text, size_t n) { wsc_send_text(&g_ws, text, n); }
void host_download(const char *name, const void *data, size_t n, const char *mime)
{
    (void)mime;
    FILE *f = fopen(name, "wb");
    if (f) {
        fwrite(data, 1, n, f);
        fclose(f);
        printf("saved %s (%lu bytes)\n", name, (unsigned long)n);
    }
}
void host_stamp(char *out, size_t cap)
{
    char t[32];
    ev_local_time(t, sizeof t);
    for (char *p = t; *p; p++) {
        if (*p == 'T') *p = '_';
        if (*p == ':') *p = '-';
    }
    snprintf(out, cap, "%s", t);
}

static void pump(double ms, rs_canvas *c)
{
    double end = ev_now_ms() + ms;
    while (ev_now_ms() < end) {
        const char *m;
        size_t n;
        int r = wsc_recv(&g_ws, 10, &m, &n);
        if (r < 0) break;
        if (r > 0) dash_on_message(m, n, ev_now_ms());
        dash_render(c, ev_now_ms());
    }
}

int main(int argc, char **argv)
{
    const char *url = "ws://127.0.0.1:8080/ws", *out = "shot.png", *hover = NULL;
    double seconds = 3;
    int w = 1600, h = 950;
    const char *clicks[16];
    int nclicks = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--url") && i + 1 < argc) url = argv[++i];
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = atof(argv[++i]);
        else if (!strcmp(argv[i], "--out") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(argv[i], "--size") && i + 1 < argc) sscanf(argv[++i], "%dx%d", &w, &h);
        else if (!strcmp(argv[i], "--click") && i + 1 < argc && nclicks < 16) clicks[nclicks++] = argv[++i];
        else if (!strcmp(argv[i], "--hover") && i + 1 < argc) hover = argv[++i];
    }
    ev_platform_init();
    if (wsc_connect(&g_ws, url, 2000) != 0) {
        printf("cannot connect to %s\n", url);
        return 1;
    }
    uint32_t *px = (uint32_t *)malloc((size_t)w * h * 4);
    rs_canvas c;
    rs_init(&c, px, w, h);
    dash_init();
    dash_on_conn(DASH_OPEN, ev_now_ms());
    pump(500, &c);
    for (int k = 0; k < nclicks; k++) {
        int x, y;
        if (!dash_find(clicks[k], &x, &y)) {
            printf("no element %s\n", clicks[k]);
            continue;
        }
        dash_mouse(x, y, 0, ev_now_ms());
        dash_mouse(x, y, DASH_MOUSE_LEFT, ev_now_ms());
        dash_mouse(x, y, 0, ev_now_ms());
        pump(400, &c);
    }
    pump(seconds * 1000.0, &c);
    if (hover) {
        int x, y;
        if (dash_find(hover, &x, &y)) {
            dash_mouse(x, y, 0, ev_now_ms());
            pump(600, &c);
        }
    }
    dash_render(&c, ev_now_ms());
    size_t cap = rs_png_bound(w, h);
    uint8_t *png = (uint8_t *)malloc(cap);
    size_t n = rs_png(&c, png, cap);
    host_download(out, png, n, "image/png");
    dash_view v;
    dash_get_view(&v);
    printf("client %d controller %d state %s rows %d markers %d frames %ld\n", v.client, v.controller, v.state,
           v.n_rows, v.n_markers, v.frames_drawn);
    wsc_close(&g_ws);
    ev_platform_shutdown();
    return 0;
}
