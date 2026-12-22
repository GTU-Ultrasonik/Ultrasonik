/*
 * R3.10: commands are checked, safety limits cannot be changed, game messages
 * act only in game mode. T3.10: out-of-range values, safety limits, game_out
 * outside game mode -> refused with a reason, or ignored. A refused command
 * must leave every setting exactly as it was.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unity.h>

#include "m3_command.h"

static m3_ctrl_t C;
static uint32_t req;

void setUp(void)
{
    m3_ctrl_cfg_t cfg;
    m3_ctrl_default_cfg(&cfg);
    m3_ctrl_init(&C, &cfg, 1, 0);
    req = 100;
}
void tearDown(void) {}

static const char *ALL[] = {"kp", "ki", "kd", "hover_rpm", "target_mm", "rate_rpm_s", "n_min_rpm",
                            "n_max_rpm", "obstacle_speed", "height_timeout_ms", "fan_state_timeout_ms",
                            "abs_max_rpm", "max_power_pm", "launch_push_ms"};
#define N_ALL (sizeof(ALL) / sizeof(ALL[0]))

typedef struct
{
    float v[N_ALL];
} snap_t;
static snap_t snap(void)
{
    snap_t s;
    for (unsigned i = 0; i < N_ALL; i++)
        TEST_ASSERT_TRUE_MESSAGE(m3_param_get(&C, ALL[i], &s.v[i]), ALL[i]);
    return s;
}
static void assert_unchanged(const snap_t *a, const char *what)
{
    snap_t b = snap();
    for (unsigned i = 0; i < N_ALL; i++)
        if (!(a->v[i] == b.v[i] || (isnan(a->v[i]) && isnan(b.v[i]))))
            TEST_FAIL_MESSAGE(what);
}

static m3_ack_t set(const char *p, float v, uint32_t now)
{
    m3_command_t c = {CMDK_SET, ++req, 0, p, v};
    return m3_command_apply(&C, &c, now);
}
static m3_ack_t cmd(m3_cmd_kind_t k, int mode)
{
    m3_command_t c = {k, ++req, mode, 0, 0};
    return m3_command_apply(&C, &c, 0);
}

/* ---------- parameter checks ---------- */

void test_R3_10_valid_change_applied_and_acked(void)
{
    m3_ack_t a = set("kp", 5.0f, 0);
    TEST_ASSERT_TRUE(a.ok);
    TEST_ASSERT_EQUAL_STRING("ok", a.reason);
    TEST_ASSERT_EQUAL_UINT32(req, a.request_id);
    TEST_ASSERT_EQUAL_FLOAT(5.0f, a.applied);
    TEST_ASSERT_EQUAL_FLOAT(5.0f, C.pid.cfg.kp);
    a = set("hover_rpm", 3200.0f, 0);
    TEST_ASSERT_TRUE(a.ok);
    TEST_ASSERT_EQUAL_FLOAT(3200.0f, C.cfg.hover_rpm);
}

void test_R3_10_out_of_range_refused_with_reason_nothing_changes(void)
{
    const char *w[] = {"kp", "ki", "kd", "hover_rpm", "target_mm", "rate_rpm_s", "n_min_rpm", "n_max_rpm",
                       "obstacle_speed"};
    for (unsigned i = 0; i < sizeof(w) / sizeof(w[0]); i++)
    {
        const m3_param_def_t *d = m3_param_find(w[i]);
        TEST_ASSERT_NOT_NULL(d);
        const float bad[] = {d->min - 1.0f, d->max + 1.0f, -1e9f, 1e9f};
        for (unsigned k = 0; k < 4; k++)
        {
            snap_t s = snap();
            m3_ack_t a = set(w[i], bad[k], 0);
            TEST_ASSERT_FALSE_MESSAGE(a.ok, w[i]);
            TEST_ASSERT_EQUAL_STRING_MESSAGE("out_of_range", a.reason, w[i]);
            float now_v;
            m3_param_get(&C, w[i], &now_v);
            TEST_ASSERT_EQUAL_FLOAT(now_v, a.applied); /* ack reports the value still in use */
            assert_unchanged(&s, w[i]);
        }
    }
}

