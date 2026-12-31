/* m3_move with m3_fast_fan: the ball goes to a new height. The ball is the one measured on 30 December 2026 (see test_sine). */
#include <math.h>
#include <string.h>
#include <unity.h>

#include "m3_fast_fan.h"
#include "m3_move.h"

void setUp(void) {}
void tearDown(void) {}

#define AHEAD 116
#define PICTURE 45
static const float HOVER = 1990.0f, N_MIN = 1200.0f, N_MAX = 3200.0f;
static m3_ff_t c;
static m3_move_t s;
static m3_move_cfg_t k;
static float h, v, n, sent[256], seen[256], n_lo, n_hi;
static unsigned ms;

static void start(float at)
{
    memset(&c, 0, sizeof c);
    m3_ff_capped(&c.cfg);
    m3_ff_reset(&c);
    m3_move_default(&k);
    m3_move_start(&s, &k, at, 0.0f);
    h = at;
    v = 0.0f;
    n = n_lo = n_hi = HOVER;
    ms = 0;
    for (int i = 0; i < 256; i++) {
        sent[i] = HOVER;
        seen[i] = at;
    }
}

/* Flies for t ms with a ball that is `gain` times as sensitive and `slow` times as slow. Returns the last moment (ms) at
 * which the ball was more than 20 mm away from the goal; *past: how far it went past the goal. */
static int fly(float goal, int t, float gain, float slow, float *past)
{
    const float side = goal > h ? 1.0f : -1.0f;
    int last = 0;
    *past = 0.0f;
    for (int i = 1; i <= t; i++) {
        ms++;
        m3_move_step(&s, goal, 0.001f);
        c.ahead = 1;
        c.ahead_ff = s.ff;
        c.ahead_vel = s.ref_vel;
        if (ms % 16u == 0u) n = m3_ff_step(&c, s.ref, seen[(ms - PICTURE) & 255u], 0.016f, HOVER, N_MIN, N_MAX);
        n_lo = fminf(n_lo, n);
        n_hi = fmaxf(n_hi, n);
        sent[ms & 255u] = n;
        v += (gain / k.ball_u * (sent[(ms - AHEAD) & 255u] - HOVER) - v) * 0.001f / (slow * k.ball_s);
        h += v * 0.001f;
        seen[ms & 255u] = h;
        if (fabsf(goal - h) > 20.0f) last = i;
        *past = fmaxf(*past, (h - goal) * side);
    }
    return last;
}

void test_goes_far_quickly_without_overshoot(void)
{
    float past;
    start(200.0f);
    TEST_ASSERT_TRUE(fly(800.0f, 6000, 1.0f, 1.0f, &past) < 3000);
    TEST_ASSERT_TRUE(past < 10.0f);
    TEST_ASSERT_TRUE(fly(200.0f, 6000, 1.0f, 1.0f, &past) < 3000);
    TEST_ASSERT_TRUE(past < 10.0f);
    TEST_ASSERT_TRUE_MESSAGE(n_lo > N_MIN && n_hi < N_MAX, "the throttle keeps a margin");
}

void test_a_different_ball_still_settles(void)
{
    const float gain[] = {0.75f, 1.25f, 1.0f, 1.0f, 1.25f}, slow[] = {1.0f, 1.0f, 0.7f, 1.4f, 1.3f};
    for (int i = 0; i < 5; i++) {
        float past;
        start(300.0f);
        TEST_ASSERT_TRUE(fly(700.0f, 8000, gain[i], slow[i], &past) < 4000);
        TEST_ASSERT_TRUE(past < 60.0f);
    }
}

void test_a_new_goal_on_the_way(void)
{
    float past;
    start(300.0f);
    fly(800.0f, 700, 1.0f, 1.0f, &past);
    TEST_ASSERT_TRUE(fly(250.0f, 6000, 1.0f, 1.0f, &past) < 3500);
    TEST_ASSERT_TRUE(past < 10.0f);
}

void test_keeps_its_limits_and_takes_over_a_moving_target(void)
{
    m3_move_default(&k);
    m3_move_start(&s, &k, 500.0f, 100.0f);
    float ref = s.ref, vel = s.ref_vel;
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 500.0f, ref);
    for (int i = 0; i < 8000; i++) {
        m3_move_step(&s, i < 3000 ? 800.0f : i < 3500 ? 150.0f : 600.0f, 0.001f);
        TEST_ASSERT_TRUE(fabsf(s.ref_vel) <= k.v_max + 0.1f);
        TEST_ASSERT_TRUE(fabsf(s.ref_vel - vel) <= k.a_max * 0.001f + 0.01f);
        TEST_ASSERT_TRUE(fabsf(s.ref - ref) <= k.v_max * 0.001f + 0.01f);
        ref = s.ref;
        vel = s.ref_vel;
    }
    TEST_ASSERT_FLOAT_WITHIN(0.5f, 600.0f, s.ref);
    TEST_ASSERT_FLOAT_WITHIN(1.0f, 0.0f, s.ff);
}

void test_a_long_pause_is_no_jump(void)
{
    m3_move_default(&k);
    m3_move_start(&s, &k, 300.0f, 0.0f);
    m3_move_step(&s, 800.0f, 5.0f);
    TEST_ASSERT_TRUE(s.pos < 305.0f);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_goes_far_quickly_without_overshoot);
    RUN_TEST(test_a_different_ball_still_settles);
    RUN_TEST(test_a_new_goal_on_the_way);
    RUN_TEST(test_keeps_its_limits_and_takes_over_a_moving_target);
    RUN_TEST(test_a_long_pause_is_no_jump);
    return UNITY_END();
}
