/* Speed measurement from pulse times (Section 4.3). The computation only: the
 * accuracy against a real pulse generator is the bench test T1.3 (R1.3, B). */
#include <math.h>
#include <unity.h>

#include "m1_bench.h"
#include "m1_limits.h"
#include "m1_speed.h"

void setUp(void) {}
void tearDown(void) {}

void test_speed_ten_known_frequencies_within_2_percent(void)
{
    const float rpms[10] = {500, 800, 1200, 1800, 2500, 3000, 3600, 4200, 5000, 6000};
    float worst = 0.0f;
    for (int k = 0; k < 10; k++) {
        m1_speed_t s;
        m1_speed_init(&s, M1_PULSES_PER_REV);
        double period_us = 60.0e6 / (rpms[k] * M1_PULSES_PER_REV);
        float r = 0.0f;
        for (int i = 0; i < 20; i++) r = m1_speed_on_pulse(&s, 1000u + (uint32_t)llround(i * period_us));
        float err = fabsf(r - rpms[k]) / rpms[k] * 100.0f;
        if (err > worst) worst = err;
        TEST_ASSERT_TRUE_MESSAGE(err < 2.0f, "speed off by more than 2 %");
    }
    bench_metric("R1.3", "speed computation error, ten exact frequencies (S part)", worst, 2.0, "<", "%");
}

void test_speed_averages_the_last_two_periods(void)
{
    m1_speed_t s;
    m1_speed_init(&s, 2);
    m1_speed_on_pulse(&s, 0);
    m1_speed_on_pulse(&s, 10000);               /* 10 ms */
    float r = m1_speed_on_pulse(&s, 30000);     /* 20 ms -> mean 15 ms = 2000 rpm */
    TEST_ASSERT_FLOAT_WITHIN(1.0f, 2000.0f, r);
}

void test_speed_uses_time_since_last_pulse_when_slowing(void)
{
    m1_speed_t s;
    m1_speed_init(&s, 2);
    for (int i = 0; i < 5; i++) m1_speed_on_pulse(&s, (uint32_t)i * 10000u);   /* 3000 rpm */
    TEST_ASSERT_FLOAT_WITHIN(1.0f, 3000.0f, m1_speed_now(&s, 40000 + 5000));
    TEST_ASSERT_FLOAT_WITHIN(1.0f, 1000.0f, m1_speed_now(&s, 40000 + 30000)); /* 30 ms, no pulse */
}

void test_speed_zero_200_ms_after_the_last_pulse(void)
{
    m1_speed_t s;
    m1_speed_init(&s, 2);
    for (int i = 0; i < 5; i++) m1_speed_on_pulse(&s, (uint32_t)i * 10000u);
    TEST_ASSERT_TRUE(m1_speed_now(&s, 40000 + 199000) > 0.0f);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, m1_speed_now(&s, 40000 + 200000));
    bench_metric("R1.3", "0 rpm after the pulses stop (S part)", 200.0, 200.0, "<=", "ms");
}

void test_speed_survives_counter_wrap(void)
{
    m1_speed_t s;
    m1_speed_init(&s, 2);
    uint32_t t0 = 0xFFFFFFFFu - 25000u;
    for (int i = 0; i < 6; i++) m1_speed_on_pulse(&s, t0 + (uint32_t)i * 10000u);   /* wraps */
    TEST_ASSERT_FLOAT_WITHIN(1.0f, 3000.0f, m1_speed_now(&s, t0 + 50000u + 1000u));
}

void test_speed_pulse_just_after_now_counts_as_now(void)
{
    m1_speed_t s;
    m1_speed_init(&s, 2);
    for (int i = 0; i < 4; i++) m1_speed_on_pulse(&s, 1000u + (uint32_t)i * 10000u);
    TEST_ASSERT_EQUAL_UINT32(0u, m1_speed_since_pulse_us(&s, 31000u - 40u));   /* pulse stamped 40 us later */
    TEST_ASSERT_FLOAT_WITHIN(1.0f, 3000.0f, m1_speed_now(&s, 31000u - 40u));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_speed_pulse_just_after_now_counts_as_now);
    RUN_TEST(test_speed_ten_known_frequencies_within_2_percent);
    RUN_TEST(test_speed_averages_the_last_two_periods);
    RUN_TEST(test_speed_uses_time_since_last_pulse_when_slowing);
    RUN_TEST(test_speed_zero_200_ms_after_the_last_pulse);
    RUN_TEST(test_speed_survives_counter_wrap);
    return UNITY_END();
}
