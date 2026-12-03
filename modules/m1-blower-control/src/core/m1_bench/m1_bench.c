#include "m1_bench.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void on_pulse(void *ctx, uint32_t t_us)
{
    m1_bench_t *b = (m1_bench_t *)ctx;
    if (!b->frozen) m1_ctrl_on_pulse(&b->ctrl, t_us);
}

void bench_init(m1_bench_t *b, uint32_t m1_session, uint32_t m3_session)
{
    memset(b, 0, sizeof(*b));
    b->now_us = 1000u;
    m1_ctrl_init(&b->ctrl, m1_session, b->now_us);
    m1_sim_init(&b->sim);
    b->m3_session = m3_session;
    ct_decoder_init(&b->m3_dec);
}

uint32_t bench_cmd_seq(m1_bench_t *b, uint32_t session, uint32_t seq, uint16_t rpm, uint8_t top, uint8_t flags,
                       uint8_t *buf)
{
    ct_fan_cmd_t m = {rpm, top, flags};
    uint8_t payload[CT_FAN_CMD_LEN], frame[CT_MAX_FRAME];
    uint8_t n = ct_pack_fan_cmd(payload, &m);
    uint32_t len = (uint32_t)ct_encode_frame(frame, CT_FAN_CMD, session, seq, payload, n);
    if (buf) memcpy(buf, frame, len);
    bench_raw(b, frame, len);
    return len;
}

uint32_t bench_cmd(m1_bench_t *b, uint16_t rpm, uint8_t top, uint8_t flags, uint8_t *buf)
{
    return bench_cmd_seq(b, b->m3_session, ++b->m3_seq, rpm, top, flags, buf);
}

void bench_config(m1_bench_t *b, uint16_t kp_x1000, uint16_t ki_x1000, uint16_t rate, uint16_t power_limit)
{
    ct_fan_config_t m = {kp_x1000, ki_x1000, rate, power_limit};
    uint8_t payload[CT_FAN_CONFIG_LEN], frame[CT_MAX_FRAME];
    uint8_t n = ct_pack_fan_config(payload, &m);
    uint32_t len = (uint32_t)ct_encode_frame(frame, CT_FAN_CONFIG, b->m3_session, ++b->m3_seq, payload, n);
    bench_raw(b, frame, len);
}

void bench_raw(m1_bench_t *b, const uint8_t *bytes, uint32_t len)
{
    if (!b->frozen) m1_ctrl_rx(&b->ctrl, bytes, len, b->now_us);
}

void bench_step_ms(m1_bench_t *b)
{
    b->tx_len = 0;
    for (int i = 0; i < 10; i++) {
        float power = b->ctrl.out.bottom_enable ? b->ctrl.out.bottom_pm : 0.0f;
        m1_sim_step(&b->sim, power, b->now_us, 100u, on_pulse, b);
        b->now_us += 100u;
    }
    if (b->frozen) return;
    m1_ctrl_tick(&b->ctrl, b->now_us);
    if (b->ctrl.out.heartbeat != b->hb_prev) {
        b->hb_prev = b->ctrl.out.heartbeat;
        b->hb_edges++;
        b->hb_last_edge_us = b->now_us;
    }
    uint8_t frame[CT_MAX_FRAME];
    uint32_t n = m1_ctrl_fan_state(&b->ctrl, frame, b->now_us);
    if (n) {
        if (b->tx_len + n <= sizeof(b->tx)) {
            memcpy(b->tx + b->tx_len, frame, n);
            b->tx_len += n;
        }
        ct_frame_t f;
        for (uint32_t i = 0; i < n; i++) {
            if (ct_decoder_feed(&b->m3_dec, frame[i], &f) && f.type == CT_FAN_STATE &&
                ct_unpack_fan_state(f.payload, f.len, &b->fs)) {
                if (b->have_fs) {
                    uint32_t gap = b->now_us - b->fs_last_us;
                    if (gap > b->fs_max_gap_us) b->fs_max_gap_us = gap;
                }
                b->have_fs = true;
                b->fs_last_us = b->now_us;
                b->fs_count++;
            }
        }
    }
}

bool bench_rearm(m1_bench_t *b)
{
    for (int ms = 0; ms < 50; ms++) {
        if (ms % 10 == 0) bench_cmd(b, 0, 0, CT_FCMD_REARM, NULL);
        bench_step_ms(b);
        if (b->ctrl.state == M1_ARMED) return true;
    }
    return false;
}

void bench_run_cmd(m1_bench_t *b, uint16_t rpm, uint8_t top, uint32_t ms)
{
    for (uint32_t i = 0; i < ms; i++) {
        if (i % 10 == 0) bench_cmd(b, rpm, top, CT_FCMD_ENABLE, NULL);
        bench_step_ms(b);
    }
}

void bench_metric(const char *req, const char *what, double value, double limit, const char *op, const char *unit)
{
    const char *path = getenv("M1_METRICS_FILE");
    if (!path || !*path) return;
    FILE *f = fopen(path, "a");
    if (!f) return;
    fprintf(f, "{\"req\":\"%s\",\"what\":\"%s\",\"value\":%.6g,\"limit\":%.6g,\"op\":\"%s\",\"unit\":\"%s\"}\n", req, what,
            value, limit, op, unit);
    fclose(f);
}
