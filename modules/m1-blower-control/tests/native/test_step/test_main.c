/* R1.1 / T1.1: the speed loop reaches a new speed quickly without large overshoot.
 * Steps 30 -> 70 % on the simulated blower. Pass: settles within 500 ms (within
 * +-2 % of the new speed); overshoot below 15 % of the step. Also with a +-20 %
 * model error. The step down (70 -> 30 %) is recorded, not judged: a blower cannot
 * brake, it coasts down (tau 0.35 s in the model). Open-loop mode (gains 0) on the
 * speed curve is checked as the S part of R1.2. */
#include <math.h>
#include <stdio.h>
#include <unity.h>

#include "m1_bench.h"
#include "m1_limits.h"

void setUp(void) {}
void tearDown(void) {}

typedef struct { float settle_ms, overshoot_pct, mean_err_pct; } step_result_t;

static step_result_t run_step(float gain, float from_pct, float to_pct, bool open_loop)
{
    static m1_bench_t b;
    bench_init(&b, 0xA1, 0xB1);
    b.sim.gain = gain;
    if (open_loop) bench_config(&b, 0, 0, 20000, 900);
    TEST_ASSERT_TRUE(bench_rearm(&b));
    uint16_t r0 = (uint16_t)(M1_RPM_MAX * from_pct / 100.0f), r1 = (uint16_t)(M1_RPM_MAX * to_pct / 100.0f);
    bench_run_cmd(&b, r0, 0, 3000);                   /* settle at the first speed */
    float peak = b.ctrl.rpm_meas, last_out = 0.0f, sum_err = 0.0f;
    int n_err = 0;
    for (int ms = 0; ms < 1500; ms++) {
        if (ms % 10 == 0) bench_cmd(&b, r1, 0, CT_FCMD_ENABLE, NULL);
        bench_step_ms(&b);
        float rpm = b.ctrl.rpm_meas;
        if ((r1 > r0 && rpm > peak) || (r1 < r0 && rpm < peak) || ms == 0) peak = rpm;
        if (fabsf(rpm - r1) > 0.02f * r1) last_out = (float)(ms + 1);
        if (ms >= 1000) { sum_err += fabsf(rpm - r1); n_err++; }
    }
    TEST_ASSERT_EQUAL(M1_RUN, b.ctrl.state);
    step_result_t r;
    r.settle_ms = last_out;
    r.overshoot_pct = (r1 > r0 ? peak - r1 : r1 - peak) / fabsf((float)r1 - (float)r0) * 100.0f;
    if (r.overshoot_pct < 0) r.overshoot_pct = 0;
    r.mean_err_pct = sum_err / (float)n_err / r1 * 100.0f;
    return r;
}

static void check(const char *name, float gain, float from, float to, bool record)
{
    step_result_t r = run_step(gain, from, to, false);
    char what[128];
    printf("%s: settle %.0f ms, overshoot %.1f %%\n", name, r.settle_ms, r.overshoot_pct);
    if (record) {
        snprintf(what, sizeof what, "settling time, %s", name);
        bench_metric("R1.1", what, r.settle_ms, 500, "<=", "ms");
        snprintf(what, sizeof what, "overshoot, %s", name);
        bench_metric("R1.1", what, r.overshoot_pct, 15, "<", "% of step");
    }
    TEST_ASSERT_TRUE_MESSAGE(r.settle_ms <= 500.0f, "did not settle within 500 ms");
    TEST_ASSERT_TRUE_MESSAGE(r.overshoot_pct < 15.0f, "overshoot 15 % or more");
}

void test_R1_1_step_30_to_70_percent(void) { check("30 -> 70 %, nominal blower", 1.0f, 30, 70, true); }
void test_R1_1_step_down_70_to_30_percent_recorded(void)
{
    step_result_t r = run_step(1.0f, 70, 30, false);
    bench_metric("R1.1", "settling time, 70 -> 30 % (coasting down; recorded, not judged)", r.settle_ms, 1000, "<=",
                 "ms");
    TEST_ASSERT_TRUE(r.settle_ms <= 1000.0f && r.overshoot_pct < 15.0f);
}
void test_R1_1_step_with_model_error_minus_20(void) { check("30 -> 70 %, blower 20 % weaker", 0.8f, 30, 70, true); }
void test_R1_1_step_with_model_error_plus_20(void) { check("30 -> 70 %, blower 20 % stronger", 1.2f, 30, 70, true); }

void test_open_loop_mode_follows_the_speed_curve(void)
{
    step_result_t r = run_step(1.0f, 30, 70, true);
    bench_metric("R1.2", "open-loop mean error on the nominal curve (S part)", r.mean_err_pct, 5, "<=", "%");
    TEST_ASSERT_TRUE(r.mean_err_pct <= 5.0f);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_R1_1_step_30_to_70_percent);
    RUN_TEST(test_R1_1_step_down_70_to_30_percent_recorded);
    RUN_TEST(test_R1_1_step_with_model_error_minus_20);
    RUN_TEST(test_R1_1_step_with_model_error_plus_20);
    RUN_TEST(test_open_loop_mode_follows_the_speed_curve);
    return UNITY_END();
}