void test_R3_10_not_a_number_refused(void)
{
    snap_t s = snap();
    TEST_ASSERT_EQUAL_STRING("not_a_number", set("kp", NAN, 0).reason);
    TEST_ASSERT_EQUAL_STRING("not_a_number", set("hover_rpm", INFINITY, 0).reason);
    TEST_ASSERT_EQUAL_STRING("not_a_number", set("target_mm", -INFINITY, 0).reason);
    assert_unchanged(&s, "nan");
}

void test_R3_10_safety_limits_cannot_be_changed(void)
{
    const char *ro[] = {"height_timeout_ms", "fan_state_timeout_ms", "abs_max_rpm", "max_power_pm",
                        "launch_push_ms"};
    for (unsigned i = 0; i < sizeof(ro) / sizeof(ro[0]); i++)
    {
        float v;
        TEST_ASSERT_TRUE(m3_param_get(&C, ro[i], &v)); /* readable */
        const float tries[] = {v, v * 2.0f, 0.0f, 1e6f, NAN};
        for (unsigned k = 0; k < 5; k++)
        {
            snap_t s = snap();
            m3_ack_t a = set(ro[i], tries[k], 0);
            TEST_ASSERT_FALSE_MESSAGE(a.ok, ro[i]);
            TEST_ASSERT_EQUAL_STRING_MESSAGE("read_only", a.reason, ro[i]);
            assert_unchanged(&s, ro[i]);
        }
    }
    /* the fixed values the rest of the firmware relies on */
    float v;
    m3_param_get(&C, "height_timeout_ms", &v);
    TEST_ASSERT_EQUAL_FLOAT(200.0f, v);
}

void test_R3_10_unknown_parameter_or_command_refused(void)
{
    snap_t s = snap();
    TEST_ASSERT_EQUAL_STRING("unknown_param", set("kP", 1.0f, 0).reason);
    TEST_ASSERT_EQUAL_STRING("unknown_param", set("", 1.0f, 0).reason);
    TEST_ASSERT_EQUAL_STRING("unknown_param", set(0, 1.0f, 0).reason);
    m3_command_t c = {(m3_cmd_kind_t)99, ++req, 0, 0, 0};
    m3_ack_t a = m3_command_apply(&C, &c, 0);
    TEST_ASSERT_FALSE(a.ok);
    TEST_ASSERT_EQUAL_STRING("unknown_command", a.reason);
    assert_unchanged(&s, "unknown");
}

void test_R3_10_inconsistent_limits_refused(void)
{
    snap_t s = snap(); /* defaults: n 800..5800, hover 3000 */
    TEST_ASSERT_EQUAL_FLOAT(5800.0f, C.pid.cfg.n_max);
    TEST_ASSERT_EQUAL_STRING("conflict", set("n_max_rpm", 2500.0f, 0).reason); /* below hover */
    TEST_ASSERT_EQUAL_STRING("conflict", set("n_min_rpm", 3000.0f, 0).reason); /* = hover */
    TEST_ASSERT_EQUAL_STRING("conflict", set("hover_rpm", 5900.0f, 0).reason); /* above n_max */
    assert_unchanged(&s, "conflict");
    TEST_ASSERT_TRUE(set("n_max_rpm", 5950.0f, 0).ok);
    TEST_ASSERT_TRUE(set("hover_rpm", 5900.0f, 0).ok);
}

/* CR-M1-03: M1 counts < 800 rpm as off, so n_min starts at 800 and cannot go lower. */
void test_CR_M1_03_n_min_is_800_and_lower_refused(void)
{
    float v;
    TEST_ASSERT_TRUE(m3_param_get(&C, "n_min_rpm", &v));
    TEST_ASSERT_EQUAL_FLOAT(800.0f, v);
    snap_t s = snap();
    m3_ack_t a = set("n_min_rpm", 799.0f, 0);
    TEST_ASSERT_FALSE(a.ok);
    TEST_ASSERT_EQUAL_STRING("out_of_range", a.reason);
    TEST_ASSERT_EQUAL_FLOAT(800.0f, a.applied);
    TEST_ASSERT_EQUAL_STRING("out_of_range", set("n_min_rpm", 0.0f, 0).reason);
    assert_unchanged(&s, "n_min below 800");
    a = set("n_min_rpm", 900.0f, 0);
    TEST_ASSERT_TRUE(a.ok);
    TEST_ASSERT_EQUAL_FLOAT(900.0f, C.pid.cfg.n_min);
}

