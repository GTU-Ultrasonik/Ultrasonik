/* m3_sine with m3_fast_fan: a fast sine with a ball that differs from the calculated one. The model is the one measured in
 * the flights of 30 December 2026 (tube with the cap): 27.8 mm/s per us (1.39 per unit), 0.34 s, 0.116 s until a command
 * reaches the ball, 0.045 s until its height is known. */
#include <math.h>
#include <string.h>
#include <unity.h>

#include "m3_fast_fan.h"
#include "m3_sine.h"

void setUp(void) {}
void tearDown(void) {}

#define AHEAD 116
#define PICTURE 45
static const float HOVER = 2020.0f, BALL_S = 0.34f, BALL_U = 20.0f / 27.8f, N_MIN = 1120.0f, N_MAX = 3200.0f;
static m3_ff_t c;
static m3_sine_t s;
static float h, v, n, sent[256], seen[256], target;
static unsigned ms;

static void start(float mid, float amp, float period)
{
    memset(&c, 0, sizeof c);
    m3_ff_capped(&c.cfg);
    m3_ff_reset(&c);
    m3_sine_start(&s, mid, amp, period, BALL_S, BALL_U);
    h = target = mid;
    v = 0.0f;
    n = HOVER;
    ms = 0;
    for (int i = 0; i < 256; i++) {
        sent[i] = HOVER;
        seen[i] = mid;
    }
}

/* Flies `turns` turns with a ball that is `gain` times as sensitive and `slow` times as slow. Returns the largest
 * distance between the ball and the sine during the last three turns. */
static float fly(int turns, float gain, float slow)
{
    float worst = 0.0f;
    int done = 0;
    while (done < turns) {
        ms++;
        const float height = seen[(ms - PICTURE) & 255u];
        const int turn = m3_sine_step(&s, 0.001f, target - height, c.cfg.kp, c.cfg.ki, c.cfg.kd);
        if (done >= turns - 3 && fabsf(target - height) > worst) worst = fabsf(target - height);
        done += turn;
        c.ahead = 1;
        c.ahead_ff = s.ff;
        c.ahead_vel = s.ref_vel;
        if (ms % 16u == 0u) { /* a picture */
            target = s.ref;
            n = m3_ff_step(&c, target, height, 0.016f, HOVER, N_MIN, N_MAX);
            TEST_ASSERT_TRUE(n >= N_MIN && n <= N_MAX);
        }
        sent[ms & 255u] = n;
        v += (gain / BALL_U * (sent[(ms - AHEAD) & 255u] - HOVER) - v) * 0.001f / (slow * BALL_S);
        h += v * 0.001f;
        seen[ms & 255u] = h;
    }
    return worst;
}

void test_follows_a_turn_in_three_seconds(void)
{
    start(500.0f, 150.0f, 3.0f);
    TEST_ASSERT_TRUE(fly(14, 1.0f, 1.0f) < 10.0f);
}

void test_learns_a_different_ball(void)
{
    const float gain[] = {0.75f, 1.25f, 1.0f, 1.0f}, slow[] = {1.0f, 1.0f, 0.7f, 1.4f};
    for (int i = 0; i < 4; i++) {
        start(500.0f, 150.0f, 3.0f);
        const float first = fly(5, gain[i], slow[i]), later = fly(12, gain[i], slow[i]);
        TEST_ASSERT_TRUE_MESSAGE(later < 10.0f, "the repeating error must disappear");
        TEST_ASSERT_TRUE_MESSAGE(later < first, "it must get better, not worse");
    }
}

void test_keeps_what_it_learned_at_a_new_speed(void)
{
    start(500.0f, 150.0f, 3.0f);
    fly(14, 0.75f, 1.2f);
    m3_sine_period(&s, 2.79f); /* one step faster, at the end of a turn */
    TEST_ASSERT_EQUAL(0, s.turns);
    TEST_ASSERT_TRUE(fly(3, 0.75f, 1.2f) < 25.0f);
    TEST_ASSERT_TRUE(fly(8, 0.75f, 1.2f) < 10.0f);
}

void test_the_reference_stays_in_its_range(void)
{
    start(500.0f, 300.0f, 2.1f);
    float lo = 1e9f, hi = -1e9f;
    for (int i = 0; i < 20000; i++) {
        m3_sine_step(&s, 0.001f, 0.0f, c.cfg.kp, c.cfg.ki, c.cfg.kd);
        lo = fminf(lo, s.ref);
        hi = fmaxf(hi, s.ref);
    }
    TEST_ASSERT_FLOAT_WITHIN(1.0f, 200.0f, lo);
    TEST_ASSERT_FLOAT_WITHIN(1.0f, 800.0f, hi);
}

void test_need_grows_with_speed_and_size(void)
{
    const float a = m3_sine_need(150.0f, 3.0f, BALL_S, BALL_U);
    TEST_ASSERT_FLOAT_WITHIN(10.0f, 277.0f, a); /* 14 us, as flown */
    TEST_ASSERT_FLOAT_WITHIN(0.5f, 2.0f * a, m3_sine_need(300.0f, 3.0f, BALL_S, BALL_U));
    TEST_ASSERT_TRUE(m3_sine_need(150.0f, 1.5f, BALL_S, BALL_U) > 2.0f * a);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_follows_a_turn_in_three_seconds);
    RUN_TEST(test_learns_a_different_ball);
    RUN_TEST(test_keeps_what_it_learned_at_a_new_speed);
    RUN_TEST(test_the_reference_stays_in_its_range);
    RUN_TEST(test_need_grows_with_speed_and_size);
    return UNITY_END();
}
