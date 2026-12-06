/* Native tests of the zone game logic (R5.10, R5.11, R5.12 for the zone game, and the rules
 * in game_core.h).
 * Build: gcc -std=c99 -Wall -Wextra -Werror -I../../src/game/core -I../../../../shared/contract/cpp
 *        test_game.c ../../src/game/core/game_core.c -o test_game
 * Prints one "RESULT req|limit|value|pass" line per measured requirement for the report. */
#include <stdio.h>
#include <string.h>

#include "game_core.h"

static int fails = 0, checks = 0;
#define CHECK(c, ...)                                                       \
    do {                                                                    \
        checks++;                                                           \
        if (!(c)) {                                                         \
            fails++;                                                        \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                    \
            printf(__VA_ARGS__);                                            \
            printf("\n");                                                   \
        }                                                                   \
    } while (0)
#define RESULT(req, limit, pass, ...)                                       \
    do {                                                                    \
        printf("RESULT %s|%s|", req, limit);                                \
        printf(__VA_ARGS__);                                                \
        printf("|%s\n", (pass) ? "pass" : "fail");                          \
    } while (0)

/* range 100..700 mm: strips every 100 mm, zone z = (100 + 100 z) .. (200 + 100 z) */
static uc_game_in_t gin(int16_t mm)
{
    uc_game_in_t m = {mm, 100, 700, 1, 3};
    return m;
}

static int16_t centre(unsigned z) { return (int16_t)(150 + 100 * z); }

/* one press of button a, debounced */
static uint32_t press_a(game_t *g, uint32_t t)
{
    for (int k = 0; k < 40; k++, t++) game_buttons(g, true, false, t);
    for (int k = 0; k < 40; k++, t++) game_buttons(g, false, false, t);
    return t;
}

/* steps the game 1 ms at a time with game_in every 33 ms; the ball follows ball(t) */
typedef int16_t (*ball_fn)(const game_t *g, uint32_t t);
static uint32_t run(game_t *g, uint32_t t, uint32_t until, ball_fn ball)
{
    for (; t < until; t++) {
        if (t % 33 == 0) {
            uc_game_in_t m = gin(ball(g, t));
            game_on_game_in(g, &m, t);
        }
        game_tick(g, t);
    }
    return t;
}

static int16_t ball_in_target(const game_t *g, uint32_t t) { (void)t; return centre(g->zone); }
static int16_t ball_low(const game_t *g, uint32_t t) { (void)g; (void)t; return 20; }

/* waiting -> press -> countdown -> playing */
static uint32_t start_playing(game_t *g, uint32_t seed, ball_fn ball)
{
    game_init(g, NULL, seed, 0);
    uint32_t t = run(g, 0, 100, ball_low);
    t = press_a(g, t);
    t = run(g, t, t + 3100, ball_low);
    (void)ball;
    return t;
}

static void test_strips_and_zones(void)
{
    game_t g;
    game_init(&g, NULL, 1, 0);
    CHECK(game_strip_mm(&g, 0) == INT16_MIN, "no range before game_in");
    uc_game_in_t m = gin(300);
    game_on_game_in(&g, &m, 0);
    for (unsigned i = 0; i < GAME_STRIPS; i++) CHECK(game_strip_mm(&g, i) == (int16_t)(100 + 100 * i), "strip %u", i);
    CHECK(game_inside(&g, 2, 300, false) && game_inside(&g, 2, 399, false), "zone 2 = 300..399");
    CHECK(!game_inside(&g, 2, 299, false) && !game_inside(&g, 2, 400, false), "outside zone 2");
    CHECK(game_inside(&g, 2, 296, true) && !game_inside(&g, 2, 294, true), "hysteresis on the way out");
    /* fixed strip heights from the configuration */
    game_cfg_t c;
    game_cfg_default(&c);
    c.fixed_strips = true;
    const int16_t mm[GAME_STRIPS] = {80, 180, 260, 400, 520, 610, 800};
    memcpy(c.strip_mm, mm, sizeof mm);
    game_init(&g, &c, 1, 0);
    CHECK(game_inside(&g, 3, 450, false) && !game_inside(&g, 3, 530, false), "fixed strips");
    /* a ball jittering +-4 mm on the zone border does not flicker in and out */
    game_init(&g, NULL, 1, 0);
    game_on_game_in(&g, &m, 0);
    bool in = game_inside(&g, 2, 301, false);
    int changes = 0;
    for (int i = 0; i < 1000; i++) {
        int16_t v = (int16_t)(300 + ((i * 7919) % 9) - 4);
        bool n = game_inside(&g, 2, v, in);
        changes += n != in;
        in = n;
    }
    CHECK(changes == 0, "%d flickers on a +-4 mm jitter at the border", changes);
}