void test_R3_10_target_outside_usable_range_refused(void)
{
    snap_t s = snap();
    TEST_ASSERT_EQUAL_STRING("out_of_range", set("target_mm", C.cfg.range_lo_mm - 1.0f, 0).reason);
    TEST_ASSERT_EQUAL_STRING("out_of_range", set("target_mm", C.cfg.range_hi_mm + 1.0f, 0).reason);
    assert_unchanged(&s, "range");
    TEST_ASSERT_TRUE(set("target_mm", 400.0f, 0).ok);
    TEST_ASSERT_EQUAL_FLOAT(400.0f, C.tbuf.out.target_mm);
}

void test_R3_10_twenty_bad_commands_change_nothing(void)
{
    struct
    {
        const char *p;
        float v;
    } bad[20] = {
        {"kp", -0.1f}, {"kp", 201}, {"ki", -5}, {"ki", 1e4f}, {"kd", 51}, {"kd", NAN}, {"hover_rpm", 0}, {"hover_rpm", 9000}, {"target_mm", 0}, {"target_mm", 2000}, {"rate_rpm_s", 0}, {"rate_rpm_s", 1e6f}, {"n_min_rpm", -1}, {"n_max_rpm", 7000}, {"n_max_rpm", 900}, {"obstacle_speed", 0}, {"obstacle_speed", 11}, {"abs_max_rpm", 9000}, {"max_power_pm", 1000}, {"height_timeout_ms", 5000}};
    snap_t s = snap();
    for (int i = 0; i < 20; i++)
    {
        m3_ack_t a = set(bad[i].p, bad[i].v, 0);
        TEST_ASSERT_FALSE_MESSAGE(a.ok, bad[i].p);
        TEST_ASSERT_TRUE(a.reason && a.reason[0] && strcmp(a.reason, "ok") != 0);
    }
    assert_unchanged(&s, "bad batch");
}

/* ---------- state commands carry the reason ---------- */

void test_R3_10_refused_start_has_reason(void)
{
    m3_ack_t a = cmd(CMDK_START, 0); /* power-up state is Fault */
    TEST_ASSERT_FALSE(a.ok);
    TEST_ASSERT_EQUAL_STRING("wrong_state", a.reason);
    TEST_ASSERT_EQUAL(ST_FAULT, C.fsm.state);
}

void test_R3_10_mode_change_refused_while_flying(void)
{
    TEST_ASSERT_TRUE(cmd(CMDK_MODE, MODE_GAME).ok); /* allowed in Fault / Idle */
    TEST_ASSERT_TRUE(C.game_mode);
    TEST_ASSERT_TRUE(cmd(CMDK_MODE, MODE_HOLD).ok);
    C.fsm.state = ST_RUN;
    m3_ack_t a = cmd(CMDK_MODE, MODE_GAME);
    TEST_ASSERT_FALSE(a.ok);
    TEST_ASSERT_EQUAL_STRING("wrong_state", a.reason);
    TEST_ASSERT_FALSE(C.game_mode);
    C.fsm.state = ST_IDLE;
    TEST_ASSERT_EQUAL_STRING("out_of_range", cmd(CMDK_MODE, 7).reason);
    TEST_ASSERT_EQUAL_STRING("out_of_range", cmd(CMDK_MODE, -1).reason);
}

/* ---------- game messages only in game mode ---------- */

