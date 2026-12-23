/* R1.8 / T1.8: a blower fault is detected, reported and latched; the board starts safely.
 * (a) switched on with no speed signal (blower stalled; board without blower) -> fault
 *     500 ms after switching on; (b) speed signal removed while running -> fault within
 *     300 ms; (c) valid commands again -> output stays off until re-armed; (d) power-up
 *     and reset -> outputs off. (e) start-up time on a real blower is a bench test. */
#include <unity.h>

#include "m1_bench.h"
#include "m1_limits.h"

void setUp(void) {}
void tearDown(void) {}

static m1_bench_t b;

static uint32_t enable_until_fault(uint32_t max_ms)
{
    uint32_t t0 = 0;
    for (uint32_t ms = 0; ms < max_ms; ms++) {
        if (ms % 10 == 0) bench_cmd(&b, 3000, 0, CT_FCMD_ENABLE, NULL);
        bench_step_ms(&b);
        if (!t0 && b.ctrl.switched_on) t0 = b.ctrl.on_since_us;
        if (b.ctrl.state == M1_FAULT) return (b.now_us - t0) / 1000u;
    }
    return 9999;
}

static void check_start_fault(bool stalled, const char *what)
{
    bench_init(&b, 0xA1, 0xB1);
    b.sim.stalled = stalled;
    b.sim.no_signal = !stalled;
    TEST_ASSERT_TRUE(bench_rearm(&b));
    uint32_t t = enable_until_fault(2000);
    TEST_ASSERT_EQUAL(M1F_NO_SPEED_AT_START, b.ctrl.fault);
    TEST_ASSERT_TRUE_MESSAGE(t >= 500 && t <= 502, "fault not 500 ms after switching on");
    TEST_ASSERT_TRUE(b.ctrl.out.bottom_pm == 0.0f && !b.ctrl.out.bottom_enable);
    for (int ms = 0; ms < 11; ms++) bench_step_ms(&b);      /* next fan_state frame */
    TEST_ASSERT_EQUAL(M1_FAULT, b.fs.state);                 /* reported in fan_state */
    TEST_ASSERT_EQUAL(M1F_NO_SPEED_AT_START, b.fs.fault_code);
    bench_metric("R1.8", what, t, 501, "<=", "ms after switching on");
}

void test_R1_8a_no_speed_signal_at_start_stalled_blower(void)
{
    check_start_fault(true, "fault, switched on with a stalled blower");
}

void test_R1_8a_no_speed_signal_at_start_board_without_blower(void)
{
    check_start_fault(false, "fault, switched on without a speed signal");
}

void test_R1_8b_signal_lost_while_running(void)
{
    bench_init(&b, 0xA1, 0xB1);
    TEST_ASSERT_TRUE(bench_rearm(&b));
    bench_run_cmd(&b, 3000, 0, 2000);
    TEST_ASSERT_EQUAL(M1_RUN, b.ctrl.state);
    b.sim.no_signal = true;
    uint32_t cut = b.now_us, t = 9999;
    for (int ms = 0; ms < 1000; ms++) {
        if (ms % 10 == 0) bench_cmd(&b, 3000, 0, CT_FCMD_ENABLE, NULL);
        bench_step_ms(&b);
        if (b.ctrl.state == M1_FAULT) { t = (b.now_us - cut) / 1000u; break; }
    }
    TEST_ASSERT_EQUAL(M1F_SPEED_LOST, b.ctrl.fault);
    TEST_ASSERT_TRUE_MESSAGE(t <= 300, "speed loss not detected within 300 ms");
    bench_metric("R1.8", "fault after the speed signal is cut while running", t, 300, "<=", "ms");
}

void test_R1_8b_cut_signal_does_not_push_power_up(void)
{
    bench_init(&b, 0xA1, 0xB1);
    TEST_ASSERT_TRUE(bench_rearm(&b));
    bench_run_cmd(&b, 3000, 0, 2000);
    float before = b.ctrl.out.bottom_pm, highest = before;
    b.sim.no_signal = true;
    for (int ms = 0; ms < 400 && b.ctrl.state == M1_RUN; ms++) {
        if (ms % 10 == 0) bench_cmd(&b, 3000, 0, CT_FCMD_ENABLE, NULL);
        bench_step_ms(&b);
        if (b.ctrl.out.bottom_pm > highest) highest = b.ctrl.out.bottom_pm;
    }
    bench_metric("R1.8", "power rise while the speed signal is cut, before the fault", highest - before, 10, "<=",
                 "per mille");
    TEST_ASSERT_TRUE_MESSAGE(highest - before <= 10.0f, "the loop pushed power up on a cut speed wire");
}

void test_R1_8c_latched_until_rearmed(void)
{
    bench_init(&b, 0xA1, 0xB1);
    b.sim.no_signal = true;
    TEST_ASSERT_TRUE(bench_rearm(&b));
    enable_until_fault(2000);
    TEST_ASSERT_EQUAL(M1_FAULT, b.ctrl.state);
    b.sim.no_signal = false;                                   /* cause repaired ... */
    for (int ms = 0; ms < 1000; ms++) {                       /* ... valid enabling commands return */
        if (ms % 10 == 0) bench_cmd(&b, 3000, 2, CT_FCMD_ENABLE, NULL);
        bench_step_ms(&b);
        TEST_ASSERT_TRUE_MESSAGE(!b.ctrl.out.bottom_enable && !b.ctrl.out.top_enable, "restarted without re-arm");
    }
    TEST_ASSERT_TRUE(bench_rearm(&b));
    TEST_ASSERT_EQUAL(M1F_NONE, b.ctrl.fault);
    bench_run_cmd(&b, 3000, 0, 1000);
    TEST_ASSERT_EQUAL(M1_RUN, b.ctrl.state);
    TEST_ASSERT_FLOAT_WITHIN(150.0f, 3000.0f, b.ctrl.rpm_meas);
}

