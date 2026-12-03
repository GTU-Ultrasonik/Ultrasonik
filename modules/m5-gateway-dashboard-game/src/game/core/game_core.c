#include "game_core.h"

#include <string.h>

void game_cfg_default(game_cfg_t *c)
{
    c->countdown_ms = 3000u;
    c->pause_after_ms = UC_T_GAME_NO_GAME_IN_MS;
    c->debounce_ms = 25u;
    c->over_lock_ms = 1000u;
    c->buzz_ms = 600u;
    c->hysteresis_pct = 15u;
    c->spawn_every = 2u;
}

static uint32_t rnd(game_t *g)
{
    /* xorshift32: deterministic for a given seed (tests), seeded from hardware on the board */
    uint32_t x = g->rng ? g->rng : 0x9E3779B9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g->rng = x;
    return x;
}

static bool after(uint32_t now, uint32_t t) { return (int32_t)(now - t) >= 0; }

static void set_phase(game_t *g, uint8_t phase, uint32_t now)
{
    if (g->phase != phase) {
        g->phase = phase;
        g->phase_since = now;
        g->event = true;
    }
}

static uint32_t step_period(const game_t *g)
{
    uint8_t s = g->speed < 1 ? 1 : (g->speed > 10 ? 10 : g->speed);
    return 2000u / s;
}

void game_init(game_t *g, const game_cfg_t *cfg, uint32_t seed, uint32_t now)
{
    memset(g, 0, sizeof(*g));
    if (cfg) g->cfg = *cfg;
    else game_cfg_default(&g->cfg);
    g->rng = seed;
    g->ball_mm = UC_BALL_INVALID;
    g->ball_level = -1;
    g->speed = 3;
    g->phase = UC_GAME_WAITING;
    g->phase_since = now;
    g->target_level = 0;
}

int8_t game_level_of(int16_t mm, int16_t lo, int16_t hi, int8_t current, uint8_t hysteresis_pct)
{
    if (mm == UC_BALL_INVALID || hi <= lo) return -1;
    int32_t span = (int32_t)hi - lo;
    int32_t rel = (int32_t)mm - lo;
    /* level = floor(rel * 8 / span), clamped; computed in units of 1/8 mm to stay integer */
    int32_t lvl = rel < 0 ? 0 : (rel * (int32_t)GAME_LEVELS) / span;
    if (lvl >= (int32_t)GAME_LEVELS) lvl = GAME_LEVELS - 1;
    if (current < 0 || lvl == current) return (int8_t)lvl;
    /* change level only when the ball is clearly past the border */
    int32_t margin = span * hysteresis_pct / (100 * (int32_t)GAME_LEVELS);
    int32_t lower = lo + span * current / (int32_t)GAME_LEVELS;
    int32_t upper = lo + span * (current + 1) / (int32_t)GAME_LEVELS;
    if (mm >= lower - margin && mm < upper + margin) return current;
    return (int8_t)lvl;
}

void game_on_game_in(game_t *g, const uc_game_in_t *m, uint32_t now)
{
    g->have_in = true;
    g->in_at = now;
    g->ball_mm = m->ball_mm;
    g->lo_mm = m->range_lo_mm;
    g->hi_mm = m->range_hi_mm;
    g->speed = m->obstacle_speed;
    bool enabled = m->game_enabled != 0;
    if (g->enabled && !enabled) {
        /* left game mode: start again from waiting */
        g->n_obst = 0;
        g->score = 0;
        g->hit = false;
        set_phase(g, UC_GAME_WAITING, now);
    }
    g->enabled = enabled;
    g->ball_level = game_level_of(g->ball_mm, g->lo_mm, g->hi_mm, g->ball_level, g->cfg.hysteresis_pct);
}

static bool debounce(game_button_t *b, bool raw, uint32_t now, uint32_t ms)
{
    if (raw != b->last_raw) {
        b->last_raw = raw;
        b->since = now;
    }
    if (raw != b->stable && (now - b->since) >= ms) {
        b->stable = raw;
        if (raw) {
            b->presses++;
            return true;
        }
    }
    return false;
}

static void press(game_t *g, int dir, uint32_t now)
{
    if (g->phase == UC_GAME_OVER) {
        if (now - g->phase_since >= g->cfg.over_lock_ms) {
            g->n_obst = 0;
            g->score = 0;
            g->hit = false;
            set_phase(g, UC_GAME_WAITING, now);
        }
        return;
    }
    int t = (int)g->target_level + dir;
    if (t < 0) t = 0;
    if (t > (int)GAME_LEVELS - 1) t = GAME_LEVELS - 1;
    g->target_level = (uint8_t)t;
    g->event = true;
    if (g->phase == UC_GAME_WAITING && g->enabled && g->ball_level >= 0) set_phase(g, UC_GAME_COUNTDOWN, now);
}