static void test_R5_10_each_press_counted_once(void)
{
    game_t g;
    game_init(&g, NULL, 1, 0);
    uint32_t t = 0;
    for (int i = 0; i < 200; i++) {
        uint32_t hold = (i % 2) ? 45u : 300u; /* quick and slow presses */
        uint32_t gap = (i % 2) ? 45u : 250u;
        bool a = (i % 4) < 2;                 /* both buttons */
        for (int k = 0; k < 6; k++, t++) game_buttons(&g, a && (k % 2) == 0, !a && (k % 2) == 0, t); /* bounce */
        for (uint32_t k = 0; k < hold; k++, t++) game_buttons(&g, a, !a, t);
        for (int k = 0; k < 6; k++, t++) game_buttons(&g, a && (k % 2) == 1, !a && (k % 2) == 1, t);
        for (uint32_t k = 0; k < gap; k++, t++) game_buttons(&g, false, false, t);
    }
    unsigned n = (unsigned)(g.a.presses + g.b.presses);
    CHECK(n == 200u && g.a.presses == 100u, "presses %u (a %u)", n, (unsigned)g.a.presses);
    RESULT("R5.10", "200 presses quick and slow -> each counted once", n == 200u,
           "%u of 200 counted (6 ms bounce on every edge, both buttons)", n);
}

static void test_start_and_knob_only_while_playing(void)
{
    game_t g;
    game_init(&g, NULL, 7, 0);
    game_set_knob(&g, 600);
    uc_game_out_t o;
    game_make_out(&g, &o);
    CHECK(o.knob_pm == 0 && o.phase == UC_GAME_WAITING, "no knob while waiting");
    uc_game_in_t off = gin(20);
    off.game_enabled = 0;
    game_on_game_in(&g, &off, 0);
    uint32_t t = press_a(&g, 1);
    game_tick(&g, t);
    CHECK(g.phase == UC_GAME_WAITING, "no start outside game mode");
    t = start_playing(&g, 7, ball_low);
    game_set_knob(&g, 600);
    game_make_out(&g, &o);
    CHECK(g.phase == UC_GAME_PLAYING && o.knob_pm == 600, "knob sent while playing (phase %u)", g.phase);
    CHECK(g.zone < GAME_ZONES && g.left_ms <= 60000u, "zone and time set");
    game_set_knob(&g, 2000);
    game_make_out(&g, &o);
    CHECK(o.knob_pm == 1000, "knob clamped to 1000");
}

static void test_score_and_hold_restart(void)
{
    game_t g;
    uint32_t t = start_playing(&g, 11, ball_low);
    uint8_t z0 = g.zone;
    /* 2.5 s in the zone, then out for 0.2 s: no point, the hold time restarts */
    t = run(&g, t, t + 2500, ball_in_target);
    CHECK(g.in_zone && g.held_ms >= 2400, "holding (%u ms)", (unsigned)g.held_ms);
    t = run(&g, t, t + 200, ball_low);
    CHECK(!g.in_zone && g.held_ms == 0 && g.score == 0, "left the zone: restart");
    /* then 3 s without a break: one point and a new, different zone */
    uint32_t enter = t;
    while (g.score == 0 && t < enter + 4000) t = run(&g, t, t + 1, ball_in_target);
    uint32_t took = t - enter;
    CHECK(g.score == 1 && g.zone != z0, "point and new zone (score %u, zone %u -> %u)", g.score, z0, g.zone);
    CHECK(took >= 3000 && took <= 3040, "point after %u ms in the zone", (unsigned)took);
    CHECK(game_buzzer_on(&g, t), "beep on a point");
    /* the new zone is not entered just by being in the old one */
    CHECK(!g.in_zone, "not yet in the new zone");
}

static void test_game_length_and_end(void)
{
    game_t g;
    uint32_t t = start_playing(&g, 5, ball_low);
    uint32_t start = g.phase_since; /* the moment playing began */
    while (g.phase != UC_GAME_OVER && t < start + 62000u) t = run(&g, t, t + 1, ball_in_target);
    CHECK(g.phase == UC_GAME_OVER, "over (phase %u)", g.phase);
    CHECK(t - start >= 60000 && t - start <= 60040, "after %u ms of playing", (unsigned)(t - start));
    CHECK(g.score >= 18 && g.score <= 20, "a perfect player scores ~20 (score %u)", g.score);
    uc_game_out_t o;
    game_make_out(&g, &o);
    CHECK(o.knob_pm == 0 && o.score == g.score, "knob 0 when over");
    /* a press during the lock is ignored; after it the game goes back to waiting */
    t = press_a(&g, t);
    CHECK(g.phase == UC_GAME_OVER, "locked right after the end");
    t = press_a(&g, t + 1200);
    CHECK(g.phase == UC_GAME_WAITING && g.score == 0, "back to waiting, score cleared");
}

