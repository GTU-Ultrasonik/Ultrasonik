/* Native tests of the game logic (R5.10, R5.11, R5.12 and the rules in game_core.h).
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

static uc_game_in_t gin(int16_t mm)
{
    uc_game_in_t m = {mm, 100, 900, 1, 5}; /* range 100..900: 100 mm per level */
    return m;
}

/* puts a game into "playing" with the ball at a given height */
static uint32_t start_playing(game_t *g, int16_t mm, uint32_t seed)
{
    game_cfg_t cfg;
    game_cfg_default(&cfg);
    cfg.spawn_every = 0; /* tests place obstacles themselves */
    game_init(g, &cfg, seed, 0);
    uint32_t t = 0;
    uc_game_in_t m = gin(mm);
    game_on_game_in(g, &m, t);
    game_buttons(g, true, false, t);
    t += 30;
    game_buttons(g, true, false, t); /* press -> countdown */
    game_buttons(g, false, false, t + 1);
    for (; t < 3200; t += 10) {
        game_on_game_in(g, &m, t);
        game_buttons(g, false, false, t);
        game_tick(g, t);
    }
    return t;
}

static void test_levels_and_hysteresis(void)
{
    CHECK(game_level_of(100, 100, 900, -1, 15) == 0, "bottom");
    CHECK(game_level_of(899, 100, 900, -1, 15) == 7, "top");
    CHECK(game_level_of(450, 100, 900, -1, 15) == 3, "middle");
    CHECK(game_level_of(50, 100, 900, -1, 15) == 0, "below range clamps");
    CHECK(game_level_of(990, 100, 900, -1, 15) == 7, "above range clamps");
    CHECK(game_level_of(UC_BALL_INVALID, 100, 900, 3, 15) == -1, "invalid");
    /* a ball jittering +-10 mm around the 400 mm border keeps its level */
    int8_t lvl = game_level_of(395, 100, 900, -1, 15);
    int changes = 0;
    for (int i = 0; i < 1000; i++) {
        int16_t mm = (int16_t)(400 + ((i * 7919) % 21) - 10);
        int8_t n = game_level_of(mm, 100, 900, lvl, 15);
        if (n != lvl) changes++;
        lvl = n;
    }
    CHECK(changes == 0, "hysteresis: %d level changes on a +-10 mm jitter", changes);
    CHECK(game_level_of(420, 100, 900, 2, 15) == 3, "clear move changes level");
}

static void test_R5_10_each_press_counted_once(void)
{
    game_t g;
    game_init(&g, NULL, 1, 0);
    uint32_t t = 0;
    int expected = 0;
    for (int i = 0; i < 200; i++) {
        uint32_t hold = (i % 2) ? 45u : 300u;  /* quick and slow presses */
        uint32_t gap = (i % 2) ? 45u : 250u;
        /* contact bounce: 6 ms of chatter when pressing and when releasing */
        for (int k = 0; k < 6; k++, t++) game_buttons(&g, (k % 2) == 0, false, t);
        for (uint32_t k = 0; k < hold; k++, t++) game_buttons(&g, true, false, t);
        for (int k = 0; k < 6; k++, t++) game_buttons(&g, (k % 2) == 1, false, t);
        for (uint32_t k = 0; k < gap; k++, t++) game_buttons(&g, false, false, t);
        expected++;
    }
    CHECK(g.up.presses == 200u, "presses %u", (unsigned)g.up.presses);
    CHECK(g.down.presses == 0u, "down untouched");
    RESULT("R5.10", "200 presses quick and slow -> each counted once", g.up.presses == 200u,
           "%u of %d counted (6 ms bounce on every edge)", (unsigned)g.up.presses, expected);
}

static void test_target_moves_one_level_per_press(void)
{
    game_t g;
    game_init(&g, NULL, 1, 0);
    uint32_t t = 0;
    for (int i = 0; i < 10; i++) { /* 10 presses up: clamped at 7 */
        for (int k = 0; k < 40; k++, t++) game_buttons(&g, true, false, t);
        for (int k = 0; k < 40; k++, t++) game_buttons(&g, false, false, t);
    }
    CHECK(g.target_level == 7, "target %u", g.target_level);
    for (int k = 0; k < 40; k++, t++) game_buttons(&g, false, true, t);
    for (int k = 0; k < 40; k++, t++) game_buttons(&g, false, false, t);
    CHECK(g.target_level == 6, "down one");
}