void test_R3_10_game_out_outside_game_mode_ignored(void)
{
    TEST_ASSERT_TRUE(set("target_mm", 400.0f, 0).ok);
    C.fsm.state = ST_RUN;
    ct_game_out_t g = {5, 1, CT_GAME_PHASE_PLAYING, 55, 1000}; /* top zone, knob at full */
    TEST_ASSERT_EQUAL(GAME_IGNORED_NOT_GAME, m3_command_game_out(&C, 9, 1, &g, 0));
    TEST_ASSERT_EQUAL(ST_RUN, C.fsm.state);
    TEST_ASSERT_EQUAL_FLOAT(400.0f, C.tbuf.out.target_mm); /* target unchanged */
    TEST_ASSERT_EQUAL_UINT16(0, C.game_score);
    TEST_ASSERT_EQUAL_UINT16(0, C.game_knob_pm);
    TEST_ASSERT_EQUAL_UINT32(1, C.n_game_ignored);
}

void test_R3_10_game_out_in_game_mode_is_stored_and_moves_nothing(void)
{
    TEST_ASSERT_TRUE(set("target_mm", 400.0f, 0).ok);
    TEST_ASSERT_TRUE(cmd(CMDK_MODE, MODE_GAME).ok);
    C.fsm.state = ST_RUN;
    ct_game_out_t g = {3, 1, CT_GAME_PHASE_PLAYING, 10, 487};
    TEST_ASSERT_EQUAL(GAME_APPLIED, m3_command_game_out(&C, 9, 1, &g, 0));
    TEST_ASSERT_EQUAL_UINT8(3, C.game_zone);
    TEST_ASSERT_TRUE(C.game_in_zone);
    TEST_ASSERT_EQUAL_UINT8(CT_GAME_PHASE_PLAYING, C.game_phase);
    TEST_ASSERT_EQUAL_UINT16(10, C.game_score);
    TEST_ASSERT_EQUAL_UINT16(487, C.game_knob_pm);
    /* the old obstacle game moved the target and stopped on a hit: neither is left */
    TEST_ASSERT_EQUAL_FLOAT(400.0f, C.tbuf.out.target_mm);
    TEST_ASSERT_EQUAL(ST_RUN, C.fsm.state);

    g.zone = 0;
    g.in_zone = 0;
    g.phase = CT_GAME_PHASE_OVER;
    g.knob_pm = 0;
    TEST_ASSERT_EQUAL(GAME_APPLIED, m3_command_game_out(&C, 9, 2, &g, 0));
    TEST_ASSERT_EQUAL(ST_RUN, C.fsm.state); /* game over is not a Stop either */
    TEST_ASSERT_FALSE(C.game_in_zone);
    TEST_ASSERT_EQUAL_UINT16(0, C.game_knob_pm);

    g.knob_pm = 900;
    TEST_ASSERT_EQUAL(GAME_OLD, m3_command_game_out(&C, 9, 2, &g, 0)); /* repeated sequence */
    TEST_ASSERT_EQUAL_UINT16(0, C.game_knob_pm);
    C.fsm.state = ST_IDLE;

    /* operator target and M4 targets are not the source in game mode */
    TEST_ASSERT_EQUAL_STRING("wrong_mode", set("target_mm", 400.0f, 0).reason);
    m3_tpoint_t p[2] = {{0, 300, 0, 0}, {200, 300, 0, 0}};
    TEST_ASSERT_EQUAL(TB_IGNORED, m3_ctrl_on_target_points(&C, 5, 0, p, 2, 0));

}

void test_CR_M3_02_knob_to_rpm(void)
{
    /* contract Section 8: 0 -> 0, otherwise 800 + knob x (n_max - 800) / 1000 */
    TEST_ASSERT_EQUAL_FLOAT(0.0f, m3_game_knob_rpm(&C, 0));
    TEST_ASSERT_EQUAL_FLOAT(805.0f, m3_game_knob_rpm(&C, 1));
    TEST_ASSERT_EQUAL_FLOAT(3300.0f, m3_game_knob_rpm(&C, 500));
    TEST_ASSERT_EQUAL_FLOAT(5800.0f, m3_game_knob_rpm(&C, 1000));
    TEST_ASSERT_TRUE(set("n_max_rpm", 4000.0f, 0).ok);
    TEST_ASSERT_EQUAL_FLOAT(2400.0f, m3_game_knob_rpm(&C, 500));
    TEST_ASSERT_EQUAL_FLOAT(4000.0f, m3_game_knob_rpm(&C, 1000));
    TEST_ASSERT_TRUE(set("n_min_rpm", 1500.0f, 0).ok); /* the usual limits still apply */
    TEST_ASSERT_EQUAL_FLOAT(1500.0f, m3_game_knob_rpm(&C, 1));
}

