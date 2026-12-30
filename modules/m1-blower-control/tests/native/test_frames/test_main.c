/* R1.7 / T1.7: corrupted frames are never acted on.
 * 10 minutes of fan_cmd at 100 Hz with 10 % corrupted frames (a flipped bit anywhere
 * after the start bytes except the length byte, CRC bytes included) inserted between
 * the good ones. Pass: all rejected and counted; no output change compared with the
 * same run without the corrupted frames. Frames with a wrong length or garbage are
 * checked separately: never acted on. */
#include <string.h>
#include <unity.h>

#include "m1_bench.h"
#include "m1_limits.h"

void setUp(void) {}
void tearDown(void) {}

static m1_bench_t clean, dirty;

static uint32_t rnd(void)
{
    static uint32_t s = 12345u;
    s = s * 1103515245u + 12345u;
    return s >> 1;
}

static uint16_t profile(int ms) { return (uint16_t)(2000 + 1500 * ((ms / 4000) % 3)); }

void test_R1_7_ten_minutes_ten_percent_corrupted(void)
{
    bench_init(&clean, 0xA1, 0xB1);
    bench_init(&dirty, 0xA1, 0xB1);
    TEST_ASSERT_TRUE(bench_rearm(&clean));
    TEST_ASSERT_TRUE(bench_rearm(&dirty));
    uint32_t corrupted = 0, differ = 0;
    for (int ms = 0; ms < 600000; ms++) {
        if (ms % 10 == 0) {
            uint8_t frame[CT_MAX_FRAME];
            uint32_t n = bench_cmd(&clean, profile(ms), (uint8_t)((ms / 7000) % 4), CT_FCMD_ENABLE, frame);
            if (rnd() % 10 == 0) {                          /* a corrupted copy arrives first */
                uint8_t bad[CT_MAX_FRAME];
                memcpy(bad, frame, n);
                uint32_t pos;
                do { pos = 2u + rnd() % (n - 2u); } while (pos == 3u);
                bad[pos] ^= (uint8_t)(1u << (rnd() % 8));
                bench_raw(&dirty, bad, n);
                corrupted++;
            }
            bench_raw(&dirty, frame, n);
            dirty.m3_seq = clean.m3_seq;
        }
        bench_step_ms(&clean);
        bench_step_ms(&dirty);
        if (memcmp(&clean.ctrl.out, &dirty.ctrl.out, sizeof clean.ctrl.out) != 0 || clean.ctrl.state != dirty.ctrl.state)
            differ++;
    }
    TEST_ASSERT_TRUE(corrupted > 5000);
    TEST_ASSERT_EQUAL_UINT32(corrupted, dirty.ctrl.n.crc_errors);
    TEST_ASSERT_EQUAL_UINT32(0, differ);
    TEST_ASSERT_EQUAL(M1_RUN, dirty.ctrl.state);
    bench_metric("R1.7", "corrupted frames not rejected (10 min, 10 %)", corrupted - dirty.ctrl.n.crc_errors, 0, "==",
                 "frames");
    bench_metric("R1.7", "milliseconds with a different output than the clean run", differ, 0, "==", "ms");
}

void test_R1_7_wrong_length_and_garbage_never_acted_on(void)
{
    bench_init(&dirty, 0xA1, 0xB1);
    TEST_ASSERT_TRUE(bench_rearm(&dirty));
    /* valid CRC but a 3-byte fan_cmd payload */
    uint8_t payload[3] = {0xFF, 0xFF, 0x03}, frame[CT_MAX_FRAME];
    uint32_t n = (uint32_t)ct_encode_frame(frame, CT_FAN_CMD, dirty.m3_session, ++dirty.m3_seq, payload, 3);
    bench_raw(&dirty, frame, n);
    TEST_ASSERT_EQUAL(M1_ARMED, dirty.ctrl.state);
    TEST_ASSERT_EQUAL_UINT32(1, dirty.ctrl.n.bad_frames);
    uint8_t junk[512];
    for (int i = 0; i < 512; i++) junk[i] = (uint8_t)(i % 7 == 0 ? 0xA5 : rnd());
    for (int k = 0; k < 20; k++) bench_raw(&dirty, junk, sizeof junk);
    bench_step_ms(&dirty);
    TEST_ASSERT_TRUE(dirty.ctrl.out.bottom_pm == 0.0f && !dirty.ctrl.out.bottom_enable);
}

void test_R1_7_noise_in_the_length_byte_does_not_swallow_good_frames(void)
{
    ct_decoder_t d;
    ct_frame_t f;
    uint8_t frame[CT_MAX_FRAME];
    const uint8_t payload[CT_FAN_CMD_LEN] = {0x78, 0x06, 0, 1};
    for (int len = 0; len < 256; len++) {
        ct_decoder_init(&d);
        uint32_t n = (uint32_t)ct_encode_frame(frame, CT_FAN_CMD, 7, 1, payload, CT_FAN_CMD_LEN);
        frame[3] = (uint8_t)len; /* the length byte, changed on the wire */
        for (uint32_t i = 0; i < n; i++) ct_decoder_feed(&d, frame[i], &f);
        int first = 0;
        for (int k = 1; k <= 9 && !first; k++) { /* nine frames at 100 Hz: still within the 98 ms link timeout */
            n = (uint32_t)ct_encode_frame(frame, CT_FAN_CMD, 7, (uint32_t)(1 + k), payload, CT_FAN_CMD_LEN);
            for (uint32_t i = 0; i < n; i++)
                if (ct_decoder_feed(&d, frame[i], &f)) first = k;
        }
        TEST_ASSERT_TRUE_MESSAGE(first >= 1 && first <= 2, "a good frame was swallowed");
    }
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_R1_7_ten_minutes_ten_percent_corrupted);
    RUN_TEST(test_R1_7_wrong_length_and_garbage_never_acted_on);
    RUN_TEST(test_R1_7_noise_in_the_length_byte_does_not_swallow_good_frames);
    return UNITY_END();
}
