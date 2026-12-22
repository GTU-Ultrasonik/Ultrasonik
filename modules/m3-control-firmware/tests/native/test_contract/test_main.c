/* Contract layer: CRC, framing, sequence tracking. Vectors identical to contract/test_vectors.json. */
#include <stdlib.h>
#include <string.h>
#include <unity.h>

#include "m3_contract.h"

void setUp(void) {}
void tearDown(void) {}

static size_t from_hex(const char *hex, uint8_t *out)
{
    size_t n = strlen(hex) / 2;
    for (size_t i = 0; i < n; i++)
    {
        char b[3] = {hex[2 * i], hex[2 * i + 1], 0};
        out[i] = (uint8_t)strtoul(b, NULL, 16);
    }
    return n;
}

static void assert_vector(const char *hex, uint8_t type, uint32_t session, uint32_t seq,
                          const uint8_t *payload, uint8_t len)
{
    uint8_t want[CT_MAX_FRAME], got[CT_MAX_FRAME];
    size_t wn = from_hex(hex, want);
    size_t gn = ct_encode_frame(got, type, session, seq, payload, len);
    TEST_ASSERT_EQUAL(wn, gn);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, got, wn);
}

void test_crc_check_value(void)
{
    TEST_ASSERT_EQUAL_HEX16(0x29B1, ct_crc16((const uint8_t *)"123456789", 9));
}

void test_vector_height(void)
{
    ct_height_t m = {512, 505, -120, CT_HFLAG_RAW_VALID | CT_HFLAG_FILT_VALID, 1234, 9876543210ull, 601};
    uint8_t p[CT_MAX_PAYLOAD];
    uint8_t n = ct_pack_height(p, &m);
    assert_vector("a55a011544332211070000000002f90188ff03d2040000ea16b04c020000005902aa36",
                  CT_HEIGHT, 0x11223344u, 7, p, n);
    ct_height_t back;
    TEST_ASSERT_TRUE(ct_unpack_height(p, n, &back));
    TEST_ASSERT_EQUAL_INT16(-120, back.vel_mm_s);
    TEST_ASSERT_TRUE(back.capture_us == 9876543210ull);
}

void test_vector_fan_cmd(void)
{
    ct_fan_cmd_t m = {3150, 2, CT_FCMD_ENABLE};
    uint8_t p[CT_MAX_PAYLOAD];
    uint8_t n = ct_pack_fan_cmd(p, &m);
    assert_vector("a55a1004efbeadde2a0000004e0c020115f5", CT_FAN_CMD, 0xDEADBEEFu, 42, p, n);
}

void test_vector_fan_state(void)
{
    ct_fan_state_t m = {3001, 512, 0, M1_ARMED, 0, 41};
    uint8_t p[CT_MAX_PAYLOAD];
    uint8_t n = ct_pack_fan_state(p, &m);
    assert_vector("a55a120c0403020163000000b90b000200000100290000009541", CT_FAN_STATE, 0x01020304u, 99, p, n);
}

void test_decoder_roundtrip_with_garbage_and_resync(void)
{
    uint8_t frame[CT_MAX_FRAME];
    size_t n = from_hex("a55a1004efbeadde2a0000004e0c020115f5", frame);
    uint8_t stream[64] = {0x00, 0xA5, 0x13, 0xA5};
    memcpy(&stream[4], frame, n);
    ct_decoder_t d;
    ct_decoder_init(&d);
    ct_frame_t f = {0};
    int got = 0;
    for (size_t i = 0; i < 4 + n; i++)
        if (ct_decoder_feed(&d, stream[i], &f))
            got++;
    TEST_ASSERT_EQUAL(1, got);
    TEST_ASSERT_EQUAL_UINT32(42, f.seq);
    TEST_ASSERT_EQUAL_UINT8(CT_FAN_CMD, f.type);
}

