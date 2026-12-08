/*
 * Ultrasonik dashboard core, C99, free-standing (no C library): runs in the browser as
 * WebAssembly and natively in the tests, with the same code.
 *
 * It keeps the dashboard's state (connection, control, parameters taken from the contract
 * through the gateway's hello, time series, markers, pending commands) and draws the whole
 * user interface into a pixel buffer with the software renderer: header with state and
 * controls, parameter sliders with info boxes, live graphs with markers, activity list,
 * CSV and PNG export. It is an immediate-mode UI: every frame is drawn from the state, and
 * a frame is only drawn when something changed (new data, input, a timer).
 *
 * The host (dash_wasm.c in the browser, the test program natively) provides the functions
 * declared under "host" below.
 */
#ifndef DASH_H
#define DASH_H

#include <stddef.h>
#include <stdint.h>

#include "raster.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { DASH_CONNECTING = 0, DASH_OPEN = 1, DASH_CLOSED = 2 };
enum { DASH_MOUSE_LEFT = 1 };

/* ---- host ---- */
void host_ws_send(const char *text, size_t n);
void host_download(const char *name, const void *data, size_t n, const char *mime);
void host_stamp(char *out, size_t cap); /* local time "YYYY-MM-DD_HH-MM-SS" */

/* ---- dashboard ---- */
void dash_init(void);
void dash_on_conn(int state, double now_ms);
void dash_on_message(const char *json, size_t n, double now_ms);
void dash_mouse(int x, int y, int buttons, double now_ms);
void dash_wheel(int x, int y, double dy);
void dash_key(int key); /* 27 = Escape (closes a dialog) */
/* Draws a frame into c when needed; returns 1 when the pixels changed. */
int dash_render(rs_canvas *c, double now_ms);
/* Area of the 3D twin box in the last frame (the host places M4's twin page there). */
void dash_twin_rect(int *x, int *y, int *w, int *h);

/* ---- read-only view for the tests ---- */
typedef struct {
    int conn, client, controller, replay;
    char state[16], mode[16], fault[24];
    int n_params, n_rows, n_markers, pending;
    long frames_drawn;
} dash_view;
void dash_get_view(dash_view *v);
/* confirmed value (or NaN), slider value and badge ("", "pending", "refused", "unconfirmed") */
int dash_param(const char *name, double *confirmed, double *slider, const char **badge);
/* Sends a set command as releasing the slider would. */
void dash_send_set(const char *name, double value);
/* Centre of a UI element in the last frame ("b-start", "param-kp", "mode-sine", ...); 0 if absent. */
int dash_find(const char *id, int *x, int *y);
/* 1 when the element was enabled in the last frame, 0 when disabled, -1 when absent */
int dash_enabled(const char *id);
/* The info box text of an element (title, what, higher, lower); 0 when it has none. */
int dash_help(const char *id, char *out, size_t cap);
/* mean error and oscillation of the visible window, mm (NaN when no samples) */
void dash_stats(double *mean, double *osc);
/* the markers' x (s) and labels, for the marker tests */
int dash_marker(int i, double *x_s, const char **label);
/* row i of the series: x (s) and the 7 columns (NaN = gap) */
int dash_row(int i, double *x_s, double cols[7]);

#ifdef __cplusplus
}
#endif
#endif