void test_R1_8c_rearm_and_enable_in_one_frame_waits_for_a_later_enable(void)
{
    bench_init(&b, 0xA1, 0xB1);
    bench_cmd(&b, 3000, 0, CT_FCMD_REARM | CT_FCMD_ENABLE, NULL);
    bench_step_ms(&b);
    TEST_ASSERT_EQUAL(M1_ARMED, b.ctrl.state);
    TEST_ASSERT_FALSE(b.ctrl.out.bottom_enable);
}

void test_R1_8d_power_up_and_reset_outputs_off(void)
{
    for (int k = 0; k < 2; k++) {                              /* power-up, then a reset in the middle of a run */
        bench_init(&b, 0xA1 + k, 0xB1);
        TEST_ASSERT_EQUAL(M1_OFF, b.ctrl.state);
        for (int ms = 0; ms < 500; ms++) {
            if (ms % 10 == 0) bench_cmd(&b, 3000, 3, CT_FCMD_ENABLE, NULL);   /* enable without re-arm */
            bench_step_ms(&b);
            TEST_ASSERT_TRUE(!b.ctrl.out.bottom_enable && !b.ctrl.out.top_enable && b.ctrl.out.bottom_pm == 0.0f);
        }
    }
}

/* The tach ISR can stamp a pulse a few microseconds after the control task read its clock.
 * That must never look like "300 ms without a pulse" (found in review of PR #45). */
void test_R1_8g_pulse_stamped_after_the_tick_time_is_not_a_fault(void)
{
    bench_init(&b, 0xA1, 0xB1);
    TEST_ASSERT_TRUE(bench_rearm(&b));
    bench_run_cmd(&b, 3000, 0, 2000);
    TEST_ASSERT_EQUAL(M1_RUN, b.ctrl.state);
    for (int i = 0; i < 200; i++) {
        if (i % 10 == 0) bench_cmd(&b, 3000, 0, CT_FCMD_ENABLE, NULL);
        uint32_t t = b.now_us + 1000u;
        m1_ctrl_on_pulse(&b.ctrl, t + 40u);                 /* ISR pulse lands after the clock read */
        m1_ctrl_tick(&b.ctrl, t);
        TEST_ASSERT_EQUAL(M1_RUN, b.ctrl.state);
        TEST_ASSERT_EQUAL(M1F_NONE, b.ctrl.fault);
        bench_step_ms(&b);
    }
}

/* fault_code on the wire: the numbers of contract 1.2.0. M3 passes them on unchanged (status.m1_fault_code),
 * so a different number here shows the operator the wrong fault. */
void test_R1_8h_fault_codes_are_the_contract_numbers(void)
{
    TEST_ASSERT_EQUAL(0, M1F_NONE);
    TEST_ASSERT_EQUAL(1, M1F_LINK_LOST);
    TEST_ASSERT_EQUAL(2, M1F_NO_SPEED_AT_START);
    TEST_ASSERT_EQUAL(3, M1F_SPEED_LOST);
    TEST_ASSERT_EQUAL(4, M1F_ESTOP);
    TEST_ASSERT_EQUAL(5, M1F_POWER_UP);
    TEST_ASSERT_EQUAL(6, M1F_INTERNAL);
    TEST_ASSERT_EQUAL(7, M1F_NEW_SESSION);

    bench_init(&b, 0xA1, 0xB1);
    for (int ms = 0; ms < 30; ms++) bench_step_ms(&b);
    TEST_ASSERT_EQUAL(M1_OFF, b.fs.state);
    TEST_ASSERT_EQUAL(5, b.fs.fault_code);                     /* after power-up, until the first re-arm */
    TEST_ASSERT_TRUE(bench_rearm(&b));
    bench_run_cmd(&b, 3000, 0, 1000);
    TEST_ASSERT_EQUAL(M1_RUN, b.fs.state);
    TEST_ASSERT_EQUAL(0, b.fs.fault_code);
    for (int ms = 0; ms < 150; ms++) bench_step_ms(&b);        /* M3 goes silent */
    TEST_ASSERT_EQUAL(M1_OFF, b.fs.state);
    TEST_ASSERT_EQUAL(1, b.fs.fault_code);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_R1_8g_pulse_stamped_after_the_tick_time_is_not_a_fault);
    RUN_TEST(test_R1_8a_no_speed_signal_at_start_stalled_blower);
    RUN_TEST(test_R1_8a_no_speed_signal_at_start_board_without_blower);
    RUN_TEST(test_R1_8b_signal_lost_while_running);
    RUN_TEST(test_R1_8b_cut_signal_does_not_push_power_up);
    RUN_TEST(test_R1_8c_latched_until_rearmed);
    RUN_TEST(test_R1_8c_rearm_and_enable_in_one_frame_waits_for_a_later_enable);
    RUN_TEST(test_R1_8d_power_up_and_reset_outputs_off);
    RUN_TEST(test_R1_8h_fault_codes_are_the_contract_numbers);
    return UNITY_END();
}
