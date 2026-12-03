/* R1.6 / T1.6: limits are never exceeded, whatever the command.
 * Speeds, gains, ramp rates and power limits far beyond the fixed limits, random for
 * 60 s, plus the bench (direct power) mode. Pass: applied power never above the
 * maximum (or the lower configured limit); the power rate limit is kept on every rise
 * (a lower limit, a stop or a fault cut the power at once). */
#include <math.h>
#include <stdlib.h>
#include <unity.h>

#include "m1_bench.h"
#include "m1_limits.h"

void setUp(void) {}
void tearDown(void) {}

static m1_bench_t b;

static uint32_t rnd(void)
{
    static uint32_t s = 0x9E3779B9u;
    s ^= s << 13; s ^= s >> 17; s ^= s << 5;
    return s;
}

void test_R1_6_random_extreme_commands_never_exceed_limits(void)
{
    bench_init(&b, 0xA1, 0xB1);
    b.sim.gain = 1.3f;                                      /* a strong blower: big errors, big wants */
    float max_pm = 0.0f, max_step = 0.0f, hist[100] = {0};
    float limit = (float)M1_POWER_MAX_PM;
    for (int ms = 0; ms < 60000; ms++) {
        if (ms % 10 == 0) {
            uint32_t r = rnd();
            uint8_t flags = CT_FCMD_ENABLE | ((r & 0x700u) == 0 ? CT_FCMD_REARM : 0) | ((r & 0x3000u) == 0 ? CT_FCMD_BENCH : 0);
            bench_cmd(&b, (uint16_t)(r % 3 == 0 ? 65535u : r & 0xFFFFu), (uint8_t)(r >> 24), flags, NULL);
        }
        if (ms % 997 == 0) {
            uint32_t r = rnd();
            uint16_t pl = (r & 1) ? 65535u : (uint16_t)(r % 1200u);
            bench_config(&b, (uint16_t)(rnd() & 0xFFFFu), (uint16_t)(rnd() & 0xFFFFu), (uint16_t)(rnd() & 0xFFFFu), pl);
            limit = pl < M1_POWER_MAX_PM ? (float)pl : (float)M1_POWER_MAX_PM;
        }
        if (b.ctrl.state != M1_RUN && (rnd() & 7) == 0) bench_rearm(&b);
        bench_step_ms(&b);
        float pm = b.ctrl.out.bottom_pm;
        TEST_ASSERT_TRUE_MESSAGE(pm <= limit + 0.5f && pm <= (float)M1_POWER_MAX_PM, "power above the limit");
        if (pm > max_pm) max_pm = pm;
        /* rises over any 100 ms window; the output moves in steps (every pulse, at least
         * every 10 ms), so one update interval is allowed on top. Falls to a lower limit
         * or to off are immediate. */
        float step = pm - hist[ms % 100];
        if (ms >= 100 && step > max_step) max_step = step;
        hist[ms % 100] = pm;
    }
    TEST_ASSERT_TRUE(b.ctrl.n.cmds > 1000 && b.ctrl.n.configs > 50);
    bench_metric("R1.6", "highest applied power, 60 s of extreme commands", max_pm, M1_POWER_MAX_PM, "<=", "per mille");
    bench_metric("R1.6", "largest power rise in 100 ms (rate limit 4000 per mille/s + one 10 ms update)", max_step,
                 M1_POWER_SLEW_PM_S * 0.110 + 0.5, "<=", "per mille");
    TEST_ASSERT_TRUE(max_step <= M1_POWER_SLEW_PM_S * 0.110f + 0.5f);
}

void test_R1_6_configured_lower_power_limit_is_kept(void)
{
    bench_init(&b, 0xA1, 0xB1);
    bench_config(&b, 1000, 20000, 30000, 500);
    TEST_ASSERT_TRUE(bench_rearm(&b));
    float max_pm = 0.0f;
    for (int ms = 0; ms < 5000; ms++) {
        if (ms % 10 == 0) bench_cmd(&b, 6000, 3, CT_FCMD_ENABLE, NULL);
        bench_step_ms(&b);
        if (b.ctrl.out.bottom_pm > max_pm) max_pm = b.ctrl.out.bottom_pm;
    }
    TEST_ASSERT_TRUE(max_pm <= 500.0f);
    TEST_ASSERT_TRUE(max_pm > 490.0f);                      /* it did push against the limit */
}

void test_R1_6_bench_mode_power_is_limited_too(void)
{
    bench_init(&b, 0xA1, 0xB1);
    TEST_ASSERT_TRUE(bench_rearm(&b));
    float max_pm = 0.0f;
    for (int ms = 0; ms < 2000; ms++) {
        if (ms % 10 == 0) bench_cmd(&b, 65535, 0, CT_FCMD_ENABLE | CT_FCMD_BENCH, NULL);
        bench_step_ms(&b);
        if (b.ctrl.out.bottom_pm > max_pm) max_pm = b.ctrl.out.bottom_pm;
    }
    TEST_ASSERT_FLOAT_WITHIN(0.5f, (float)M1_POWER_MAX_PM, max_pm);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_R1_6_random_extreme_commands_never_exceed_limits);
    RUN_TEST(test_R1_6_configured_lower_power_limit_is_kept);
    RUN_TEST(test_R1_6_bench_mode_power_is_limited_too);
    return UNITY_END();
}