static void test_R5_11_in_zone_only_inside_and_at_once(void)
{
    /* the ball is set into each zone in turn: in_zone only for the target zone, and the
     * game_out reporting it is due in the same tick as the game_in that put it there */
    int right = 0, wrong = 0;
    uint32_t worst = 0;
    for (unsigned z = 0; z < GAME_ZONES; z++) {
        game_t g;
        uint32_t t = start_playing(&g, 100 + z, ball_low);
        for (unsigned b = 0; b < GAME_ZONES; b++) {
            uc_game_in_t m = gin(centre(b));
            game_on_game_in(&g, &m, t);
            bool ev = game_tick(&g, t);
            uc_game_out_t o;
            game_make_out(&g, &o);
            if (b == g.zone) {
                right += o.in_zone == 1 && ev;
                uint32_t d = (o.in_zone && ev) ? 0u : 9999u;
                if (d > worst) worst = d;
            } else {
                wrong += o.in_zone == 1;
            }
            /* back below the zones before the next one */
            m = gin(20);
            t += 5;
            game_on_game_in(&g, &m, t);
            game_tick(&g, t);
            t += 5;
        }
    }
    CHECK(right == (int)GAME_ZONES && wrong == 0, "in_zone right %d wrong %d", right, wrong);
    RESULT("R5.11", "in the zone only inside the target zone; game_out at once (<= 50 ms)",
           right == (int)GAME_ZONES && wrong == 0 && worst <= 50,
           "%d/%u entries reported, %d false reports in other zones; game_out due %u ms after game_in",
           right, GAME_ZONES, wrong, (unsigned)worst);
}

static void test_R5_12_pause_and_resume(void)
{
    game_t g;
    uint32_t t = start_playing(&g, 3, ball_low);
    t = run(&g, t, t + 1000, ball_in_target);
    uint32_t left = g.left_ms;
    uint32_t last_in = g.in_at;
    uint32_t paused_at = 0;
    for (; t < last_in + 1500; t++) { /* game_in stops */
        game_tick(&g, t);
        if (!paused_at && g.phase == UC_GAME_PAUSED) paused_at = t;
    }
    uint32_t delay = paused_at - last_in;
    CHECK(paused_at && delay <= 200, "paused after %u ms", (unsigned)delay);
    CHECK(g.left_ms >= left - 210, "the game clock stops while paused (%u -> %u)", (unsigned)left, (unsigned)g.left_ms);
    uc_game_out_t o;
    game_make_out(&g, &o);
    CHECK(o.knob_pm == 0, "no knob while paused");
    uc_game_in_t m = gin(centre(g.zone));
    game_on_game_in(&g, &m, t);
    game_tick(&g, t);
    bool resumed = g.phase == UC_GAME_PLAYING;
    CHECK(resumed, "resumes when data returns");
    m.ball_mm = UC_BALL_INVALID; /* an invalid height also pauses */
    game_on_game_in(&g, &m, t + 10);
    game_tick(&g, t + 10);
    CHECK(g.phase == UC_GAME_PAUSED, "invalid ball pauses");
    RESULT("R5.12", "paused within 200 ms; resumes when data returns; clocks stop", paused_at && delay <= 200 && resumed,
           "paused %u ms after the last game_in; game time lost while paused %u ms; resumed at once",
           (unsigned)delay, (unsigned)(left - g.left_ms));
}

static void test_leaving_game_mode(void)
{
    game_t g;
    uint32_t t = start_playing(&g, 9, ball_low);
    uc_game_in_t m = gin(300);
    m.game_enabled = 0;
    game_on_game_in(&g, &m, t);
    game_tick(&g, t);
    CHECK(g.phase == UC_GAME_WAITING && g.score == 0, "leaving game mode -> waiting");
}

