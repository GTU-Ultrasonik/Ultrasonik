/*
 * Zone game logic (M5; contract 1.1.0). No hardware calls, no allocation: time, button
 * levels and the potentiometer are passed in, so the same code runs on the game board and
 * in the native tests on Windows and Linux.
 *
 * Display: GAME_STRIPS LED strips beside the tube at increasing heights (strip 0 lowest).
 * Two neighbouring strips enclose a zone: 7 strips, 6 zones. The game lights the two strips
 * around the target zone; the player holds the ball there with the potentiometer, which
 * sets the bottom blower directly (knob_pm in game_out; M3 turns it into the blower command).
 *
 * Rules: the ball inside the target zone for hold_ms without a break scores a point and a
 * new random zone is chosen; leaving the zone restarts the hold time. A game lasts game_ms
 * of playing time. Phases: waiting -> (button) countdown -> playing <-> paused (no fresh
 * ball height for 200 ms; the clocks stop) -> over. Any button in "over" (after 1 s) ->
 * waiting. knob_pm is sent only while playing; in every other phase it is 0.
 */
#ifndef GAME_CORE_H
#define GAME_CORE_H

#include <stdbool.h>
#include <stdint.h>

#include "ultrasonik_contract.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GAME_STRIPS 7u
#define GAME_ZONES (GAME_STRIPS - 1u)
#define GAME_STRIP_LEDS 8u

typedef struct {
    uint32_t countdown_ms;   /* 3000 */
    uint32_t pause_after_ms; /* 200: no fresh game_in -> paused (contract timeout) */
    uint32_t debounce_ms;    /* 25: a button level must be stable this long to count */
    uint32_t over_lock_ms;   /* 1000: buttons ignored right after the end */
    uint32_t hold_ms;        /* 3000: time in the zone that scores a point */
    uint32_t game_ms;        /* 60000: playing time of one game */
    int16_t zone_hyst_mm;    /* 5: the ball leaves the zone only this far beyond a strip */
    uint16_t knob_event_pm;  /* 10: a knob change this large sends game_out at once */
    bool fixed_strips;       /* true: strip heights below; false: game_in range split evenly */
    int16_t strip_mm[GAME_STRIPS]; /* heights of the strips (ball centre), ascending */
} game_cfg_t;

void game_cfg_default(game_cfg_t *c);

typedef struct {
    bool stable;     /* debounced level (true = pressed) */
    bool last_raw;
    uint32_t since;  /* time the raw level last changed */
    uint32_t presses;
} game_button_t;

typedef struct {
    game_cfg_t cfg;
    uint32_t rng;
    /* from game_in */
    bool have_in;
    uint32_t in_at;
    int16_t ball_mm; /* UC_BALL_INVALID when invalid */
    int16_t lo_mm, hi_mm;
    bool enabled;
    /* game state */
    uint8_t phase;   /* UC_GAME_* */
    uint32_t phase_since;
    uint8_t zone;    /* target zone 0..GAME_ZONES-1 */
    bool in_zone;
    uint32_t held_ms;   /* continuous time in the zone so far */
    uint32_t left_ms;   /* playing time left */
    uint32_t last_tick;
    uint16_t score;
    uint16_t knob_pm;   /* latest potentiometer reading 0..1000 */
    uint16_t knob_sent; /* knob_pm in the last game_out */
    uint32_t beep_until;
    game_button_t a, b;
    bool event;         /* something to report now (game_out is sent at once) */
    uint32_t points;    /* points scored since power-up (tests) */
} game_t;

void game_init(game_t *g, const game_cfg_t *cfg, uint32_t seed, uint32_t now);

/* A game_in frame arrived (already CRC- and sequence-checked by the caller). */
void game_on_game_in(game_t *g, const uc_game_in_t *m, uint32_t now);

/* Raw button levels, sampled every loop (true = pressed). Debounced inside. */
void game_buttons(game_t *g, bool a_pressed, bool b_pressed, uint32_t now);

/* Potentiometer, 0..1000 (already smoothed by the caller). */
void game_set_knob(game_t *g, uint16_t knob_pm);

/* Advances the game. Returns true when game_out must be sent now (event). */
bool game_tick(game_t *g, uint32_t now);

void game_make_out(game_t *g, uc_game_out_t *out);

/* Height of strip i (0..GAME_STRIPS-1); INT16_MIN when the range is not known yet. */
int16_t game_strip_mm(const game_t *g, unsigned i);

/* Is a height inside zone z? `was_in` applies the hysteresis (leaving needs zone_hyst_mm). */
bool game_inside(const game_t *g, unsigned z, int16_t mm, bool was_in);

/* LED picture: px[strip][led], strip 0 lowest, led 0 nearest the tube. */
enum { GAME_PX_OFF = 0, GAME_PX_TARGET, GAME_PX_HELD, GAME_PX_DIM, GAME_PX_COUNT, GAME_PX_OVER };
void game_render(const game_t *g, uint32_t now, uint8_t px[GAME_STRIPS][GAME_STRIP_LEDS]);

bool game_buzzer_on(const game_t *g, uint32_t now);

/* USB power budget for WS2812 LEDs. Estimated current: each colour channel draws up to
 * GAME_LED_MA_PER_CHANNEL at full value and full brightness, plus GAME_LED_MA_IDLE per LED.
 * Returns the brightness (0..255) to use: `brightness` when the picture fits in budget_ma,
 * otherwise the largest brightness that does. rgb holds n pixels as R, G, B. */
#define GAME_LED_MA_PER_CHANNEL 20u
#define GAME_LED_MA_IDLE 1u
uint8_t game_led_brightness(const uint8_t (*rgb)[3], unsigned n, uint8_t brightness, uint16_t budget_ma);
uint32_t game_led_current_ma(const uint8_t (*rgb)[3], unsigned n, uint8_t brightness);

/* Position of LED `led` of strip `strip` in the chain of strips.
 *   top_first  : the chain starts at the top strip
 *   serpentine : every second strip in the chain runs the other way
 * Returns -1 outside the display. */
int game_led_index(unsigned strip, unsigned led, bool top_first, bool serpentine);

#ifdef __cplusplus
}
#endif
#endif