static void test_R5_11_hit_only_at_ball_level(void)
{
    int hits_at = 0, hits_away = 0, scored = 0;
    uint32_t worst_ms = 0;
    for (uint8_t lvl = 0; lvl < GAME_LEVELS; lvl++) {
        for (uint8_t ob = 0; ob < GAME_LEVELS; ob++) {
            game_t g;
            int16_t mm = (int16_t)(100 + 100 * lvl + 50); /* centre of level lvl */
            uint32_t t = start_playing(&g, mm, 5);
            CHECK(g.phase == UC_GAME_PLAYING, "playing (phase %u)", g.phase);
            CHECK(g.ball_level == (int8_t)lvl, "ball level %d", g.ball_level);
            g.obst[0].col = 2;
            g.obst[0].level = ob;
            g.n_obst = 1;
            uint32_t step_at = g.next_step;
            uc_game_in_t m = gin(mm);
            bool reported = false;
            uint32_t reported_at = 0;
            for (; t < step_at + 3000; t += 1) {
                if (t % 33 == 0) game_on_game_in(&g, &m, t);
                bool ev = game_tick(&g, t);
                uc_game_out_t out;
                game_make_out(&g, &out);
                if (ev && out.hit && !reported) {
                    reported = true;
                    reported_at = t;
                }
            }
            if (ob == lvl) {
                hits_at += reported;
                uint32_t d = reported ? reported_at - step_at : 9999;
                if (d > worst_ms) worst_ms = d;
                CHECK(reported && g.phase == UC_GAME_OVER, "hit at level %u", lvl);
            } else {
                hits_away += reported;
                scored += g.score >= 1;
                CHECK(!reported && g.score >= 1, "no hit away (ball %u, obstacle %u)", lvl, ob);
            }
        }
    }
    RESULT("R5.11", "hit only at the ball's level; game_out hit within 50 ms", hits_at == 8 && hits_away == 0 && worst_ms <= 50,
           "%d/8 hits at the level, %d/56 away, %d/56 scored; game_out with hit %u ms after the step",
           hits_at, hits_away, scored, (unsigned)worst_ms);
}

static void test_R5_12_pause_and_resume(void)
{
    game_t g;
    uint32_t t = start_playing(&g, 450, 3);
    uint32_t last_in = g.in_at; /* time of the last game_in */
    uint32_t paused_at = 0;
    for (; t < last_in + 1000; t++) { /* game_in stops */
        game_tick(&g, t);
        if (!paused_at && g.phase == UC_GAME_PAUSED) paused_at = t;
    }
    uint32_t delay = paused_at - last_in;
    CHECK(paused_at && delay <= 200, "paused after %u ms", (unsigned)delay);
    uint32_t steps = g.steps;
    uc_game_in_t m = gin(450);
    game_on_game_in(&g, &m, t);
    game_tick(&g, t);
    bool resumed = g.phase == UC_GAME_PLAYING;
    CHECK(resumed, "resumes when data returns");
    CHECK(g.steps == steps, "no catch-up burst");
    /* an invalid height also pauses */
    m.ball_mm = UC_BALL_INVALID;
    game_on_game_in(&g, &m, t + 10);
    game_tick(&g, t + 10);
    CHECK(g.phase == UC_GAME_PAUSED, "invalid ball pauses");
    RESULT("R5.12", "paused within 200 ms; resumes when data returns", paused_at && delay <= 200 && resumed,
           "paused %u ms after the last game_in; resumed at once", (unsigned)delay);
}

static void test_phases(void)
{
    game_t g;
    game_init(&g, NULL, 1, 0);
    CHECK(g.phase == UC_GAME_WAITING, "starts waiting");
    uc_game_in_t m = gin(450);
    m.game_enabled = 0;
    game_on_game_in(&g, &m, 0);
    for (int k = 0; k < 40; k++) game_buttons(&g, true, false, (uint32_t)k);
    CHECK(g.phase == UC_GAME_WAITING, "no countdown outside game mode");
    uint32_t t = start_playing(&g, 450, 2);
    CHECK(g.phase == UC_GAME_PLAYING, "countdown -> playing");
    m.game_enabled = 0;
    game_on_game_in(&g, &m, t);
    game_tick(&g, t);
    CHECK(g.phase == UC_GAME_WAITING && g.n_obst == 0, "leaving game mode -> waiting");
}

