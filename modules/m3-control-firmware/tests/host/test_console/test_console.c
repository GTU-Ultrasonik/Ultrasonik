/* m3_console's typed commands against the board's own parser, and its status and ack lines. */
#include <string.h>
#include <unity.h>

#include "console_cmd.h"
#include "m3_net.h"

void setUp(void) {}
void tearDown(void) {}

static m3_ctrl_t c;
static m3_net_t net;
static char out[1400], text[512];

/* the typed line, through the board's parser and command handling; the ack line in text */
static void type_line(const char *line, uint32_t id)
{
    char json[512];
    size_t n = console_command(line, 7, 5, id, json, sizeof json);
    TEST_ASSERT_NOT_EQUAL_MESSAGE(0, n, line);
    m3_net_msg_t m;
    m3_net_ack_t a;
    m3_net_parse(json, n, &m);
    TEST_ASSERT_TRUE_MESSAGE(m3_net_apply(&net, &c, &m, 1000, &a), json);
    size_t k = m3_net_format_ack(out, sizeof out, c.session, 1000, &a);
    TEST_ASSERT_NOT_EQUAL(0, k);
    console_ack_line(out, k, text, sizeof text);
}

static void fresh(void)
{
    m3_ctrl_cfg_t cfg;
    m3_ctrl_default_cfg(&cfg);
    m3_ctrl_init(&c, &cfg, 99, 0);
    m3_net_init(&net);
}

void test_R3_10_console_commands_understood_by_the_board(void)
{
    fresh();
    type_line("reset", 1);
    TEST_ASSERT_EQUAL_STRING("  ack #1 reset: REFUSED (no_height)", text);
    type_line("  set   kp 2.25 ", 2);
    TEST_ASSERT_EQUAL_STRING("  ack #2 set: ok (ok) applied=2.25", text);
    TEST_ASSERT_EQUAL_FLOAT(2.25f, c.pid.cfg.kp);
    type_line("set kp 999", 3);
    TEST_ASSERT_EQUAL_STRING("  ack #3 set: REFUSED (out_of_range) applied=2.25", text);
    type_line("set kp abc", 4);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(text, "REFUSED"), text);
    type_line("mode game", 5);
    TEST_ASSERT_TRUE(c.game_mode);
    type_line("start", 6);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(text, "#6 start: REFUSED"), text);
    type_line("stop", 7);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(text, "#7 stop"), text);
}

void test_console_refuses_other_lines(void)
{
    static const char *const bad[] = {"", "   ", "fly", "start now", "mode", "set kp", "set kp 1 2", "set k\"p 1",
                                      "a b c d e", "set kp 1111111111111111111111111111111111111111111"};
    char json[512];
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++)
        TEST_ASSERT_EQUAL_MESSAGE(0, console_command(bad[i], 7, 5, 1, json, sizeof json), bad[i]);
    TEST_ASSERT_EQUAL(0, console_command("start", 7, 5, 1, json, 10)); /* does not fit */
}

void test_R3_11_console_status_line_shows_the_m1_fault_and_the_game(void)
{
    fresh();
    ct_fan_state_t fs = {0, 0, 0, M1_FAULT, 2, 0};
    m3_ctrl_on_fan_state(&c, 5, 1, &fs, 10);
    m3_net_status_t st;
    m3_net_status_fill(&net, &c, &st);
    size_t n = m3_net_format_status(out, sizeof out, c.session, 20, &st);
    console_status_line(out, n, 30, text, sizeof text);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(text, "fault  fault=power_up"), text);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(text, "mode=hold"), text);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(text, "m1=3 m1_fault=2"), text);
    TEST_ASSERT_NULL_MESSAGE(strstr(text, "game phase"), text);

    type_line("mode game", 1);
    ct_game_out_t g = {3, 1, CT_GAME_PHASE_PLAYING, 12, 487};
    TEST_ASSERT_EQUAL(GAME_APPLIED, m3_command_game_out(&c, 9, 1, &g, 20));
    m3_net_status_fill(&net, &c, &st);
    n = m3_net_format_status(out, sizeof out, c.session, 30, &st);
    console_status_line(out, n, 30, text, sizeof text);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(text, "game phase=2 zone=3 score=12 | 30/s"), text);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_R3_10_console_commands_understood_by_the_board);
    RUN_TEST(test_console_refuses_other_lines);
    RUN_TEST(test_R3_11_console_status_line_shows_the_m1_fault_and_the_game);
    return UNITY_END();
}