void test_CR_M3_02_mode_change_forgets_the_old_game(void)
{
    TEST_ASSERT_TRUE(cmd(CMDK_MODE, MODE_GAME).ok);
    ct_game_out_t g = {4, 1, CT_GAME_PHASE_PLAYING, 9, 700};
    TEST_ASSERT_EQUAL(GAME_APPLIED, m3_command_game_out(&C, 9, 1, &g, 50));
    TEST_ASSERT_TRUE(C.have_game);
    TEST_ASSERT_EQUAL_UINT32(50, C.game_rx_ms);
    TEST_ASSERT_TRUE(cmd(CMDK_MODE, MODE_GAME).ok);
    TEST_ASSERT_FALSE(C.have_game);
    TEST_ASSERT_EQUAL_UINT16(0, C.game_knob_pm);
    TEST_ASSERT_EQUAL_UINT8(0, C.game_zone);
    TEST_ASSERT_FALSE(C.game_in_zone);
    TEST_ASSERT_EQUAL_UINT16(0, C.game_score);
}

void test_game_in_valid_height(void)
{
    C.game_height_valid = true;
    C.h_used_mm = 520.0f;

    C.hgate.ever_real = true;
    C.hgate.last_real_ms = 100;

    C.game_mode = true;
    C.fsm.state = ST_RUN;
    C.obstacle_speed = 5;

    ct_game_in_t out;
    m3_build_game_in(&C, 110, &out);

    TEST_ASSERT_EQUAL_INT16(520, out.ball_mm);
    TEST_ASSERT_EQUAL_INT16(
        (int16_t)C.cfg.range_lo_mm,
        out.range_lo_mm);
    TEST_ASSERT_EQUAL_INT16(
        (int16_t)C.cfg.range_hi_mm,
        out.range_hi_mm);
    TEST_ASSERT_EQUAL_UINT8(1, out.game_enabled);
    TEST_ASSERT_EQUAL_UINT8(5, out.obstacle_speed);
}

/* On the rig the hover speed is set live from M1's data; the launch push follows it, so a
 * low real hover speed does not start the launch far above it (Section 6.5: 1.15 x hover). */
void test_launch_speed_follows_hover_rpm(void)
{
    TEST_ASSERT_FLOAT_WITHIN(0.5f, 3000.0f * M3_LAUNCH_FACTOR, C.cfg.launch_rpm);
    TEST_ASSERT_TRUE(set("hover_rpm", 2000.0f, 0).ok);
    TEST_ASSERT_FLOAT_WITHIN(0.5f, 2300.0f, C.cfg.launch_rpm);
    TEST_ASSERT_TRUE(set("hover_rpm", 4500.0f, 0).ok);
    TEST_ASSERT_FLOAT_WITHIN(0.5f, 5175.0f, C.cfg.launch_rpm);
    /* a refused value changes neither */
    TEST_ASSERT_FALSE(set("hover_rpm", 700.0f, 0).ok); /* not above n_min 800 */
    TEST_ASSERT_EQUAL_FLOAT(4500.0f, C.cfg.hover_rpm);
    TEST_ASSERT_FLOAT_WITHIN(0.5f, 5175.0f, C.cfg.launch_rpm);
}

/* A landing ball: the filtered height runs on below the grille; game_in never goes below 0. */
void test_game_in_height_never_below_grille(void)
{
    C.game_height_valid = true;
    C.hgate.ever_real = true;
    C.hgate.last_real_ms = 100;
    ct_game_in_t out;

    C.h_used_mm = -130.0f;
    m3_build_game_in(&C, 110, &out);
    TEST_ASSERT_EQUAL_INT16(0, out.ball_mm);

    C.h_used_mm = -0.4f;
    m3_build_game_in(&C, 110, &out);
    TEST_ASSERT_EQUAL_INT16(0, out.ball_mm);

    C.h_used_mm = 40000.0f; /* never wraps to a negative int16 */
    m3_build_game_in(&C, 110, &out);
    TEST_ASSERT_EQUAL_INT16(INT16_MAX, out.ball_mm);

    C.h_used_mm = 35.0f;
    m3_build_game_in(&C, 110, &out);
    TEST_ASSERT_EQUAL_INT16(35, out.ball_mm);
}

