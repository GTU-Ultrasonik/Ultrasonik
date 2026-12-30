/* m3_fast_fan: the PID for the brushless motor, against a simple motor and ball (2.3 mm/s per unit, ball 0.48 s,
 * 0.15 s until a command acts), as found in the flights of 29 December 2026. */
#include <math.h>
#include <string.h>
#include <unity.h>

#include "m3_ctrl.h"
#include "m3_fast_fan.h"

void setUp(void) {}
void tearDown(void) {}

static const float DT = 1.0f / 60.0f, HOVER = 1656.0f;
static m3_ff_t s;
static float h, v, sent[9];
static float ball_s = 0.48f, n_top = 2200.0f;

static void start(float height)
{
    memset(&s, 0, sizeof s);
    m3_ff_default(&s.cfg);
    ball_s = 0.48f;
    n_top = 2200.0f;
    m3_ff_reset(&s);
    h = height;
    v = 0.0f;
    for (int i = 0; i < 9; i++) sent[i] = HOVER;
}

/* returns the largest distance from the target in the last `watch` steps */
static float fly(float target, float real_hover, float gain, int steps, int watch)
{
    float worst = 0.0f;
    for (int k = 0; k < steps; k++) {
        memmove(sent + 1, sent, 8 * sizeof sent[0]);
        sent[0] = m3_ff_step(&s, target, h, DT, HOVER, 1200.0f, n_top);
        TEST_ASSERT_TRUE(sent[0] >= 1200.0f && sent[0] <= n_top);
        v += (gain * (sent[8] - real_hover) - v) * DT / ball_s;
        h += v * DT;
        if (h < 0.0f) h = v = 0.0f;
        if (k >= steps - watch && fabsf(h - target) > worst) worst = fabsf(h - target);
    }
    return worst;
}

void test_holds_and_learns_the_hover_throttle(void)
{
    start(500.0f);
    TEST_ASSERT_TRUE(fly(500.0f, HOVER + 40.0f, 2.3f, 1800, 300) < 5.0f); /* the guess is 2 us off */
    TEST_ASSERT_FLOAT_WITHIN(5.0f, 40.0f, s.integ);
}

void test_settles_with_other_motors(void)
{
    const float gains[] = {1.2f, 2.3f, 3.0f};
    for (int i = 0; i < 3; i++) {
        start(300.0f);
        TEST_ASSERT_TRUE(fly(650.0f, HOVER, gains[i], 1800, 300) < 10.0f);
    }
}

/* the cap halves the answer of the ball (1.65 mm/s per unit, 0.42 s: flights of 30 December); weaker and stronger too */
void test_the_cap_settings_settle_with_the_cap(void)
{
    const float gains[] = {0.9f, 1.65f, 2.0f};
    for (int i = 0; i < 3; i++) {
        start(500.0f);
        m3_ff_capped(&s.cfg);
        ball_s = 0.42f;
        n_top = 3200.0f;
        TEST_ASSERT_TRUE(fly(800.0f, HOVER + 340.0f, gains[i], 1800, 300) < 5.0f); /* the hover throttle is 17 us higher */
    }
}

void test_no_windup_while_the_ball_is_stuck(void)
{
    start(30.0f);
    for (int k = 0; k < 3600; k++) m3_ff_step(&s, 800.0f, 30.0f, DT, HOVER, 1200.0f, 2200.0f);
    TEST_ASSERT_TRUE(fabsf(s.integ) <= s.cfg.i_max);
}

void test_a_missed_picture_does_not_upset_it(void)
{
    start(500.0f);
    fly(500.0f, HOVER, 2.3f, 300, 10);
    float n = m3_ff_step(&s, 500.0f, h, 0.19f, HOVER, 1200.0f, 2200.0f);
    TEST_ASSERT_FLOAT_WITHIN(30.0f, HOVER, n);
    n = m3_ff_step(&s, 500.0f, h, -1.0f, HOVER, 1200.0f, 2200.0f); /* unknown time step */
    TEST_ASSERT_TRUE(isfinite(n));
}

void test_the_normal_firmware_does_not_use_it(void)
{
    m3_ctrl_cfg_t cfg;
    m3_ctrl_default_cfg(&cfg);
    TEST_ASSERT_FALSE(cfg.fast_fan);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, cfg.launch_fast_from);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_holds_and_learns_the_hover_throttle);
    RUN_TEST(test_settles_with_other_motors);
    RUN_TEST(test_the_cap_settings_settle_with_the_cap);
    RUN_TEST(test_no_windup_while_the_ball_is_stuck);
    RUN_TEST(test_a_missed_picture_does_not_upset_it);
    RUN_TEST(test_the_normal_firmware_does_not_use_it);
    return UNITY_END();
}
