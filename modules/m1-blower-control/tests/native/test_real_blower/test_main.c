/* The settings of the real bottom blower (m1_real_blower.c) against a model of it: the measured speed curve,
 * and the slow response seen on 23 December 2026 (at most about 700 rpm/s up, 380 rpm/s down). The lag and the
 * delay are not known exactly, so every test runs over a range of them. */
#include <math.h>
#include <string.h>
#include <unity.h>

#include "m1_bench.h"
#include "m1_real_blower.h"

void setUp(void) {}
void tearDown(void) {}

static m1_bench_t b;
static float rpm, phase, applied[1000];
static float gain, tau;
static int delay_ms, low_ms;
static bool off;

static float steady_rpm(float pm)
{
    m1_curve_t c;
    m1_real_blower_curve(&c);
    if (pm < 150.0f) return 0.0f;
    if (pm <= c.pm[0]) return gain * c.rpm[0];
    for (unsigned i = 1; i < M1_CURVE_POINTS; i++)
        if (pm <= c.pm[i])
            return gain * (c.rpm[i - 1] + (pm - c.pm[i - 1]) / (c.pm[i] - c.pm[i - 1]) * (c.rpm[i] - c.rpm[i - 1]));
    return gain * c.rpm[M1_CURVE_POINTS - 1];
}

static void start(void)
{
    rpm = phase = 0.0f;
    low_ms = 0, off = false;
    memset(applied, 0, sizeof applied);
    bench_init(&b, 0xA1, 0xB1);
    m1_real_blower_apply(&b.ctrl);
    TEST_ASSERT_TRUE(bench_rearm(&b));
}

static void run(uint16_t cmd, int ms, bool turns, float *lowest, float *highest)
{
    *lowest = 1e9f;
    *highest = 0.0f;
    for (int k = 0; k < ms; k++) {
        if (k % 10 == 0) bench_cmd(&b, cmd, 0, CT_FCMD_ENABLE, NULL);
        unsigned i = b.now_us / 1000u;
        applied[i % 1000u] = b.ctrl.out.bottom_enable ? b.ctrl.out.bottom_pm : 0.0f;
        float rate = turns ? (steady_rpm(applied[(i + 1000u - (unsigned)delay_ms) % 1000u]) - rpm) / tau : 0.0f;
        /* below its lowest power the blower switches off after a moment: it coasts and gives no speed signal */
        low_ms = applied[(i + 1000u - (unsigned)delay_ms) % 1000u] < 150.0f ? low_ms + 1 : 0;
        if (rpm > 0.0f && low_ms >= 300) off = true;
        if (off) rate = -380.0f;
        if (rpm <= 0.0f) off = false;
        rpm = fmaxf(rpm + fminf(fmaxf(rate, -380.0f), 700.0f) * 0.001f, 0.0f);
        phase += rpm / 30.0f * 0.001f;
        b.now_us += 1000u;
        if (phase >= 1.0f) {
            phase -= 1.0f;
            if (!off) m1_ctrl_on_pulse(&b.ctrl, b.now_us);
        }
        m1_ctrl_tick(&b.ctrl, b.now_us);
        *lowest = fminf(*lowest, rpm);
        *highest = fmaxf(*highest, rpm);
    }
}

void test_real_blower_reaches_and_holds_the_speed(void)
{
    static const uint16_t STEPS[] = {2500, 3500, 2000, 4000};
    float lo, hi;
    for (int n = 0; n < 27; n++) {
        gain = 0.85f + 0.15f * (float)(n % 3);
        tau = 0.2f + 0.3f * (float)(n / 3 % 3);
        delay_ms = n / 9 * 150;
        start();
        for (unsigned s = 0; s < 4; s++) {
            run(STEPS[s], 12000, true, &lo, &hi);
            run(STEPS[s], 3000, true, &lo, &hi);
            TEST_ASSERT_EQUAL(M1_RUN, b.ctrl.state);
            TEST_ASSERT_FLOAT_WITHIN_MESSAGE(60.0f, STEPS[s], lo, "does not hold the speed");
            TEST_ASSERT_FLOAT_WITHIN_MESSAGE(60.0f, STEPS[s], hi, "does not hold the speed");
        }
    }
}

void test_real_blower_slow_start_is_not_a_fault(void)
{
    float lo, hi;
    gain = 1.0f, tau = 0.5f, delay_ms = 900;
    start();
    run(2000, 15000, true, &lo, &hi);
    TEST_ASSERT_EQUAL(M1_RUN, b.ctrl.state);
    TEST_ASSERT_FLOAT_WITHIN(60.0f, 2000.0f, rpm);
}

/* Seen on the bench: 4000 -> 1000 rpm took the power to 4 %, the blower stopped and M1 reported a lost signal. */
void test_real_blower_big_step_down_keeps_it_turning(void)
{
    float lo, hi;
    for (int n = 0; n < 9; n++) {
        gain = 0.85f + 0.15f * (float)(n % 3), tau = 0.2f + 0.3f * (float)(n / 3), delay_ms = 0;
        start();
        run(4700, 15000, true, &lo, &hi);
        run(800, 20000, true, &lo, &hi);
        TEST_ASSERT_EQUAL(M1_RUN, b.ctrl.state);
        TEST_ASSERT_TRUE_MESSAGE(lo > 480.0f, "nearly stopped");
        TEST_ASSERT_FLOAT_WITHIN(60.0f, 800.0f, rpm);
    }
}

void test_real_blower_stalled_is_still_a_fault(void)
{
    float lo, hi;
    start();
    run(2000, 3100, false, &lo, &hi);
    TEST_ASSERT_EQUAL(M1_FAULT, b.ctrl.state);
    TEST_ASSERT_EQUAL(M1F_NO_SPEED_AT_START, b.ctrl.fault);
    TEST_ASSERT_FALSE(b.ctrl.out.bottom_enable);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_real_blower_reaches_and_holds_the_speed);
    RUN_TEST(test_real_blower_slow_start_is_not_a_fault);
    RUN_TEST(test_real_blower_big_step_down_keeps_it_turning);
    RUN_TEST(test_real_blower_stalled_is_still_a_fault);
    return UNITY_END();
}
