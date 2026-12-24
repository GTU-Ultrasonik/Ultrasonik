/*
 * Mock M2, M3 and M4 built on the contract tables (stand-ins for testing M5 alone).
 *
 * They send what the real modules send (height 60 Hz, status 30 Hz, model_height and
 * target_points 30 Hz) and answer every command with an ack, range-checked against the
 * contract's parameter table. A tiny simulated ball follows the target, so the graphs,
 * markers and the dashboard-to-ball trace have something real to show.
 *
 * The field `t` is this machine's monotonic clock in ms, so a test on the same machine can
 * measure the delay to the browser. Runs inside an ev_loop (standalone or in dev_stack).
 */
#ifndef MOCK_H
#define MOCK_H

#include "ev.h"
#include "game_core.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int state;   /* UC_M3_STATE_* */
    int fault;   /* UC_M3_FAULT_* */
    int mode;    /* UC_M3_MODE_* */
    int shape;   /* UC_SHAPE_* */
    double h, v, rpm, target, model_h;
    double params[32];
    double wave_t0; /* s */
    int score;
} mock_rig;

typedef struct {
    ev_loop *loop;
    char gw_host[64];
    uint16_t gw_port;
    int only[3];   /* m2, m3, m4 send data */
    int silent[3]; /* ignore commands */
    ev_sock sock[3];
    uint16_t port[3];
    uint32_t session[3];
    mock_rig rig;
    int zone_demo; /* optional automatic player in dev_stack */
    game_t game;
    long frame;
    double last_step, next_30;
    ev_timer timer;
    long commands_seen[3];
    /* last answered command per module: a repeat is answered again, not applied twice */
    uint32_t last_session[3], last_rid[3];
    int have_last[3];
    char last_ack[3][512];
    unsigned long long rng;
} mock_modules;

/* ports: NULL = the contract ports; otherwise ports[i] (0 = any free port) */
int mock_start(mock_modules *m, ev_loop *loop, const char *gw_host, uint16_t gw_port, const char *only,
               const char *silent, const uint16_t *ports);
void mock_stop(mock_modules *m);

#ifdef __cplusplus
}
#endif
#endif
