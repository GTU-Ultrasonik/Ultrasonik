#include "game_core.h"

#include <string.h>

void game_cfg_default(game_cfg_t *c)
{
    memset(c, 0, sizeof(*c));
    c->countdown_ms = 3000u;
    c->pause_after_ms = UC_T_GAME_NO_GAME_IN_MS;
    c->debounce_ms = 25u;
    c->over_lock_ms = 1000u;
    c->hold_ms = 3000u;
    c->game_ms = 60000u;
    c->zone_hyst_mm = 5;
    c->knob_event_pm = 10u;
    c->fixed_strips = false;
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

static void set_phase(game_t *g, uint8_t phase, uint32_t now)
{
    if (g->phase != phase) {
        g->phase = phase;
        g->phase_since = now;
        g->event = true;
    }
}

static void beep(game_t *g, uint32_t now, uint32_t ms) { g->beep_until = now + ms; }

void game_init(game_t *g, const game_cfg_t *cfg, uint32_t seed, uint32_t now)
{
    memset(g, 0, sizeof(*g));
    if (cfg) g->cfg = *cfg;
    else game_cfg_default(&g->cfg);
    g->rng = seed;
    g->ball_mm = UC_BALL_INVALID;
    g->phase = UC_GAME_WAITING;
    g->phase_since = now;
    g->last_tick = now;
}

int16_t game_strip_mm(const game_t *g, unsigned i)
{
    if (i >= GAME_STRIPS) return INT16_MIN;
    if (g->cfg.fixed_strips) return g->cfg.strip_mm[i];
    if (!g->have_in || g->hi_mm <= g->lo_mm) return INT16_MIN;
    return (int16_t)(g->lo_mm + (int32_t)(g->hi_mm - g->lo_mm) * (int32_t)i / (int32_t)GAME_ZONES);
}

bool game_inside(const game_t *g, unsigned z, int16_t mm, bool was_in)
{
    if (z >= GAME_ZONES || mm == UC_BALL_INVALID) return false;
    int16_t lo = game_strip_mm(g, z), hi = game_strip_mm(g, z + 1);
    if (lo == INT16_MIN || hi == INT16_MIN || hi <= lo) return false;
    if (was_in) return mm >= lo - g->cfg.zone_hyst_mm && mm < hi + g->cfg.zone_hyst_mm;
    return mm >= lo && mm < hi;
}

static void update_in_zone(game_t *g)
{
    bool now_in = g->phase == UC_GAME_PLAYING && game_inside(g, g->zone, g->ball_mm, g->in_zone);
    if (now_in != g->in_zone) {
        g->in_zone = now_in;
        g->event = true;
        if (!now_in) g->held_ms = 0; /* leaving restarts the hold time */
    }
}

static void new_zone(game_t *g, bool first)
{
    if (first) {
        g->zone = (uint8_t)(rnd(g) % GAME_ZONES);
    } else {
        uint8_t z = (uint8_t)(rnd(g) % (GAME_ZONES - 1u));
        g->zone = z >= g->zone ? (uint8_t)(z + 1u) : z; /* never the same zone twice in a row */
    }
    g->in_zone = false;
    g->held_ms = 0;
    g->event = true;
}

static void reset_game(game_t *g)
{
    g->score = 0;
    g->held_ms = 0;
    g->in_zone = false;
    g->left_ms = g->cfg.game_ms;
}

void game_on_game_in(game_t *g, const uc_game_in_t *m, uint32_t now)
{
    g->have_in = true;
    g->in_at = now;
    g->ball_mm = m->ball_mm;
    g->lo_mm = m->range_lo_mm;
    g->hi_mm = m->range_hi_mm;
    bool enabled = m->game_enabled != 0;
    if (g->enabled && !enabled) { /* left game mode: start again from waiting */
        reset_game(g);
        set_phase(g, UC_GAME_WAITING, now);
    }
    g->enabled = enabled;
    update_in_zone(g);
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

static void press(game_t *g, uint32_t now)
{
    g->event = true;
    if (g->phase == UC_GAME_OVER) {
        if (now - g->phase_since >= g->cfg.over_lock_ms) {
            reset_game(g);
            set_phase(g, UC_GAME_WAITING, now);
        }
        return;
    }
    if (g->phase == UC_GAME_WAITING && g->enabled) {
        reset_game(g);
        set_phase(g, UC_GAME_COUNTDOWN, now);
        beep(g, now, 80);
    }
}

void game_buttons(game_t *g, bool a_pressed, bool b_pressed, uint32_t now)
{
    if (debounce(&g->a, a_pressed, now, g->cfg.debounce_ms)) press(g, now);
    if (debounce(&g->b, b_pressed, now, g->cfg.debounce_ms)) press(g, now);
}

void game_set_knob(game_t *g, uint16_t knob_pm)
{
    if (knob_pm > 1000u) knob_pm = 1000u;
    g->knob_pm = knob_pm;
    if (g->phase == UC_GAME_PLAYING) {
        int d = (int)knob_pm - (int)g->knob_sent;
        if (d >= (int)g->cfg.knob_event_pm || -d >= (int)g->cfg.knob_event_pm) g->event = true;
    }
}

bool game_tick(game_t *g, uint32_t now)
{
    uint32_t dt = now - g->last_tick;
    g->last_tick = now;
    if (dt > 1000u) dt = 1000u; /* a stalled caller never jumps the clocks */
    bool fresh = g->have_in && (now - g->in_at) < g->cfg.pause_after_ms && g->ball_mm != UC_BALL_INVALID;
    if (!g->enabled && g->phase != UC_GAME_WAITING) {
        reset_game(g);
        set_phase(g, UC_GAME_WAITING, now);
    }
    switch (g->phase) {
    case UC_GAME_COUNTDOWN: {
        if (!fresh) { /* the countdown waits for the camera */
            g->phase_since += dt;
            break;
        }
        uint32_t t = now - g->phase_since;
        uint32_t before = t - dt;
        if (t / 1000u != before / 1000u && t < g->cfg.countdown_ms) beep(g, now, 80);
        if (t >= g->cfg.countdown_ms) {
            set_phase(g, UC_GAME_PLAYING, now);
            new_zone(g, true);
            beep(g, now, 250);
        }
        break;
    }
    case UC_GAME_PLAYING:
        if (!fresh) {
            set_phase(g, UC_GAME_PAUSED, now);
            g->in_zone = false;
            g->held_ms = 0;
            break;
        }
        update_in_zone(g);
        if (g->in_zone) {
            g->held_ms += dt;
            if (g->held_ms >= g->cfg.hold_ms) {
                g->score++;
                g->points++;
                beep(g, now, 150);
                new_zone(g, false);
                update_in_zone(g);
            }
        }
        g->left_ms = g->left_ms > dt ? g->left_ms - dt : 0;
        if (g->left_ms == 0) {
            g->in_zone = false;
            set_phase(g, UC_GAME_OVER, now);
            beep(g, now, 800);
        }
        break;
    case UC_GAME_PAUSED:
        if (fresh) {
            set_phase(g, UC_GAME_PLAYING, now);
            update_in_zone(g);
        }
        break;
    default:
        break;
    }
    bool ev = g->event;
    g->event = false;
    return ev;
}

void game_make_out(game_t *g, uc_game_out_t *out)
{
    out->zone = g->zone;
    out->in_zone = g->in_zone ? 1u : 0u;
    out->phase = g->phase;
    out->score = g->score;
    out->knob_pm = g->phase == UC_GAME_PLAYING ? g->knob_pm : 0u;
    g->knob_sent = out->knob_pm;
}

void game_render(const game_t *g, uint32_t now, uint8_t px[GAME_STRIPS][GAME_STRIP_LEDS])
{
    memset(px, GAME_PX_OFF, GAME_STRIPS * GAME_STRIP_LEDS);
    unsigned s, l;
    if (!g->enabled || g->phase == UC_GAME_WAITING) { /* standby: every strip dim */
        for (s = 0; s < GAME_STRIPS; s++)
            for (l = 0; l < GAME_STRIP_LEDS; l += (g->enabled ? 1u : 2u)) px[s][l] = GAME_PX_DIM;
        return;
    }
    if (g->phase == UC_GAME_COUNTDOWN) { /* strips light up from the bottom as time runs */
        uint32_t t = now - g->phase_since;
        unsigned lit = (unsigned)((t * GAME_STRIPS) / (g->cfg.countdown_ms ? g->cfg.countdown_ms : 1u)) + 1u;
        for (s = 0; s < GAME_STRIPS && s < lit; s++)
            for (l = 0; l < GAME_STRIP_LEDS; l++) px[s][l] = GAME_PX_COUNT;
        return;
    }
    if (g->phase == UC_GAME_OVER) {
        for (s = 0; s < GAME_STRIPS; s++)
            for (l = 0; l < GAME_STRIP_LEDS; l++) px[s][l] = GAME_PX_OVER;
        return;
    }
    /* playing or paused: the two strips around the target; the hold time fills them */
    unsigned filled = g->in_zone ? (unsigned)((g->held_ms * GAME_STRIP_LEDS) / (g->cfg.hold_ms ? g->cfg.hold_ms : 1u)) : 0u;
    for (s = g->zone; s <= (unsigned)g->zone + 1u && s < GAME_STRIPS; s++)
        for (l = 0; l < GAME_STRIP_LEDS; l++) px[s][l] = l < filled ? GAME_PX_HELD : GAME_PX_TARGET;
}

bool game_buzzer_on(const game_t *g, uint32_t now)
{
    return g->beep_until && (int32_t)(g->beep_until - now) > 0;
}

int game_led_index(unsigned strip, unsigned led, bool top_first, bool serpentine)
{
    if (strip >= GAME_STRIPS || led >= GAME_STRIP_LEDS) return -1;
    unsigned pos = top_first ? GAME_STRIPS - 1u - strip : strip; /* position in the chain */
    unsigned i = (serpentine && (pos & 1u)) ? GAME_STRIP_LEDS - 1u - led : led;
    return (int)(pos * GAME_STRIP_LEDS + i);
}

uint32_t game_led_current_ma(const uint8_t (*rgb)[3], unsigned n, uint8_t brightness)
{
    uint32_t sum = 0; /* sum of channel values, 0..255 each */
    for (unsigned i = 0; i < n; i++) sum += (uint32_t)rgb[i][0] + rgb[i][1] + rgb[i][2];
    /* drive = sum / 255 * mA per channel * brightness / 255, rounded up */
    uint32_t drive = (sum * GAME_LED_MA_PER_CHANNEL * brightness + 255u * 255u - 1u) / (255u * 255u);
    return drive + n * GAME_LED_MA_IDLE;
}

uint8_t game_led_brightness(const uint8_t (*rgb)[3], unsigned n, uint8_t brightness, uint16_t budget_ma)
{
    if (game_led_current_ma(rgb, n, brightness) <= budget_ma) return brightness;
    uint8_t lo = 0, hi = brightness; /* largest brightness within the budget */
    while (lo < hi) {
        uint8_t mid = (uint8_t)((lo + hi + 1u) / 2u);
        if (game_led_current_ma(rgb, n, mid) <= budget_ma) lo = mid;
        else hi = (uint8_t)(mid - 1u);
    }
    return lo;
}
