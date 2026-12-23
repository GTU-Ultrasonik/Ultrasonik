#include <unity.h>
#include "m3_fan_config.h"
#include "m3_ctrl.h"
static m3_fcfg_t C;

static const m3_fcfg_limits_t LIMITS = {
    {0, 0, 100, 100},
    {2000, 2000, 10000, 900}};

static const ct_fan_config_t VALID = {
    1234, 567, 2500, 800};

void setUp(void)
{
    m3_fcfg_init(&C);
}

void tearDown(void) {}

void test_initial_config_not_pending(void)
{
    ct_fan_config_t out;

    TEST_ASSERT_FALSE(C.configured);
    TEST_ASSERT_FALSE(C.pending);
    TEST_ASSERT_FALSE(m3_fcfg_peek(&C, &out));
}

void test_valid_config_staged(void)
{
    TEST_ASSERT_EQUAL(
        FCFG_STAGED,
        m3_fcfg_stage(&C, &VALID, &LIMITS, true));

    TEST_ASSERT_TRUE(C.configured);
    TEST_ASSERT_TRUE(C.pending);

    ct_fan_config_t out;

    TEST_ASSERT_TRUE(m3_fcfg_peek(&C, &out));
    TEST_ASSERT_EQUAL_UINT16(1234, out.kp_x1000);
    TEST_ASSERT_EQUAL_UINT16(567, out.ki_x1000);
    TEST_ASSERT_EQUAL_UINT16(2500, out.rate_rpm_s);
    TEST_ASSERT_EQUAL_UINT16(800, out.power_limit_pm);
}

void test_no_policy_rejected(void)
{
    TEST_ASSERT_EQUAL(
        FCFG_NO_POLICY,
        m3_fcfg_stage(&C, &VALID, NULL, true));

    TEST_ASSERT_FALSE(C.configured);
    TEST_ASSERT_FALSE(C.pending);
}

void test_config_rejected_while_flying(void)
{
    TEST_ASSERT_EQUAL(
        FCFG_WRONG_STATE,
        m3_fcfg_stage(&C, &VALID, &LIMITS, false));

    TEST_ASSERT_FALSE(C.configured);
}

void test_invalid_config_does_not_change_state(void)
{
    m3_fcfg_stage(&C, &VALID, &LIMITS, true);

    ct_fan_config_t bad = VALID;
    bad.power_limit_pm = 901;

    TEST_ASSERT_EQUAL(
        FCFG_OUT_OF_RANGE,
        m3_fcfg_stage(&C, &bad, &LIMITS, true));

    TEST_ASSERT_EQUAL_UINT16(
        800, C.value.power_limit_pm);

    TEST_ASSERT_TRUE(C.pending);
}

void test_same_config_not_resent(void)
{
    m3_fcfg_stage(&C, &VALID, &LIMITS, true);
    m3_fcfg_mark_sent(&C);

    TEST_ASSERT_EQUAL(
        FCFG_UNCHANGED,
        m3_fcfg_stage(&C, &VALID, &LIMITS, true));

    TEST_ASSERT_FALSE(C.pending);
}

void test_failed_tx_remains_pending(void)
{
    m3_fcfg_stage(&C, &VALID, &LIMITS, true);

    ct_fan_config_t out;

    TEST_ASSERT_TRUE(m3_fcfg_peek(&C, &out));

    // TX failed: do not call mark_sent.

    TEST_ASSERT_TRUE(m3_fcfg_peek(&C, &out));
    TEST_ASSERT_TRUE(C.pending);

    // TX succeeded.
    m3_fcfg_mark_sent(&C);

    TEST_ASSERT_FALSE(m3_fcfg_peek(&C, &out));
}

void test_changed_config_becomes_pending(void)
{
    m3_fcfg_stage(&C, &VALID, &LIMITS, true);
    m3_fcfg_mark_sent(&C);

    ct_fan_config_t updated = VALID;
    updated.kp_x1000 = 1500;

    TEST_ASSERT_EQUAL(
        FCFG_STAGED,
        m3_fcfg_stage(&C, &updated, &LIMITS, true));

    TEST_ASSERT_TRUE(C.pending);
    TEST_ASSERT_EQUAL_UINT16(1500, C.value.kp_x1000);
}

void test_controller_config_initially_empty(void)
{
    m3_ctrl_t ctrl;
    m3_ctrl_cfg_t cfg;

    m3_ctrl_default_cfg(&cfg);
    m3_ctrl_init(&ctrl, &cfg, 1, 0);

    TEST_ASSERT_FALSE(ctrl.fan_config.configured);
    TEST_ASSERT_FALSE(ctrl.fan_config.pending);
}