void test_game_in_invalid_height(void)
{
    C.game_height_valid = false;
    C.h_used_mm = 520.0f;

    ct_game_in_t out;
    m3_build_game_in(&C, 100, &out);

    TEST_ASSERT_EQUAL_INT16(INT16_MIN, out.ball_mm);
}

void test_game_in_height_timeout(void)
{
    C.game_height_valid = true;
    C.h_used_mm = 520.0f;

    C.hgate.ever_real = true;
    C.hgate.last_real_ms = 100;

    ct_game_in_t out;

    m3_build_game_in(&C, 299, &out);
    TEST_ASSERT_EQUAL_INT16(520, out.ball_mm);

    m3_build_game_in(&C, 300, &out);
    TEST_ASSERT_EQUAL_INT16(INT16_MIN, out.ball_mm);
}

void test_game_in_enabled_only_during_game_flight(void)
{
    ct_game_in_t out;

    C.game_mode = false;
    C.fsm.state = ST_RUN;

    m3_build_game_in(&C, 100, &out);
    TEST_ASSERT_EQUAL_UINT8(0, out.game_enabled);

    C.game_mode = true;
    C.fsm.state = ST_IDLE;

    m3_build_game_in(&C, 100, &out);
    TEST_ASSERT_EQUAL_UINT8(0, out.game_enabled);

    C.fsm.state = ST_RUN;

    m3_build_game_in(&C, 100, &out);
    TEST_ASSERT_EQUAL_UINT8(1, out.game_enabled);

    C.fsm.state = ST_FAULT;

    m3_build_game_in(&C, 100, &out);
    TEST_ASSERT_EQUAL_UINT8(0, out.game_enabled);
}
/* Feeds hex bytes through the frame decoder; true when exactly one frame came out. */
static bool feed_hex(const char *hex, ct_frame_t *frame)
{
    ct_decoder_t d;
    ct_decoder_init(&d);
    int frames = 0;
    for (size_t i = 0; hex[i] && hex[i + 1]; i += 2) {
        unsigned byte = 0;
        sscanf(&hex[i], "%2x", &byte);
        if (ct_decoder_feed(&d, (uint8_t)byte, frame)) frames++;
    }
    return frames == 1;
}

void test_contract_1_2_game_out_vectors_decode(void)
{
    /* shared/contract/test_vectors/vectors.json, contract 1.2.0, the three game_out frames */
    static const struct {
        const char *hex;
        uint32_t seq;
        ct_game_out_t want;
    } v[] = {
        {"a55a2107bebafeca14000000050102ffffe803a68f", 20, {5, 1, 2, 65535, 1000}},
        {"a55a2107bebafeca1500000000000000000000d302", 21, {0, 0, 0, 0, 0}},
        {"a55a2107bebafeca160000000300030c00e7014f9a", 22, {3, 0, 3, 12, 487}},
    };
    for (size_t i = 0; i < sizeof v / sizeof v[0]; i++) {
        ct_frame_t f;
        ct_game_out_t m;
        TEST_ASSERT_TRUE(feed_hex(v[i].hex, &f));
        TEST_ASSERT_EQUAL_UINT32(0xCAFEBABEu, f.session);
        TEST_ASSERT_EQUAL_UINT32(v[i].seq, f.seq);
        TEST_ASSERT_TRUE(m3_decode_game_out(&f, &m));
        TEST_ASSERT_EQUAL_UINT8(v[i].want.zone, m.zone);
        TEST_ASSERT_EQUAL_UINT8(v[i].want.in_zone, m.in_zone);
        TEST_ASSERT_EQUAL_UINT8(v[i].want.phase, m.phase);
        TEST_ASSERT_EQUAL_UINT16(v[i].want.score, m.score);
        TEST_ASSERT_EQUAL_UINT16(v[i].want.knob_pm, m.knob_pm);
    }
}

