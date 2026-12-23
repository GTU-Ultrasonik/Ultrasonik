/*
 * The zone game board (M5) as m3_hil's game scenario plays it on the control board's Serial1,
 * and what is measured of M3's game mode (contract Section 8). M5's rules, score and LEDs are
 * not tested here: a fixed script sends the zones and the knob.
 *
 *    0 s  hold mode; the game board already sends zone 5 at full knob: M3 must ignore it (T3.10)
 *    6 s  operator Stop, 8 s mode game, 8.3 s Reset and Start
 *    7 s  knob 400, 18 s knob 700, 28 s knob 200: the knob sets the bottom blower
 *   25 s  the game board is silent for 3 s: blower at 0 rpm, still Run
 *   35 s  game over: 0 rpm, still Run
 * 36.5 s  operator Stop: Idle
 */
#ifndef HIL_GAME_H
#define HIL_GAME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hil_op.h"
#include "m3_contract.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HIL_GAME_DURATION_S 38.0
#define HIL_GAME_START_AT_S 8.3
#define HIL_GAME_IN_PERIOD_S 0.0333 /* main.cpp's game_in period */
#define HIL_GAME_WINDOWS 4u

typedef struct { /* one span with a steady knob: every fan_cmd in it must ask for want_rpm */
    double from_s, to_s;
    unsigned knob_pm, want_rpm;
    unsigned cmds, wrong;
    unsigned lo_rpm, hi_rpm;
} hil_game_window_t;

typedef struct {
    double hold_target_mm;
    /* sender */
    uint32_t session, seq;
    double next_out, next_in;
    unsigned sent;
    /* game_in from the board */
    ct_decoder_t dec;
    unsigned n_in, n_rate, seq_gaps, n_ball, n_flying, n_flying_off;
    uint32_t last_seq;
    double first_rate_s, last_rate_s, max_gap_s, ball_err_sum, ball_err_max;
    int range_lo, range_hi;
    bool enabled_in_hold, enabled_after_stop;
    /* fan_cmd */
    hil_game_window_t win[HIL_GAME_WINDOWS];
    unsigned low_rpm_cmds; /* enabled with 1-799 rpm (CR-M1-03) */
    /* status: messages in each span, and how many of them were not as they must be */
    unsigned n_hold, hold_bad, n_game, game_bad, n_silent, silent_bad, n_over, over_bad, n_stopped, stopped_bad;
    double hold_target_dev;
    bool have_late;
    double late_phase, late_score; /* last status before game over */
} hil_game_t;

void hil_game_init(hil_game_t *g, hil_op_t *op, double hold_target_mm);
/* The bytes the game board sends now (0 when nothing is due); frame holds CT_MAX_FRAME. */
size_t hil_game_out(hil_game_t *g, double now, uint8_t *frame);
bool hil_game_in_due(hil_game_t *g, double now); /* virtual board: is a game_in due? */
void hil_game_on_bytes(hil_game_t *g, double now, const uint8_t *p, size_t n, double true_h_mm);
void hil_game_on_fan_cmd(hil_game_t *g, double now, const ct_fan_cmd_t *c);
void hil_game_on_status(hil_game_t *g, double now, const char *s, size_t n);

/* Contract Section 8: 0 for 0, otherwise 800 + knob x (n_max - 800) / 1000, n_max 5800. */
unsigned hil_game_knob_rpm(unsigned knob_pm);

#ifdef __cplusplus
}
#endif
#endif
