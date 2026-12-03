/*
 * Obstacle game logic (M5, Section 8.3). No hardware calls, no allocation: time and
 * button levels are passed in, so the same code runs on the game board and in the
 * native tests on Windows and Linux.
 *
 * Display: 7 columns x 8 levels. Column 1 is next to the tube, column 7 the far end.
 * Obstacles appear in column 7 at random levels and step toward the tube, one column
 * per step; the step period comes from the obstacle speed in game_in. When an
 * obstacle reaches column 1 at the ball's level it is a hit: buzzer, hit reported in
 * game_out (M3 then stops the blowers and the ball drops). An obstacle that leaves
 * column 1 without a hit adds one to the score.
 *
 * Phases: waiting -> (button) countdown 3 s -> playing <-> paused (no fresh ball
 * height for 200 ms) -> over (hit). Any button in "over" (after 1 s) -> waiting.
 * Each button press moves the target level by one, in every phase except "over".
 */
#ifndef GAME_CORE_H
#define GAME_CORE_H

#include <stdbool.h>
#include <stdint.h>

#include "ultrasonik_contract.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GAME_COLS 7u
#define GAME_LEVELS 8u
#define GAME_MAX_OBST 16u

typedef struct {
    uint32_t countdown_ms;     /* 3000 */
    uint32_t pause_after_ms;   /* 200: no fresh game_in -> paused (contract timeout) */
    uint32_t debounce_ms;      /* 25: a level must be stable this long to count */
    uint32_t over_lock_ms;     /* 1000: buttons ignored right after a hit */
    uint32_t buzz_ms;          /* 600 */
    uint8_t hysteresis_pct;    /* 15: % of a level's height beyond a border to change level */
    uint8_t spawn_every;       /* 2: a new obstacle every N steps */
} game_cfg_t;

void game_cfg_default(game_cfg_t *c);

typedef struct {
    bool stable;        /* debounced level (true = pressed) */
    bool last_raw;
    uint32_t since;     /* time the raw level last changed */
    uint32_t presses;   /* presses counted */
} game_button_t;

typedef struct {
    uint8_t col;   /* 1..7 */
    uint8_t level; /* 0..7 */
} game_obstacle_t;

typedef struct {
    game_cfg_t cfg;
    uint32_t rng;
    /* from game_in */
    bool have_in;
    uint32_t in_at;          /* arrival time of the last game_in */
    int16_t ball_mm;         /* UC_BALL_INVALID when invalid */
    int16_t lo_mm, hi_mm;
    bool enabled;
    uint8_t speed;           /* 1..10 obstacle steps per 2 s */
    /* game state */
    uint8_t phase;           /* UC_GAME_* */
    uint8_t target_level;    /* 0..7 */
    int8_t ball_level;       /* -1 = unknown */
    uint16_t score;
    bool hit;
    uint32_t phase_since;
    uint32_t next_step;
    uint32_t steps;
    uint32_t buzz_until;
    game_obstacle_t obst[GAME_MAX_OBST];
    uint8_t n_obst;
    game_button_t up, down;
    bool event;              /* something to report now (game_out sent at once) */
    uint32_t hits_reported;
} game_t;

void game_init(game_t *g, const game_cfg_t *cfg, uint32_t seed, uint32_t now);

/* A game_in frame arrived (already CRC- and sequence-checked by the caller). */
void game_on_game_in(game_t *g, const uc_game_in_t *m, uint32_t now);

/* Raw button levels, sampled every loop (true = pressed). Debounced inside. */
void game_buttons(game_t *g, bool up_pressed, bool down_pressed, uint32_t now);

/* Advances the game. Returns true when game_out must be sent now (event). */
bool game_tick(game_t *g, uint32_t now);

void game_make_out(const game_t *g, uc_game_out_t *out);

/* Level of a height in the usable range, with hysteresis around the current level. */
int8_t game_level_of(int16_t mm, int16_t lo, int16_t hi, int8_t current, uint8_t hysteresis_pct);

/* LED picture: grid[level][col-1], 0 off, 1 obstacle, 2 ball level, 3 target level,
 * 4 dimmed frame (not in game mode). */
enum { GAME_PX_OFF = 0, GAME_PX_OBSTACLE, GAME_PX_BALL, GAME_PX_TARGET, GAME_PX_DIM };
void game_render(const game_t *g, uint8_t grid[GAME_LEVELS][GAME_COLS]);

bool game_buzzer_on(const game_t *g, uint32_t now);

/* Position of a display pixel in the LED chain. The display is GAME_COLS strips of
 * GAME_LEVELS LEDs (one strip per column) chained one after the other.
 *   first_col  : column of the first strip in the chain (1 = next to the tube, or 7)
 *   serpentine : true when every second strip runs top to bottom (data in at the top)
 * Returns -1 for a position outside the display. */
int game_led_index(unsigned col, unsigned level, unsigned first_col, bool serpentine);

#ifdef __cplusplus
}
#endif
#endif