void test_controller_config_state_guard(void)
{
    m3_ctrl_t ctrl;
    m3_ctrl_cfg_t cfg;
    ct_fan_config_t out;

    m3_ctrl_default_cfg(&cfg);
    m3_ctrl_init(&ctrl, &cfg, 1, 0);

    // Fault: configuration rejected.
    TEST_ASSERT_EQUAL(
        FCFG_WRONG_STATE,
        m3_ctrl_stage_fan_config(
            &ctrl, &VALID, &LIMITS));

    // Idle: configuration accepted.
    ctrl.fsm.state = ST_IDLE;

    TEST_ASSERT_EQUAL(
        FCFG_STAGED,
        m3_ctrl_stage_fan_config(
            &ctrl, &VALID, &LIMITS));

    TEST_ASSERT_TRUE(
        m3_ctrl_peek_fan_config(&ctrl, &out));

    // Run: pending config must not be transmitted.
    ctrl.fsm.state = ST_RUN;

    TEST_ASSERT_FALSE(
        m3_ctrl_peek_fan_config(&ctrl, &out));

    TEST_ASSERT_TRUE(ctrl.fan_config.pending);

    // Return to Idle.
    ctrl.fsm.state = ST_IDLE;

    TEST_ASSERT_TRUE(
        m3_ctrl_peek_fan_config(&ctrl, &out));

    m3_ctrl_fan_config_sent(&ctrl);

    TEST_ASSERT_FALSE(ctrl.fan_config.pending);
}

void test_fan_config_transmission_guards(void)
{
    m3_ctrl_t ctrl;
    m3_ctrl_cfg_t cfg;

    m3_ctrl_default_cfg(&cfg);
    m3_ctrl_init(&ctrl, &cfg, 1, 0);

    ctrl.fsm.state = ST_IDLE;

    uint8_t frame[CT_MAX_FRAME];

    // No configuration.
    TEST_ASSERT_EQUAL(
        0,
        m3_ctrl_build_fan_config_frame(
            &ctrl, 10, 0, frame
        )
    );

    TEST_ASSERT_EQUAL(
        FCFG_STAGED,
        m3_ctrl_stage_fan_config(
            &ctrl, &VALID, &LIMITS
        )
    );

    // No fan_state received.
    TEST_ASSERT_EQUAL(
        0,
        m3_ctrl_build_fan_config_frame(
            &ctrl, 10, 0, frame
        )
    );

    ct_fan_state_t fs = {0};
    fs.state = M1_ARMED;

    m3_ctrl_on_fan_state(
        &ctrl, 2, 1, &fs, 10
    );

    // Fan still enabled.
    TEST_ASSERT_EQUAL(
        0,
        m3_ctrl_build_fan_config_frame(
            &ctrl, 10, CT_FCMD_ENABLE, frame
        )
    );

    // Rearm command active.
    TEST_ASSERT_EQUAL(
        0,
        m3_ctrl_build_fan_config_frame(
            &ctrl, 10, CT_FCMD_REARM, frame
        )
    );

    // Stale fan_state (100 ms).
    TEST_ASSERT_EQUAL(
        0,
        m3_ctrl_build_fan_config_frame(
            &ctrl, 110, 0, frame
        )
    );

    // Fresh fan_state.
    m3_ctrl_on_fan_state(
        &ctrl, 2, 2, &fs, 120
    );

    size_t len = m3_ctrl_build_fan_config_frame(
        &ctrl, 120, 0, frame
    );

    TEST_ASSERT_EQUAL(22, len);

    // Mock M1 receives the binary frame.
    ct_decoder_t decoder;
    ct_decoder_init(&decoder);

    ct_frame_t received = {0};
    bool ok = false;

    for (size_t i = 0; i < len; i++)
    {
        if (ct_decoder_feed(
                &decoder, frame[i], &received))
            ok = true;
    }

    TEST_ASSERT_TRUE(ok);

    TEST_ASSERT_EQUAL_UINT8(
        CT_FAN_CONFIG, received.type
    );

    ct_fan_config_t decoded;

    TEST_ASSERT_TRUE(
        ct_unpack_fan_config(
            received.payload,
            received.len,
            &decoded
        )
    );

    TEST_ASSERT_EQUAL_UINT16(1234, decoded.kp_x1000);
    TEST_ASSERT_EQUAL_UINT16(567, decoded.ki_x1000);
    TEST_ASSERT_EQUAL_UINT16(2500, decoded.rate_rpm_s);
    TEST_ASSERT_EQUAL_UINT16(800, decoded.power_limit_pm);

    // Encoding alone must not clear pending.
    TEST_ASSERT_TRUE(ctrl.fan_config.pending);
}


int main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_initial_config_not_pending);
    RUN_TEST(test_valid_config_staged);
    RUN_TEST(test_no_policy_rejected);
    RUN_TEST(test_config_rejected_while_flying);
    RUN_TEST(test_invalid_config_does_not_change_state);
    RUN_TEST(test_same_config_not_resent);
    RUN_TEST(test_failed_tx_remains_pending);
    RUN_TEST(test_changed_config_becomes_pending);
    RUN_TEST(test_controller_config_initially_empty);
    RUN_TEST(test_controller_config_state_guard);
    RUN_TEST(test_fan_config_transmission_guards);

    return UNITY_END();
}