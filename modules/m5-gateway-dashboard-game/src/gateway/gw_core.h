/*
 * Gateway logic, independent of sockets so that it can be tested directly.
 *
 * Data flow (Figure 14 of the project documentation):
 *   rig datagram -> parse + validate once (malformed: dropped, counted, logged)
 *                -> canonical text written to the session log
 *                -> forwarding to browsers (<= 30/s, newest value per sender and type)
 *                -> ack: resolves the waiting command -> cmd_state + marker (never dropped)
 *   browser cmd  -> only from the client holding control, never in replay mode
 *                -> command to the owning module(s) -> waits up to 500 ms for the ack
 *
 * Every message is parsed once and kept as its canonical JSON text: the log line, the
 * forwarded data frame and the WebSocket frame are built by copying that text, never by
 * re-encoding. Broadcasts are encoded once and handed to the server, which frames them
 * once for all browsers. All state lives in fixed arrays; nothing is allocated.
 *
 * The gateway never range-checks parameters itself (the owning module does and answers
 * with an ack); it only refuses what it cannot route.
 */
#ifndef GW_CORE_H
#define GW_CORE_H

#include <stddef.h>
#include <stdint.h>

#include "gw_log.h"
#include "uc_json.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GW_MODULES 3    /* m2, m3, m4 */
#define GW_MAX_CLIENTS 32
#define GW_MAX_PENDING 64
#define GW_MAX_SUBS 2
#define GW_SLOTS 64     /* newest message per (type, sender) */
#define GW_RAW 1408     /* canonical text of one message */
#define GW_SMALL 128    /* short JSON values (client_req, value, applied) */
#define GW_OUT (64 * 1024)

typedef struct {
    const char *name; /* "m2" */
    char host[64];    /* configured host, or "auto" */
    uint16_t port;
} gw_dest;

typedef struct {
    gw_dest dest[GW_MODULES];
    double ack_timeout_ms;   /* 500 */
    double offline_ms;       /* 3000 */
    double health_period_ms; /* 1000 */
    int replay;
    int simulation, zone_demo; /* local browser labels, off for the rig */
} gw_config;

typedef struct {
    /* Sends one command datagram. */
    void (*send_udp)(void *ctx, const char *data, size_t n, const char *host, uint16_t port);
    /* One message to one browser. */
    void (*send_client)(void *ctx, int cid, const char *json, size_t n);
    /* One message to every browser; droppable frames may be skipped for a slow browser. */
    void (*broadcast)(void *ctx, const char *json, size_t n, int droppable);
    double (*clock)(void *ctx); /* ms, monotonic, gateway session time */
    void *ctx;
} gw_io;

typedef struct {
    int used;
    int module;            /* 0..2 */
    uint32_t request_id;
    int acked;
    int ok, pending, has_applied;
    char applied[GW_SMALL]; /* canonical JSON value (may be "null") */
    char reason[64];
} gw_sub;

typedef struct {
    int used;
    int client;
    char client_req[GW_SMALL]; /* raw JSON value, "null" if absent */
    char cmd[16];
    char param[48];            /* "" = none */
    char value[GW_SMALL];      /* canonical JSON number, "" = none */
    char mode[16];             /* "" = none */
    char previous[GW_SMALL];   /* "null" if unknown */
    double deadline;
    gw_sub subs[GW_MAX_SUBS];
    int nsubs;
} gw_pending;

typedef struct {
    double last_rx; /* < 0: never */
    long msgs;
    int have_session;
    uint32_t session;
    long restarts;
} gw_module;

typedef struct {
    int used;
    double rx;
    char type[24];
    char src[4];
    size_t len;
    char json[GW_RAW];
} gw_slot;

typedef struct {
    gw_config cfg;
    gw_io io;
    gw_log *log;            /* may be NULL */
    uint32_t session;
    int clients[GW_MAX_CLIENTS];
    int nclients;
    int controller;         /* 0 = nobody */
    int next_cid;
    uint32_t next_req;
    gw_pending pending[GW_MAX_PENDING];
    int npending;
    gw_slot slots[GW_SLOTS];
    int nslots_used;
    gw_module modules[GW_MODULES];
    char learned[GW_MODULES][64];
    /* last confirmed value per parameter (canonical JSON, "" = unknown) */
    char params[32][GW_SMALL];
    long received, dropped, forwarded, udp_sent, udp_blocked;
    char drop_reason[16][32];
    long drop_count[16];
    int ndrop;
    double last_health;
    char hello_static[48 * 1024]; /* "parameters", "read_only", "modes": built once */
    size_t hello_static_len;
    char out[GW_OUT];             /* scratch for outgoing messages */
} gw_core;

void gw_core_init(gw_core *g, const gw_config *cfg, const gw_io *io, gw_log *log);
void gw_config_defaults(gw_config *cfg);

/* rig side */
void gw_on_datagram(gw_core *g, const char *data, size_t n, const char *from_host, uint16_t from_port);
/* A valid message (live or from a replayed log): doc/root point at the message object. */
void gw_on_message(gw_core *g, const uj_doc *d, int root, double rx);

/* browser side */
int gw_connect(gw_core *g);
void gw_disconnect(gw_core *g, int cid);
void gw_on_client(gw_core *g, int cid, const char *json, size_t n);

/* timers */
void gw_check_timeouts(gw_core *g); /* call when the earliest deadline is due */
double gw_next_deadline(const gw_core *g); /* earliest ack deadline, or -1 */
void gw_tick(gw_core *g);           /* forwarding rate (30 Hz) */

/* helpers for the server and the tests */
int gw_module_online(const gw_core *g, int module);
int gw_module_index(const char *name);
/* /api/status JSON into out; returns its length */
size_t gw_status_json(gw_core *g, char *out, size_t cap, const char *log_path);
/* broadcast an already-encoded rig message as an event (replayed markers) */
void gw_broadcast_event(gw_core *g, const char *msg_json, size_t n, double rx);

#ifdef __cplusplus
}
#endif
#endif