void test_corrupted_frames_rejected_and_counted(void)
{
    uint8_t frame[CT_MAX_FRAME];
    size_t n = from_hex("a55a120c0403020163000000b90b000200000100290000009541", frame);
    ct_decoder_t d;
    ct_decoder_init(&d);
    ct_frame_t f;
    srand(1);
    int accepted = 0;
    for (int k = 0; k < 1000; k++)
    {
        uint8_t bad[CT_MAX_FRAME];
        memcpy(bad, frame, n);
        size_t pos = 4 + (size_t)rand() % (n - 4); /* corrupt after the length byte */
        bad[pos] ^= (uint8_t)(1u << (rand() % 8));
        for (size_t i = 0; i < n; i++)
            if (ct_decoder_feed(&d, bad[i], &f))
                accepted++;
    }
    TEST_ASSERT_EQUAL(0, accepted);
    TEST_ASSERT_EQUAL_UINT32(1000, d.crc_errors);
}

void test_sequence_tracking(void)
{
    ct_seq_track_t t = {0};
    TEST_ASSERT_EQUAL(CT_SEQ_NEW_SESSION, ct_seq_accept(&t, 5, 10));
    TEST_ASSERT_EQUAL(CT_SEQ_NEW, ct_seq_accept(&t, 5, 11));
    TEST_ASSERT_EQUAL(CT_SEQ_OLD, ct_seq_accept(&t, 5, 11)); /* repeated */
    TEST_ASSERT_EQUAL(CT_SEQ_OLD, ct_seq_accept(&t, 5, 3));  /* older */
    TEST_ASSERT_EQUAL(CT_SEQ_NEW_SESSION, ct_seq_accept(&t, 6, 0));
    TEST_ASSERT_EQUAL(CT_SEQ_NEW, ct_seq_accept(&t, 6, 1));
}
void test_vector_fan_config(void)
{
    ct_fan_config_t m = {
        1234,
        567,
        2500,
        800};

    uint8_t p[CT_MAX_PAYLOAD];

    uint8_t n = ct_pack_fan_config(p, &m);

    TEST_ASSERT_EQUAL_UINT8(8, n);

    assert_vector(
        "a55a11084433221107000000d2043702c40920032fc6",
        CT_FAN_CONFIG,
        0x11223344u,
        7,
        p,
        n);

    ct_fan_config_t back;

    TEST_ASSERT_TRUE(
        ct_unpack_fan_config(p, n, &back));

    TEST_ASSERT_EQUAL_UINT16(1234, back.kp_x1000);
    TEST_ASSERT_EQUAL_UINT16(567, back.ki_x1000);
    TEST_ASSERT_EQUAL_UINT16(2500, back.rate_rpm_s);
    TEST_ASSERT_EQUAL_UINT16(800, back.power_limit_pm);
}

void test_fan_config_wrong_length_rejected(void)
{
    uint8_t payload[CT_MAX_PAYLOAD] = {0};

    ct_fan_config_t out = {
        1234, 567, 2500, 800};

    for (unsigned len = 0; len <= 255; len++)
    {
        if (len == CT_FAN_CONFIG_LEN)
            continue;

        TEST_ASSERT_FALSE(
            ct_unpack_fan_config(
                payload,
                (uint8_t)len,
                &out));

        TEST_ASSERT_EQUAL_UINT16(1234, out.kp_x1000);
        TEST_ASSERT_EQUAL_UINT16(567, out.ki_x1000);
        TEST_ASSERT_EQUAL_UINT16(2500, out.rate_rpm_s);
        TEST_ASSERT_EQUAL_UINT16(800, out.power_limit_pm);
    }
}
/* Streams from the shared contract's golden vectors (shared/contract/test_vectors/
 * vectors.json, contract 1.0.0, "streams"): hex, then zero bytes up to total_len.
 * Returns the seq numbers of the decoded frames (all fan_cmd, session 100). */
static int decode_stream(const char *hex, size_t total_len, uint32_t *seqs, ct_decoder_t *d)
{
    static uint8_t s[512];
    memset(s, 0, sizeof s);
    size_t n = from_hex(hex, s);
    TEST_ASSERT_TRUE(n <= total_len && total_len <= sizeof s);
    ct_decoder_init(d);
    ct_frame_t f;
    int got = 0;
    for (size_t i = 0; i < total_len; i++)
        for (bool ok = ct_decoder_feed(d, s[i], &f); ok; ok = ct_decoder_poll(d, &f)) {
            TEST_ASSERT_EQUAL_UINT8(CT_FAN_CMD, f.type);
            TEST_ASSERT_EQUAL_UINT32(100, f.session);
            seqs[got++] = f.seq;
        }
    return got;
}

