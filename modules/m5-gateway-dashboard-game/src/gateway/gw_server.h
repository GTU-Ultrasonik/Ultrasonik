/*
 * Gateway process parts: UDP from the rig, HTTP + WebSocket for browsers, session log,
 * replay. Runs inside an ev_loop, so dev_stack can put the gateway and the mock modules in
 * one process and one loop.
 *
 * Browsers: a broadcast is framed once and the same bytes are appended to every browser's
 * output buffer; a non-blocking send goes out immediately and the rest waits for the socket
 * to accept more. A browser that falls behind by more than GW_DROP_BACKLOG bytes skips live
 * data frames (events are never skipped); one that cannot take an event is disconnected.
 */
#ifndef GW_SERVER_H
#define GW_SERVER_H

#include "ev.h"
#include "gw_core.h"
#include "gw_log.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GW_MAX_CONN 64
#define GW_DROP_BACKLOG (256 * 1024)
#define GW_WS_OUT_MAX (4 * 1024 * 1024)

typedef struct {
    char bind_host[64];
    uint16_t udp_port;   /* 0 = any free port (tests) */
    char http_host[64];
    uint16_t http_port;
    char log_dir[1024];
    char web_dir[1024];
    int log_enabled;
    double forward_hz;
    char replay_file[1024]; /* "" = live */
    double speed;
    int loop_replay;
    gw_config core;
} gw_server_cfg;

typedef struct gw_conn {
    ev_sock sock;
    int in_use;
    int is_ws;
    int cid;
    int closing;          /* close once the output is sent */
    char peer[64];
    uint8_t *in;          /* request / frame input */
    size_t in_len, in_cap;
    uint8_t *frag;        /* fragmented text message being assembled */
    size_t frag_len;
    uint8_t *out;
    size_t out_off, out_len, out_cap;
    double last_rx;
    double last_ping;
} gw_conn;

typedef struct {
    gw_server_cfg cfg;
    ev_loop *loop;
    gw_core core;
    gw_log log;
    int log_open;
    ev_sock udp;
    ev_sock listener;
    gw_conn conns[GW_MAX_CONN];
    gw_conn *connecting;
    double t0;
    ev_timer tick, ack, house, replay;
    double next_tick;
    /* replay */
    gw_lines lines;
    int replay_open;
    int replay_done;
    double replay_start, replay_first;
    int have_first;
    int first_pending; /* the first record has not gone out yet */
    char *pending_line;
    long pending_len;
    int have_pending;
    long replayed;
    /* stats for tests */
    long frames_sent, frames_skipped;
} gw_server;

void gw_server_cfg_defaults(gw_server_cfg *c);
/* Reads config/gateway.json (every key optional). Returns 0 on success. */
int gw_server_load_config(gw_server_cfg *c, const char *path);
int gw_server_start(gw_server *s, ev_loop *loop, const gw_server_cfg *cfg);
void gw_server_stop(gw_server *s);
double gw_server_clock(gw_server *s);

#ifdef __cplusplus
}
#endif
#endif