void game_buttons(game_t *g, bool up_pressed, bool down_pressed, uint32_t now)
{
    if (debounce(&g->up, up_pressed, now, g->cfg.debounce_ms)) press(g, +1, now);
    if (debounce(&g->down, down_pressed, now, g->cfg.debounce_ms)) press(g, -1, now);
}

static void step_obstacles(game_t *g, uint32_t now)
{
    g->steps++;
    uint8_t keep = 0;
    for (uint8_t i = 0; i < g->n_obst; i++) {
        game_obstacle_t o = g->obst[i];
        if (o.col == 1) { /* passed the tube without a hit */
            g->score++;
            g->event = true;
            continue;
        }
        o.col--;
        g->obst[keep++] = o;
    }
    g->n_obst = keep;
    for (uint8_t i = 0; i < g->n_obst; i++) {
        if (g->obst[i].col == 1 && (int8_t)g->obst[i].level == g->ball_level) {
            g->hit = true;
            g->hits_reported++;
            g->buzz_until = now + g->cfg.buzz_ms;
            set_phase(g, UC_GAME_OVER, now);
            return;
        }
    }
    if (g->cfg.spawn_every && (g->steps % g->cfg.spawn_every) == 0 && g->n_obst < GAME_MAX_OBST) {
        g->obst[g->n_obst].col = GAME_COLS;
        g->obst[g->n_obst].level = (uint8_t)(rnd(g) % GAME_LEVELS);
        g->n_obst++;
    }
}

bool game_tick(game_t *g, uint32_t now)
{
    bool fresh = g->have_in && (now - g->in_at) < g->cfg.pause_after_ms && g->ball_mm != UC_BALL_INVALID;
    if (!g->enabled && g->phase != UC_GAME_WAITING) set_phase(g, UC_GAME_WAITING, now);
    switch (g->phase) {
    case UC_GAME_COUNTDOWN:
        if (!fresh) break;
        if (now - g->phase_since >= g->cfg.countdown_ms) {
            set_phase(g, UC_GAME_PLAYING, now);
            g->next_step = now + step_period(g);
        }
        break;
    case UC_GAME_PLAYING:
        if (!fresh) {
            set_phase(g, UC_GAME_PAUSED, now);
            break;
        }
        while (g->phase == UC_GAME_PLAYING && after(now, g->next_step)) {
            g->next_step += step_period(g);
            step_obstacles(g, now);
        }
        break;
    case UC_GAME_PAUSED:
        if (fresh) {
            set_phase(g, UC_GAME_PLAYING, now);
            g->next_step = now + step_period(g); /* no catch-up burst after a pause */
        }
        break;
    default:
        break;
    }
    bool ev = g->event;
    g->event = false;
    return ev;
}

void game_make_out(const game_t *g, uc_game_out_t *out)
{
    out->target_level = g->target_level;
    out->hit = g->hit ? 1u : 0u;
    out->phase = g->phase;
    out->score = g->score;
}

void game_render(const game_t *g, uint8_t grid[GAME_LEVELS][GAME_COLS])
{
    memset(grid, GAME_PX_OFF, GAME_LEVELS * GAME_COLS);
    if (!g->enabled) { /* dimmed frame outside game mode */
        for (unsigned c = 0; c < GAME_COLS; c++) grid[0][c] = grid[GAME_LEVELS - 1][c] = GAME_PX_DIM;
        return;
    }
    if (g->target_level < GAME_LEVELS) grid[g->target_level][0] = GAME_PX_TARGET;
    if (g->ball_level >= 0) grid[g->ball_level][0] = GAME_PX_BALL;
    for (uint8_t i = 0; i < g->n_obst; i++)
        if (g->obst[i].col >= 1 && g->obst[i].col <= GAME_COLS) grid[g->obst[i].level][g->obst[i].col - 1] = GAME_PX_OBSTACLE;
}

bool game_buzzer_on(const game_t *g, uint32_t now) { return g->buzz_until && !after(now, g->buzz_until); }

int game_led_index(unsigned col, unsigned level, unsigned first_col, bool serpentine)
{
    if (col < 1 || col > GAME_COLS || level >= GAME_LEVELS) return -1;
    unsigned strip = first_col == GAME_COLS ? GAME_COLS - col : col - 1;
    unsigned pos = (serpentine && (strip & 1u)) ? GAME_LEVELS - 1 - level : level;
    return (int)(strip * GAME_LEVELS + pos);
}
