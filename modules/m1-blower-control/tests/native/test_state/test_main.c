/* R1.10 / T1.10: fan_state is sent steadily; the top blower follows its level.
 * Log 10 min -> 100 Hz, no gap above 25 ms (also with an irregular main loop); each
 * assist level applied within one command period (10 ms). */
#include <stdlib.h>
#include <unity.h>

#include "m1_bench.h"
#include "m1_limits.h"

void setUp(void) {}
void tearDown(void) {}

static m1_bench_t b;
static const uint16_t DUTY[M1_TOP_LEVELS] = M1_TOP_DUTY_PM;

void test_R1_10_fan_state_100_hz_for_ten_minutes(void)
{
    bench_init(&b, 0xA1, 0xB1);
    TEST_ASSERT_TRUE(bench_rearm(&b));
    uint32_t c0 = b.fs_count;
    bench_run_cmd(&b, 3000, 1, 600000);
    double rate = (double)(b.fs_count - c0) / 600.0;
    TEST_ASSERT_TRUE(rate > 99.9 && rate < 100.1);
    TEST_ASSERT_TRUE(b.fs_max_gap_us <= 25000u);
    TEST_ASSERT_EQUAL_UINT32(b.m3_seq, b.fs.echo_seq);
    bench_metric("R1.10", "fan_state rate over 10 min", rate, 100, ">=", "Hz");
    bench_metric("R1.10", "largest gap between fan_state frames", b.fs_max_gap_us / 1000.0, 25, "<=", "ms");
}

void test_R1_10_fan_state_steady_with_an_irregular_main_loop(void)
{
    m1_ctrl_t c;
    m1_ctrl_init(&c, 1, 0);
    uint8_t frame[CT_MAX_FRAME];
    uint32_t now = 0, last = 0, worst = 0, n = 0;
    srand(3);
    while (now < 60000000u) {                       /* 60 s, the loop runs every 1..12 ms */
        now += 1000u + (uint32_t)(rand() % 11000);
        m1_ctrl_tick(&c, now);
        if (m1_ctrl_fan_state(&c, frame, now)) {
            if (n++ && now - last > worst) worst = now - last;
            last = now;
        }
    }
    TEST_ASSERT_TRUE(worst <= 25000u);
    bench_metric("R1.10", "largest fan_state gap, main loop jittering 1..12 ms", worst / 1000.0, 25, "<=", "ms");
}

void test_R1_10_top_level_applied_within_one_command_period(void)
{
    bench_init(&b, 0xA1, 0xB1);
    TEST_ASSERT_TRUE(bench_rearm(&b));
    bench_run_cmd(&b, 3000, 0, 500);
    uint32_t worst = 0;
    const uint8_t seq[] = {1, 3, 2, 0, 3, 1, 0, 2};
    for (unsigned k = 0; k < sizeof seq; k++) {
        bench_cmd(&b, 3000, seq[k], CT_FCMD_ENABLE, NULL);
        uint32_t sent = b.now_us, t = 9999;
        for (int ms = 0; ms < 10 && t == 9999; ms++) {
            if (b.ctrl.out.top_pm == (float)DUTY[seq[k]]) t = (b.now_us - sent) / 1000u;
            bench_step_ms(&b);
        }
        if (t > worst) worst = t;
        TEST_ASSERT_TRUE_MESSAGE(t < 10, "top level not applied within one command period");
        bench_run_cmd(&b, 3000, seq[k], 200);
    }
    bench_metric("R1.10", "top level applied after its fan_cmd, worst", worst, 10, "<", "ms");
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_R1_10_fan_state_100_hz_for_ten_minutes);
    RUN_TEST(test_R1_10_fan_state_steady_with_an_irregular_main_loop);
    RUN_TEST(test_R1_10_top_level_applied_within_one_command_period);
    return UNITY_END();
}
