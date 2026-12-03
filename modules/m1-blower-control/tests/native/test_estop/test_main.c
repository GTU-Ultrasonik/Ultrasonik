/* R1.9 / T1.9: E-stop is reported and blocks restart.
 * Toggle the E-stop input -> state in fan_state within 20 ms; no restart until it is
 * released, re-armed by M3 and enabled again. (The supply itself is cut in hardware.) */
#include <unity.h>

#include "m1_bench.h"
#include "m1_limits.h"

void setUp(void) {}
void tearDown(void) {}

static m1_bench_t b;

void test_R1_9_estop_reported_and_blocks_restart(void)
{
    bench_init(&b, 0xA1, 0xB1);
    TEST_ASSERT_TRUE(bench_rearm(&b));
    bench_run_cmd(&b, 3000, 2, 1000);
    uint32_t worst = 0;
    for (int k = 0; k < 10; k++) {
        bench_run_cmd(&b, 3000, 2, 3 + k * 7);              /* press at a different phase of fan_state */
        uint32_t pressed = b.now_us;
        m1_ctrl_set_estop(&b.ctrl, true, b.now_us);
        TEST_ASSERT_TRUE(!b.ctrl.out.bottom_enable && !b.ctrl.out.top_enable);   /* outputs off at once */
        uint32_t t = 9999;
        for (int ms = 0; ms < 100; ms++) {
            if (ms % 10 == 0) bench_cmd(&b, 3000, 2, CT_FCMD_ENABLE | CT_FCMD_REARM, NULL);  /* M3 insists */
            bench_step_ms(&b);
            if (t == 9999 && b.fs.state == M1_ESTOP && b.fs_last_us > pressed) t = (b.fs_last_us - pressed) / 1000u;
            TEST_ASSERT_FALSE(b.ctrl.out.bottom_enable);
        }
        if (t > worst) worst = t;
        TEST_ASSERT_TRUE_MESSAGE(t <= 20, "E-stop not in fan_state within 20 ms");
        TEST_ASSERT_EQUAL(M1F_ESTOP, b.fs.fault_code);
        /* released: still off, also with enabling commands, until re-armed */
        m1_ctrl_set_estop(&b.ctrl, false, b.now_us);
        bench_run_cmd(&b, 3000, 2, 300);
        TEST_ASSERT_EQUAL(M1_OFF, b.ctrl.state);
        TEST_ASSERT_FALSE(b.ctrl.out.bottom_enable);
        TEST_ASSERT_TRUE(bench_rearm(&b));
        bench_run_cmd(&b, 3000, 2, 500);
        TEST_ASSERT_EQUAL(M1_RUN, b.ctrl.state);
    }
    bench_metric("R1.9", "E-stop in fan_state after pressing, worst of 10", worst, 20, "<=", "ms");
}

void test_R1_9_estop_held_at_power_up(void)
{
    bench_init(&b, 0xA1, 0xB1);
    m1_ctrl_set_estop(&b.ctrl, true, b.now_us);
    for (int ms = 0; ms < 200; ms++) {
        if (ms % 10 == 0) bench_cmd(&b, 3000, 0, ms % 20 ? CT_FCMD_ENABLE : CT_FCMD_REARM, NULL);
        bench_step_ms(&b);
    }
    TEST_ASSERT_EQUAL(M1_ESTOP, b.ctrl.state);
    TEST_ASSERT_FALSE(b.ctrl.out.bottom_enable);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_R1_9_estop_reported_and_blocks_restart);
    RUN_TEST(test_R1_9_estop_held_at_power_up);
    return UNITY_END();
}