static void test_over_and_restart(void)
{
    game_t g;
    uint32_t t = start_playing(&g, 450, 9);
    g.obst[0].col = 1;
    g.obst[0].level = (uint8_t)g.ball_level;
    g.n_obst = 1;
    g.obst[0].col = 2;
    uc_game_in_t m = gin(450);
    while (g.phase != UC_GAME_OVER && t < 20000) {
        if (t % 33 == 0) game_on_game_in(&g, &m, t);
        game_tick(&g, t++);
    }
    CHECK(g.phase == UC_GAME_OVER && g.hit, "over after hit");
    CHECK(game_buzzer_on(&g, t), "buzzer on");
    CHECK(!game_buzzer_on(&g, t + 1000), "buzzer off later");
    /* a press during the lock is ignored, after it the game waits again */
    for (int k = 0; k < 40; k++) game_buttons(&g, true, false, t + k);
    for (int k = 40; k < 80; k++) game_buttons(&g, false, false, t + k);
    CHECK(g.phase == UC_GAME_OVER, "locked");
    t += 1500;
    for (int k = 0; k < 40; k++) game_buttons(&g, true, false, t + k);
    CHECK(g.phase == UC_GAME_WAITING && !g.hit && g.score == 0, "new game waits");
}

static void test_full_game_with_spawns(void)
{
    game_cfg_t cfg;
    game_cfg_default(&cfg);
    game_t g;
    game_init(&g, &cfg, 1234, 0);
    uc_game_in_t m = gin(450);
    game_on_game_in(&g, &m, 0);
    uint32_t t = 0;
    for (int k = 0; k < 40; k++, t++) game_buttons(&g, true, false, t);
    game_buttons(&g, false, false, t);
    int levels_seen[GAME_LEVELS] = {0};
    while (g.phase != UC_GAME_OVER && t < 600000) {
        if (t % 33 == 0) game_on_game_in(&g, &m, t);
        game_tick(&g, t);
        for (uint8_t i = 0; i < g.n_obst; i++) levels_seen[g.obst[i].level] = 1;
        t++;
    }
    int distinct = 0;
    for (int i = 0; i < (int)GAME_LEVELS; i++) distinct += levels_seen[i];
    CHECK(g.phase == UC_GAME_OVER, "a still ball is hit eventually");
    CHECK(distinct >= 4, "obstacles at random levels (%d)", distinct);
    uint8_t grid[GAME_LEVELS][GAME_COLS];
    game_render(&g, grid);
    CHECK(grid[g.ball_level][0] == GAME_PX_OBSTACLE || grid[g.ball_level][0] == GAME_PX_BALL, "render");
    printf("full game: score %u after %u ms\n", g.score, (unsigned)t);
}

static void test_led_index(void)
{
    /* every pixel maps to a different LED, for every wiring option */
    for (unsigned fc = 1; fc <= GAME_COLS; fc += GAME_COLS - 1)
        for (int s = 0; s < 2; s++) {
            int seen[GAME_COLS * GAME_LEVELS] = {0};
            for (unsigned col = 1; col <= GAME_COLS; col++)
                for (unsigned lv = 0; lv < GAME_LEVELS; lv++) {
                    int i = game_led_index(col, lv, fc, s != 0);
                    CHECK(i >= 0 && i < (int)(GAME_COLS * GAME_LEVELS), "index range");
                    if (i >= 0 && i < (int)(GAME_COLS * GAME_LEVELS)) seen[i]++;
                }
            for (unsigned i = 0; i < GAME_COLS * GAME_LEVELS; i++) CHECK(seen[i] == 1, "LED %u used once", i);
        }
    CHECK(game_led_index(1, 0, 1, false) == 0, "first LED = column 1, bottom");
    CHECK(game_led_index(2, 0, 1, false) == 8, "second strip");
    CHECK(game_led_index(2, 0, 1, true) == 15, "serpentine: second strip from the top");
    CHECK(game_led_index(7, 7, 7, false) == 7, "chain starting at column 7");
    CHECK(game_led_index(8, 0, 1, false) == -1 && game_led_index(1, 8, 1, false) == -1, "outside");
}

int main(void)
{
    test_led_index();
    test_levels_and_hysteresis();
    test_R5_10_each_press_counted_once();
    test_target_moves_one_level_per_press();
    test_R5_11_hit_only_at_ball_level();
    test_R5_12_pause_and_resume();
    test_phases();
    test_over_and_restart();
    test_full_game_with_spawns();
    printf("game native: %d checks, %d failures\n", checks, fails);
    return fails ? 1 : 0;
}
