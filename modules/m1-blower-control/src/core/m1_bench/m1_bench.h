/*
 * Simulation bench for the native tests and the virtual board: the real
 * controller (m1_core) against the simulated blower, with a stand-in M3 that
 * sends fan_cmd / fan_config frames and decodes the fan_state frames M1 sends.
 *
 * Time advances in 1 ms steps; inside each, the blower is simulated in 100 us
 * sub-steps and every speed pulse goes to the controller at its own time, then
 * the controller's 1 kHz tick runs and a due fan_state frame is sent.
 */
#ifndef M1_BENCH_H
#define M1_BENCH_H

#include <stdbool.h>
#include <stdint.h>

#include "m1_blower_sim.h"
#include "m1_contract.h"
#include "m1_ctrl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    m1_ctrl_t ctrl;
    m1_blower_sim_t sim;
    uint32_t now_us;
    bool frozen;                 /* firmware hang: no tick, no pulses handled, outputs as they were */
    /* stand-in M3 */
    uint32_t m3_session, m3_seq;
    ct_decoder_t m3_dec;
    ct_fan_state_t fs;           /* last fan_state received */
    bool have_fs;
    uint32_t fs_count, fs_last_us, fs_max_gap_us;
    /* bytes M1 sent during the last step (for the virtual board) */
    uint8_t tx[256];
    uint32_t tx_len;
    /* heartbeat edges, for the watchdog checks */
    uint32_t hb_edges, hb_last_edge_us;
    bool hb_prev;
} m1_bench_t;

void bench_init(m1_bench_t *b, uint32_t m1_session, uint32_t m3_session);
/* Encode a fan_cmd with the next sequence number and deliver it (returns the bytes in buf if not NULL). */
uint32_t bench_cmd(m1_bench_t *b, uint16_t rpm, uint8_t top, uint8_t flags, uint8_t *buf);
uint32_t bench_cmd_seq(m1_bench_t *b, uint32_t session, uint32_t seq, uint16_t rpm, uint8_t top, uint8_t flags,
                       uint8_t *buf);
void bench_config(m1_bench_t *b, uint16_t kp_x1000, uint16_t ki_x1000, uint16_t rate, uint16_t power_limit);
void bench_raw(m1_bench_t *b, const uint8_t *bytes, uint32_t len);
void bench_step_ms(m1_bench_t *b);
/* Re-arm (rearm flag, blowers disabled) until M1 reports armed; max 50 ms. */
bool bench_rearm(m1_bench_t *b);
/* Keep sending (rpm, top, enable) every 10 ms for ms milliseconds. */
void bench_run_cmd(m1_bench_t *b, uint16_t rpm, uint8_t top, uint32_t ms);

/* Test evidence: appends one JSON line to the file named by M1_METRICS_FILE (if set). */
void bench_metric(const char *req, const char *what, double value, double limit, const char *op, const char *unit);

#ifdef __cplusplus
}
#endif
#endif