static void test_render(void)
{
    game_t g;
    uint8_t px[GAME_STRIPS][GAME_STRIP_LEDS];
    uint32_t t = start_playing(&g, 21, ball_low);
    game_render(&g, t, px);
    int target = 0, other = 0;
    for (unsigned s = 0; s < GAME_STRIPS; s++)
        for (unsigned l = 0; l < GAME_STRIP_LEDS; l++) {
            if (s == g.zone || s == g.zone + 1u) target += px[s][l] == GAME_PX_TARGET;
            else other += px[s][l] != GAME_PX_OFF;
        }
    CHECK(target == 16 && other == 0, "the two strips around the zone (target %d, other %d)", target, other);
    t = run(&g, t, t + 1500, ball_in_target); /* half the hold time */
    game_render(&g, t, px);
    int held = 0;
    for (unsigned l = 0; l < GAME_STRIP_LEDS; l++) held += px[g.zone][l] == GAME_PX_HELD;
    int want = (int)(g.held_ms * GAME_STRIP_LEDS / g.cfg.hold_ms);
    CHECK(held == want && held >= 3 && held <= 4, "about half the hold time fills half a strip (%d of %d, %u ms)",
          held, want, (unsigned)g.held_ms);
    /* LED chain: every LED used once, for every wiring option */
    for (int tf = 0; tf < 2; tf++)
        for (int sp = 0; sp < 2; sp++) {
            int seen[GAME_STRIPS * GAME_STRIP_LEDS] = {0};
            for (unsigned s = 0; s < GAME_STRIPS; s++)
                for (unsigned l = 0; l < GAME_STRIP_LEDS; l++) {
                    int i = game_led_index(s, l, tf != 0, sp != 0);
                    if (i >= 0 && i < (int)(GAME_STRIPS * GAME_STRIP_LEDS)) seen[i]++;
                }
            for (unsigned i = 0; i < GAME_STRIPS * GAME_STRIP_LEDS; i++) CHECK(seen[i] == 1, "LED %u used once", i);
        }
    CHECK(game_led_index(0, 0, false, false) == 0 && game_led_index(1, 0, false, false) == 8, "bottom strip first");
    CHECK(game_led_index(6, 0, true, false) == 0, "top strip first");
    CHECK(game_led_index(1, 0, false, true) == 15, "serpentine");
    CHECK(game_led_index(7, 0, false, false) == -1, "outside");
}

static void test_led_power_budget(void)
{
    uint8_t rgb[GAME_STRIPS * GAME_STRIP_LEDS][3];
    unsigned n = GAME_STRIPS * GAME_STRIP_LEDS;
    /* playing: two green strips (16 LEDs) at 25 %: well inside 300 mA, unchanged */
    memset(rgb, 0, sizeof rgb);
    for (unsigned i = 0; i < 16; i++) rgb[i][1] = 170;
    uint32_t play = game_led_current_ma((const uint8_t(*)[3])rgb, n, 64);
    CHECK(game_led_brightness((const uint8_t(*)[3])rgb, n, 64, 300) == 64, "two strips keep 25 %% (%u mA)", (unsigned)play);
    /* countdown / game over: all 56 LEDs amber at 25 % would exceed 300 mA: dimmed to fit */
    for (unsigned i = 0; i < n; i++) { rgb[i][0] = 255; rgb[i][1] = 120; rgb[i][2] = 0; }
    uint32_t full = game_led_current_ma((const uint8_t(*)[3])rgb, n, 64);
    uint8_t b = game_led_brightness((const uint8_t(*)[3])rgb, n, 64, 300);
    uint32_t after = game_led_current_ma((const uint8_t(*)[3])rgb, n, b);
    CHECK(full > 300 && b < 64 && after <= 300 && game_led_current_ma((const uint8_t(*)[3])rgb, n, (uint8_t)(b + 1)) > 300,
          "56 amber: %u mA at 25 %% -> brightness %u, %u mA", (unsigned)full, b, (unsigned)after);
    /* worst case, all white at full brightness: about 3.4 A as the M1 team computed */
    for (unsigned i = 0; i < n; i++) rgb[i][0] = rgb[i][1] = rgb[i][2] = 255;
    uint32_t white = game_led_current_ma((const uint8_t(*)[3])rgb, n, 255);
    CHECK(white >= 3300 && white <= 3500, "56 white at full brightness %u mA", (unsigned)white);
    RESULT("CR-M1-04", "game board on USB: LED current within 300 mA", after <= 300,
           "playing %u mA at 25 %%; 56 LEDs amber %u mA at 25 %% -> dimmed to brightness %u, %u mA",
           (unsigned)play, (unsigned)full, b, (unsigned)after);
}

int main(void)
{
    test_led_power_budget();
    test_strips_and_zones();
    test_R5_10_each_press_counted_once();
    test_start_and_knob_only_while_playing();
    test_score_and_hold_restart();
    test_game_length_and_end();
    test_R5_11_in_zone_only_inside_and_at_once();
    test_R5_12_pause_and_resume();
    test_leaving_game_mode();
    test_render();
    printf("game native: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