void test_contract_stream_garbage_between(void)
{
    uint32_t seqs[8];
    ct_decoder_t d;
    int n = decode_stream("00a513a55a10046400000001000000b80b00011507a5a55a01a55a1004640000000200"
                          "0000b80b000160cf", 243, seqs, &d);
    TEST_ASSERT_EQUAL(2, n);
    TEST_ASSERT_EQUAL_UINT32(1, seqs[0]);
    TEST_ASSERT_EQUAL_UINT32(2, seqs[1]);
    TEST_ASSERT_EQUAL_UINT32(1, d.crc_errors);
}

void test_contract_stream_bad_length_does_not_swallow_next_frame(void)
{
    uint32_t seqs[8];
    ct_decoder_t d;
    int n = decode_stream("a55a10046400000001000000b80b00011507a55a10c86400000002000000b80b000160cf"
                          "a55a10046400000003000000b80b0001b388", 309, seqs, &d);
    TEST_ASSERT_EQUAL(2, n);
    TEST_ASSERT_EQUAL_UINT32(1, seqs[0]);
    TEST_ASSERT_EQUAL_UINT32(3, seqs[1]);
    TEST_ASSERT_EQUAL_UINT32(1, d.crc_errors);
}

void test_contract_stream_bad_crc_dropped_and_trailing_start(void)
{
    uint32_t seqs[8];
    ct_decoder_t d;
    int n = decode_stream("a55a10046400000001000000b80b00011507a55a10046400000002000000b80b00016030"
                          "a55a10046400000003000000b80b0001b388", 54, seqs, &d);
    TEST_ASSERT_EQUAL(2, n);
    TEST_ASSERT_EQUAL_UINT32(3, seqs[1]);
    TEST_ASSERT_EQUAL_UINT32(1, d.crc_errors);
    n = decode_stream("a55a10046400000001000000b80b00011507a5", 19, seqs, &d);
    TEST_ASSERT_EQUAL(1, n);
    TEST_ASSERT_EQUAL_UINT16(1, d.n); /* the trailing A5 waits for its 5A */
}

/* A corrupted length byte that claims a long frame must not hide the good frames
 * behind it: they are all decoded once the claimed length has arrived. */
void test_bad_length_frames_inside_are_drained_by_poll(void)
{
    uint8_t s[400] = {0}, fr[CT_MAX_FRAME];
    size_t k = 0;
    s[k++] = 0xA5; s[k++] = 0x5A; s[k++] = CT_FAN_CMD; s[k++] = 0xFF; /* claims 255 bytes */
    for (uint32_t q = 1; q <= 10; q++) {
        uint8_t p[4] = {0xB8, 0x0B, 0, 1};
        k += ct_encode_frame(&s[k], CT_FAN_CMD, 100, q, p, 4);
    }
    (void)fr;
    ct_decoder_t d;
    ct_decoder_init(&d);
    ct_frame_t f;
    uint32_t next = 1;
    for (size_t i = 0; i < 2u + CT_HEADER_LEN + 255u + 2u; i++)
        for (bool ok = ct_decoder_feed(&d, s[i], &f); ok; ok = ct_decoder_poll(&d, &f))
            TEST_ASSERT_EQUAL_UINT32(next++, f.seq);
    TEST_ASSERT_EQUAL_UINT32(11, next);
    TEST_ASSERT_EQUAL_UINT32(1, d.crc_errors);
    TEST_ASSERT_EQUAL_UINT32(0, d.overflows);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_crc_check_value);
    RUN_TEST(test_vector_height);
    RUN_TEST(test_vector_fan_cmd);
    RUN_TEST(test_vector_fan_state);
    RUN_TEST(test_decoder_roundtrip_with_garbage_and_resync);
    RUN_TEST(test_corrupted_frames_rejected_and_counted);
    RUN_TEST(test_sequence_tracking);
    RUN_TEST(test_vector_fan_config);
    RUN_TEST(test_fan_config_wrong_length_rejected);
    RUN_TEST(test_contract_stream_garbage_between);
    RUN_TEST(test_contract_stream_bad_length_does_not_swallow_next_frame);
    RUN_TEST(test_contract_stream_bad_crc_dropped_and_trailing_start);
    RUN_TEST(test_bad_length_frames_inside_are_drained_by_poll);
    return UNITY_END();
}