static bool decode_payload(const uint8_t *p, uint8_t len, ct_game_out_t *m)
{
    uint8_t buf[CT_MAX_FRAME];
    size_t n = ct_encode_frame(buf, CT_GAME_OUT, 9, 1, p, len);
    TEST_ASSERT_TRUE(n > 0);
    ct_decoder_t d;
    ct_decoder_init(&d);
    ct_frame_t f;
    bool got = false;
    for (size_t i = 0; i < n; i++)
        if (ct_decoder_feed(&d, buf[i], &f)) got = true;
    TEST_ASSERT_TRUE(got);
    return m3_decode_game_out(&f, m);
}

void test_contract_1_2_game_out_old_length_or_bad_field_dropped(void)
{
    ct_game_out_t m;
    const uint8_t old5[5] = {7, 1, 2, 55, 0}; /* the obstacle game's 5-byte game_out */
    TEST_ASSERT_FALSE(decode_payload(old5, sizeof old5, &m));

    const uint8_t good[7] = {5, 1, 4, 0x34, 0x12, 0xE8, 0x03}; /* zone 5, over, knob 1000 */
    TEST_ASSERT_TRUE(decode_payload(good, sizeof good, &m));
    TEST_ASSERT_EQUAL_UINT16(0x1234, m.score);

    uint8_t bad[7];
    memcpy(bad, good, sizeof bad);
    bad[0] = 6; /* zone 6 */
    TEST_ASSERT_FALSE(decode_payload(bad, sizeof bad, &m));
    memcpy(bad, good, sizeof bad);
    bad[1] = 2; /* in_zone 2 */
    TEST_ASSERT_FALSE(decode_payload(bad, sizeof bad, &m));
    memcpy(bad, good, sizeof bad);
    bad[2] = 5; /* phase 5 */
    TEST_ASSERT_FALSE(decode_payload(bad, sizeof bad, &m));
    memcpy(bad, good, sizeof bad);
    bad[5] = 0xE9; /* knob 1001 */
    TEST_ASSERT_FALSE(decode_payload(bad, sizeof bad, &m));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_R3_10_valid_change_applied_and_acked);
    RUN_TEST(test_R3_10_out_of_range_refused_with_reason_nothing_changes);
    RUN_TEST(test_R3_10_not_a_number_refused);
    RUN_TEST(test_R3_10_safety_limits_cannot_be_changed);
    RUN_TEST(test_R3_10_unknown_parameter_or_command_refused);
    RUN_TEST(test_R3_10_inconsistent_limits_refused);
    RUN_TEST(test_R3_10_target_outside_usable_range_refused);
    RUN_TEST(test_CR_M1_03_n_min_is_800_and_lower_refused);
    RUN_TEST(test_R3_10_twenty_bad_commands_change_nothing);
    RUN_TEST(test_R3_10_refused_start_has_reason);
    RUN_TEST(test_R3_10_mode_change_refused_while_flying);
    RUN_TEST(test_R3_10_game_out_outside_game_mode_ignored);
    RUN_TEST(test_R3_10_game_out_in_game_mode_is_stored_and_moves_nothing);
    RUN_TEST(test_CR_M3_02_knob_to_rpm);
    RUN_TEST(test_CR_M3_02_mode_change_forgets_the_old_game);
    RUN_TEST(test_game_in_valid_height);
    RUN_TEST(test_game_in_height_never_below_grille);
    RUN_TEST(test_launch_speed_follows_hover_rpm);
    RUN_TEST(test_game_in_invalid_height);
    RUN_TEST(test_game_in_height_timeout);
    RUN_TEST(test_game_in_enabled_only_during_game_flight);
    RUN_TEST(test_contract_1_2_game_out_vectors_decode);
    RUN_TEST(test_contract_1_2_game_out_old_length_or_bad_field_dropped);
    return UNITY_END();
}
