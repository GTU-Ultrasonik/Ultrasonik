/* M1_ESC build: the brushless motor behind an ESC has no speed signal. The command is a throttle, and every safety
 * rule of the blower still holds (R1.4 link loss, R1.6 limits, R1.8 safe start, R1.9 E-stop). */
#include <math.h>
#include <unity.h>

#include "m1_bench.h"
#include "m1_dither.h"
#include "m1_limits.h"

void setUp(void) {}
void tearDown(void) {}

static m1_bench_t b;

/* time passes without the simulated blower: no speed pulse ever arrives. cmd < 0: M3 is silent */
static void run(int cmd, int ms)
{
    for (int k = 0; k < ms; k++) {
        if (cmd >= 0 && k % 10 == 0) bench_cmd(&b, (uint16_t)cmd, 0, CT_FCMD_ENABLE, NULL);
        b.now_us += 1000u;
        m1_ctrl_tick(&b.ctrl, b.now_us);
    }
}

static void start(void)
{
    bench_init(&b, 0xA1, 0xB1);
    b.ctrl.esc = true;
    TEST_ASSERT_TRUE(bench_rearm(&b));
}

static float power(void) { return b.ctrl.out.bottom_enable ? b.ctrl.out.bottom_pm : 0.0f; }

void test_command_is_a_throttle_and_no_speed_fault(void)
{
    start();
    run(1656, 6000);
    TEST_ASSERT_EQUAL(M1_RUN, b.ctrl.state);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, 276.0f, power()); /* 1000 us + 276 x 0.3 = 1082.8 us */
    TEST_ASSERT_FLOAT_WITHIN(0.5f, 1656.0f, b.ctrl.rpm_meas);
    run(1657, 50); /* one unit is 0.05 us */
    TEST_ASSERT_FLOAT_WITHIN(0.002f, 0.05f, power() * 0.3f - 82.8f);
}

void test_R1_6_limits_hold(void)
{
    start();
    run(60000, 1000);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, (float)M1_POWER_MAX_PM, power());
    run(700, 1000); /* below 800 the motor is off */
    TEST_ASSERT_EQUAL_FLOAT(0.0f, power());
}

void test_R1_4_silent_m3_switches_off_and_stays_off(void)
{
    start();
    run(1656, 500);
    run(-1, 80);
    TEST_ASSERT_TRUE(power() > 0.0f);
    run(-1, 20);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, power());
    run(1656, 200);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, power()); /* only after a re-arm */
}

void test_R1_8_no_start_without_rearm(void)
{
    bench_init(&b, 0xA1, 0xB1);
    b.ctrl.esc = true;
    run(1656, 200);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, power());
}

void test_R1_9_estop(void)
{
    start();
    run(1656, 500);
    m1_ctrl_set_estop(&b.ctrl, true, b.now_us);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, power());
}

/* The ESC reads steps of 3 us; over eight pulses their average follows the command. */
void test_dither_gives_the_steps_between(void)
{
    for (float want = 1080.0f; want < 1086.0f; want += 0.1f) {
        float sum = 0.0f;
        for (uint32_t p = 0; p < 8; p++) sum += (floorf((want + m1_dither_us(p)) / 3.28f) + 0.5f) * 3.28f;
        TEST_ASSERT_FLOAT_WITHIN(0.25f, want, sum / 8.0f); /* without it: up to 1.64 */
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_command_is_a_throttle_and_no_speed_fault);
    RUN_TEST(test_R1_6_limits_hold);
    RUN_TEST(test_R1_4_silent_m3_switches_off_and_stays_off);
    RUN_TEST(test_R1_8_no_start_without_rearm);
    RUN_TEST(test_R1_9_estop);
    RUN_TEST(test_dither_gives_the_steps_between);
    return UNITY_END();
}
