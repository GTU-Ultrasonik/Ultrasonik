/* R1.4 / T1.4: without valid commands, the outputs turn off.
 * (a) fan_cmd stops during a run, 20 times; (b) one frame keeps coming with the same
 * sequence number -> PWM and enable off within 100 ms of the last NEW valid frame.
 * (c) M3 restarts with a new session id and sequence numbers from 0 -> frames accepted
 * again, outputs stay off until re-armed. (d, with the driver board) is a bench test.
 * Also the heartbeat for the hardware watchdog (supports R1.5, a bench test). */
#include <unity.h>

#include "m1_bench.h"
#include "m1_limits.h"

void setUp(void) {}
void tearDown(void) {}

static m1_bench_t b;

static bool outputs_off(void)
{
    return !b.ctrl.out.bottom_enable && !b.ctrl.out.top_enable && b.ctrl.out.bottom_pm == 0.0f &&
           b.ctrl.out.top_pm == 0.0f;
}

/* ms from the last new valid frame until every output is off */
static uint32_t off_after(uint32_t last_valid_us)
{
    for (int ms = 0; ms < 400; ms++) {
        bench_step_ms(&b);
        if (outputs_off()) return (b.now_us - last_valid_us) / 1000u;
    }
    return 9999;
}

void test_R1_4a_command_stream_stops_twenty_times(void)
{
    bench_init(&b, 0xA1, 0xB1);
    uint32_t worst = 0;
    for (int run = 0; run < 20; run++) {
        TEST_ASSERT_TRUE(bench_rearm(&b));
        bench_run_cmd(&b, 3000, 2, 800 + 37 * run);       /* stop at a different moment each time */
        TEST_ASSERT_EQUAL(M1_RUN, b.ctrl.state);
        TEST_ASSERT_TRUE(b.ctrl.out.bottom_pm > 0.0f && b.ctrl.out.top_enable);
        uint32_t last = b.ctrl.last_cmd_us;
        uint32_t t = off_after(last);
        if (t > worst) worst = t;
        TEST_ASSERT_TRUE_MESSAGE(t <= 100, "outputs still on 100 ms after the last valid frame");
        TEST_ASSERT_EQUAL(M1_OFF, b.ctrl.state);
        TEST_ASSERT_EQUAL(M1F_LINK_LOST, b.ctrl.fault);
    }
    bench_metric("R1.4", "outputs off after the last valid fan_cmd, worst of 20 stops", worst, 100, "<=", "ms");
}

void test_R1_4b_repeated_sequence_number_does_not_keep_running(void)
{
    bench_init(&b, 0xA1, 0xB1);
    TEST_ASSERT_TRUE(bench_rearm(&b));
    bench_run_cmd(&b, 3000, 1, 1000);
    uint32_t last = b.ctrl.last_cmd_us, stuck_seq = b.m3_seq;
    uint32_t t = 9999;
    for (int ms = 0; ms < 400; ms++) {
        if (ms % 10 == 0) bench_cmd_seq(&b, b.m3_session, stuck_seq, 3000, 1, CT_FCMD_ENABLE, NULL);
        bench_step_ms(&b);
        if (outputs_off()) { t = (b.now_us - last) / 1000u; break; }
    }
    TEST_ASSERT_TRUE(b.ctrl.n.old_frames > 0);
    TEST_ASSERT_TRUE_MESSAGE(t <= 100, "a stuck frame kept the blowers running");
    bench_metric("R1.4", "outputs off with only a repeated frame arriving", t, 100, "<=", "ms");
}

void test_R1_4c_new_session_accepted_but_outputs_stay_off_until_rearmed(void)
{
    bench_init(&b, 0xA1, 0xB1);
    TEST_ASSERT_TRUE(bench_rearm(&b));
    bench_run_cmd(&b, 3000, 0, 500);
    off_after(b.ctrl.last_cmd_us);                         /* M3 goes silent (it restarts) */
    b.m3_session = 0xC0FFEE;                                /* restarted M3: new session, numbers from 0 */
    b.m3_seq = (uint32_t)-1;
    for (int ms = 0; ms < 1000; ms++) {
        if (ms % 10 == 0) bench_cmd(&b, 3000, 2, CT_FCMD_ENABLE, NULL);
        bench_step_ms(&b);
        TEST_ASSERT_TRUE_MESSAGE(outputs_off(), "blowers started without re-arm after an M3 restart");
    }
    TEST_ASSERT_EQUAL_UINT32(b.m3_seq, b.ctrl.echo_seq);   /* the new numbers are accepted */
    TEST_ASSERT_TRUE(bench_rearm(&b));
    bench_run_cmd(&b, 3000, 2, 300);
    TEST_ASSERT_EQUAL(M1_RUN, b.ctrl.state);
    TEST_ASSERT_TRUE(b.ctrl.out.bottom_pm > 0.0f);
}

void test_R1_4c_new_session_while_running_switches_off(void)
{
    bench_init(&b, 0xA1, 0xB1);
    TEST_ASSERT_TRUE(bench_rearm(&b));
    bench_run_cmd(&b, 3000, 0, 500);
    bench_cmd_seq(&b, 0xBADD, 0, 3000, 0, CT_FCMD_ENABLE, NULL);   /* restart faster than the timeout */
    TEST_ASSERT_TRUE(outputs_off());
    TEST_ASSERT_EQUAL(M1_OFF, b.ctrl.state);
    TEST_ASSERT_EQUAL(M1F_NEW_SESSION, b.ctrl.fault);
}

void test_heartbeat_only_while_valid_commands_arrive(void)
{
    bench_init(&b, 0xA1, 0xB1);
    for (int ms = 0; ms < 300; ms++) bench_step_ms(&b);
    TEST_ASSERT_EQUAL_UINT32(0, b.hb_edges);               /* no commands yet: no heartbeat */
    TEST_ASSERT_TRUE(bench_rearm(&b));
    bench_run_cmd(&b, 3000, 0, 1000);
    TEST_ASSERT_TRUE(b.hb_edges >= 150);                   /* toggles every 5 ms */
    uint32_t last = b.ctrl.last_cmd_us;
    for (int ms = 0; ms < 500; ms++) bench_step_ms(&b);
    uint32_t stopped = (b.hb_last_edge_us - last) / 1000u;
    TEST_ASSERT_TRUE_MESSAGE(stopped <= 100, "heartbeat kept going without commands");
    bench_metric("R1.5", "heartbeat stops after the last valid fan_cmd (S part)", stopped, 100, "<=", "ms");
}

void test_heartbeat_stops_when_the_firmware_hangs(void)
{
    bench_init(&b, 0xA1, 0xB1);
    TEST_ASSERT_TRUE(bench_rearm(&b));
    bench_run_cmd(&b, 3000, 0, 500);
    uint32_t edges = b.hb_edges;
    b.frozen = true;                                        /* control loop stops (test build of T1.5) */
    bench_run_cmd(&b, 3000, 0, 500);                        /* M3 keeps sending */
    TEST_ASSERT_EQUAL_UINT32(edges, b.hb_edges);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_R1_4a_command_stream_stops_twenty_times);
    RUN_TEST(test_R1_4b_repeated_sequence_number_does_not_keep_running);
    RUN_TEST(test_R1_4c_new_session_accepted_but_outputs_stay_off_until_rearmed);
    RUN_TEST(test_R1_4c_new_session_while_running_switches_off);
    RUN_TEST(test_heartbeat_only_while_valid_commands_arrive);
    RUN_TEST(test_heartbeat_stops_when_the_firmware_hangs);
    return UNITY_END();
}
