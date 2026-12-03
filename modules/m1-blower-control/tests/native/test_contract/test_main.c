/* Serial contract (PROVISIONAL layouts, same as M3): CRC, framing, golden vectors from M3's fixture. */
#include <stdlib.h>
#include <string.h>
#include <unity.h>

#include "m1_contract.h"

void setUp(void) {}
void tearDown(void) {}

static int hex2bin(const char *hex, uint8_t *out)
{
    int n = 0;
    for (; hex[0] && hex[1]; hex += 2) {
        unsigned v;
        char b[3] = {hex[0], hex[1], 0};
        v = (unsigned)strtoul(b, NULL, 16);
        out[n++] = (uint8_t)v;
    }
    return n;
}

void test_contract_crc_check_value(void)
{
    TEST_ASSERT_EQUAL_HEX16(0x29B1, ct_crc16((const uint8_t *)"123456789", 9));
}

/* fixtures/contract_vectors.json: the fan_cmd and fan_state vectors of M3's fixture */
void test_contract_fan_cmd_matches_m3_vector(void)
{
    uint8_t want[64], frame[CT_MAX_FRAME], payload[CT_FAN_CMD_LEN];
    int n = hex2bin("a55a1004efbeadde2a0000004e0c020115f5", want);
    ct_fan_cmd_t m = {3150, 2, 1};
    ct_pack_fan_cmd(payload, &m);
    TEST_ASSERT_EQUAL(n, (int)ct_encode_frame(frame, CT_FAN_CMD, 3735928559u, 42, payload, CT_FAN_CMD_LEN));
    TEST_ASSERT_EQUAL_MEMORY(want, frame, n);
}

void test_contract_fan_state_matches_m3_vector(void)
{
    uint8_t want[64], frame[CT_MAX_FRAME], payload[CT_FAN_STATE_LEN];
    int n = hex2bin("a55a120c0403020163000000b90b000200000100290000009541", want);
    ct_fan_state_t m = {3001, 512, 0, 1, 0, 41};
    ct_pack_fan_state(payload, &m);
    TEST_ASSERT_EQUAL(n, (int)ct_encode_frame(frame, CT_FAN_STATE, 16909060u, 99, payload, CT_FAN_STATE_LEN));
    TEST_ASSERT_EQUAL_MEMORY(want, frame, n);
}

void test_contract_decoder_resyncs_and_counts_crc_errors(void)
{
    uint8_t buf[256], payload[CT_FAN_CMD_LEN];
    ct_fan_cmd_t m = {1000, 0, 1};
    ct_pack_fan_cmd(payload, &m);
    size_t n = 0;
    buf[n++] = 0x00;
    buf[n++] = 0xA5;
    n += ct_encode_frame(buf + n, CT_FAN_CMD, 7, 1, payload, CT_FAN_CMD_LEN);
    size_t bad = n;
    n += ct_encode_frame(buf + n, CT_FAN_CMD, 7, 2, payload, CT_FAN_CMD_LEN);
    buf[bad + 13] ^= 0x10;                      /* corrupt the second frame's payload */
    n += ct_encode_frame(buf + n, CT_FAN_CMD, 7, 3, payload, CT_FAN_CMD_LEN);
    ct_decoder_t d;
    ct_decoder_init(&d);
    ct_frame_t f;
    uint32_t seqs[4], k = 0;
    for (size_t i = 0; i < n; i++)
        if (ct_decoder_feed(&d, buf[i], &f)) seqs[k++] = f.seq;
    TEST_ASSERT_EQUAL_UINT32(2, k);
    TEST_ASSERT_EQUAL_UINT32(1, seqs[0]);
    TEST_ASSERT_EQUAL_UINT32(3, seqs[1]);
    TEST_ASSERT_EQUAL_UINT32(1, d.crc_errors);
}

void test_contract_sequence_and_session_tracking(void)
{
    ct_seq_track_t t = {0};
    TEST_ASSERT_EQUAL(CT_SEQ_NEW_SESSION, ct_seq_accept(&t, 5, 10));
    TEST_ASSERT_EQUAL(CT_SEQ_NEW, ct_seq_accept(&t, 5, 11));
    TEST_ASSERT_EQUAL(CT_SEQ_OLD, ct_seq_accept(&t, 5, 11));
    TEST_ASSERT_EQUAL(CT_SEQ_OLD, ct_seq_accept(&t, 5, 3));
    TEST_ASSERT_EQUAL(CT_SEQ_NEW_SESSION, ct_seq_accept(&t, 9, 0));
    TEST_ASSERT_EQUAL(CT_SEQ_NEW, ct_seq_accept(&t, 9, 1));
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_contract_crc_check_value);
    RUN_TEST(test_contract_fan_cmd_matches_m3_vector);
    RUN_TEST(test_contract_fan_state_matches_m3_vector);
    RUN_TEST(test_contract_decoder_resyncs_and_counts_crc_errors);
    RUN_TEST(test_contract_sequence_and_session_tracking);
    return UNITY_END();
}
