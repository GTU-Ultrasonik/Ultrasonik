/* M5 Studio C99 core. The native test harness and browser WebAssembly host
 * use the same protocol, controls, telemetry, statistics and exports. */
#ifndef DASH_H
#define DASH_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { DASH_CONNECTING = 0, DASH_OPEN = 1, DASH_CLOSED = 2 };

/* ---- host ---- */
void host_ws_send(const char *text, size_t n);
void host_download(const char *name, const void *data, size_t n, const char *mime);
void host_stamp(char *out, size_t cap); /* local time "YYYY-MM-DD_HH-MM-SS" */

/* ---- dashboard ---- */
void dash_init(void);
void dash_on_conn(int state, double now_ms);
void dash_on_message(const char *json, size_t n, double now_ms);
/* Studio actions use the IDs declared in the page. */
int dash_action_enabled(const char *id);
int dash_action(const char *id, double now_ms);
int dash_tick(double now_ms);

/* ---- telemetry and diagnostics ---- */
typedef struct {
    int conn, client, controller, replay;
    char state[16], mode[16], fault[24];
    int n_params, n_rows, n_markers, pending;
} dash_view;
void dash_get_view(dash_view *v);
/* confirmed value (or NaN), slider value and badge ("", "pending", "refused", "unconfirmed") */
int dash_param(const char *name, double *confirmed, double *slider, const char **badge);
/* Sends a set command as releasing the slider would. */
void dash_send_set(const char *name, double value);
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
