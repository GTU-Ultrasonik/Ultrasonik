#include "hil_rig.h"

#include <math.h>
#include <string.h>
#include <time.h>

/* ---------------- random numbers */

void hil_rng_seed(hil_rng_t *r, uint64_t seed)
{
    r->s = seed ? seed : 0x9E3779B97F4A7C15ull;
}

static uint64_t next_u64(hil_rng_t *r)
{
    r->s ^= r->s >> 12;
    r->s ^= r->s << 25;
    r->s ^= r->s >> 27;
    return r->s * 0x2545F4914F6CDD1Dull;
}

double hil_rng_uniform(hil_rng_t *r) { return (double)(next_u64(r) >> 11) * (1.0 / 9007199254740992.0); }

double hil_rng_gauss(hil_rng_t *r)
{
    double u = 1.0 - hil_rng_uniform(r); /* (0, 1] */
    double v = hil_rng_uniform(r);
    return sqrt(-2.0 * log(u)) * cos(6.283185307179586 * v);
}

uint32_t hil_new_session(void)
{
    static hil_rng_t r;
    static bool seeded;
    if (!seeded) {
        int stack_marker;
        hil_rng_seed(&r, (uint64_t)time(NULL) ^ ((uint64_t)clock() << 20) ^ (uint64_t)(uintptr_t)&stack_marker);
        seeded = true;
    }
    uint32_t s;
    do s = (uint32_t)(next_u64(&r) >> 32);
    while (s == 0);
    return s;
}

/* ---------------- M1 stand-in */

void hil_m1_inject_fault(hil_m1_t *m, uint8_t code)
{
    m->fault_latched = true;
    m->fault_code = code;
    m->state = M1_FAULT;
    m->enabled = false;
    m->rpm_cmd = 0.0f;
}

void hil_m1_press_estop(hil_m1_t *m)
{
    m->estop_pressed = true;
    m->state = M1_ESTOP;
    m->enabled = false;
    m->rpm_cmd = 0.0f;
}

void hil_m1_clear(hil_m1_t *m)
{
    m->fault_latched = m->estop_pressed = false;
    m->fault_code = 0;
    if (m->state == M1_ESTOP) m->state = M1_OFF;
}

static void m1_on_fan_cmd(hil_m1_t *m, const ct_frame_t *f, double now)
{
    ct_fan_cmd_t c;
    if (ct_seq_accept(&m->seq, f->session, f->seq) == CT_SEQ_OLD) return; /* repeats never count */
    if (!ct_unpack_fan_cmd(f->payload, f->len, &c)) return;
    m->requested_rpm = c.bottom_rpm;
    m->cmds++;
    m->board_enable = (c.flags & CT_FCMD_ENABLE) != 0; /* the board's own decision, whatever M1 does */
    m->have_cmd = true;
    m->last_cmd_t = now;
    m->last_seq = f->seq;
    if (m->estop_pressed || m->fault_latched) {
        m->enabled = false;
        m->rpm_cmd = 0.0f;
        return;
    }
    if ((c.flags & CT_FCMD_REARM) && (m->state == M1_OFF || m->state == M1_FAULT)) m->state = M1_ARMED;
    m->enabled = (c.flags & CT_FCMD_ENABLE) && (m->state == M1_ARMED || m->state == M1_RUN);
    if (m->enabled) m->state = M1_RUN;
    else if (m->state == M1_RUN) m->state = M1_ARMED;
    m->rpm_cmd = m->enabled ? (float)c.bottom_rpm : 0.0f;
}

static void m1_tick(hil_m1_t *m, double now)
{
    if (m->have_cmd && now - m->last_cmd_t > HIL_M1_LINK_TIMEOUT_S) {
        if (m->state == M1_ARMED || m->state == M1_RUN) m->state = M1_OFF; /* lost link: off until re-armed */
        m->enabled = false;
        m->rpm_cmd = 0.0f;
    }
}

/* ---------------- the rig */

void hil_rig_init(hil_rig_t *r, const m3_plant_params_t *p, double noise_mm, double drop, double delay_s,
                  uint64_t seed)
{
    memset(r, 0, sizeof *r);
    m3_plant_init(&r->plant, p);
    r->m1.state = M1_OFF;
    r->m1.requested_rpm = -1;
    hil_rng_seed(&r->rng, seed);
    r->noise_mm = noise_mm;
    r->drop = drop;
    r->delay_s = delay_s;
    ct_decoder_init(&r->dec);
    r->m2_session = hil_new_session(); /* a restarted sender always has a new session */
    r->m1_session = hil_new_session();
    r->camera = HIL_CAM_OK;
    r->fan_state_on = true;
    m2si_init(&r->m2f);
}

static long lround_half_even(double x) /* halves to the even number */
{
    double f = floor(x), d = x - f;
    long n = (long)f;
    if (d > 0.5 || (d == 0.5 && (n & 1))) n++;
    return n;
}

static int16_t clamp16(long v) { return (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v); }

void hil_rig_step(hil_rig_t *r, double now, double dt, const uint8_t *from_board, size_t n,
                  uint8_t *usb, size_t *usb_n, uint8_t *m1, size_t *m1_n)
{
    *usb_n = *m1_n = 0;
    for (double left = dt; left > 0.0; left -= 0.002) { /* a real run's steps can be long: the model needs short ones */
        if (r->real_m1) r->plant.rpm = r->real_rpm;
        m3_plant_step(&r->plant, r->real_m1 ? r->real_rpm : r->m1.rpm_cmd, (float)(left < 0.002 ? left : 0.002));
    }
    r->hist_t[r->hist_head % HIL_HISTORY] = now;
    r->hist_h[r->hist_head % HIL_HISTORY] = r->plant.h_mm;
    r->hist_head++;
    if (r->hist_head - r->hist_tail > HIL_HISTORY) r->hist_tail = r->hist_head - HIL_HISTORY;

    ct_frame_t f;
    for (size_t i = 0; i < n; i++)
        for (bool got = ct_decoder_feed(&r->dec, from_board[i], &f); got; got = ct_decoder_poll(&r->dec, &f))
            if (f.type == CT_FAN_CMD) m1_on_fan_cmd(&r->m1, &f, now);
    m1_tick(&r->m1, now);

    if (now >= r->next_frame) { /* M2: 60 fps, delayed, noisy */
        r->next_frame += 1.0 / 60.0;
        /* the newest sample at least delay_s old */
        int64_t seen = -1;
        while (r->hist_tail < r->hist_head && r->hist_t[r->hist_tail % HIL_HISTORY] <= now - r->delay_s) {
            seen = (int64_t)r->hist_tail;
            r->hist_tail++;
        }
        if (seen >= 0) r->hist_tail = (uint64_t)seen;
        if (r->camera != HIL_CAM_OFF && seen >= 0 && hil_rng_uniform(&r->rng) >= r->drop) {
            double seen_t = r->hist_t[seen % HIL_HISTORY];
            double h = r->hist_h[seen % HIL_HISTORY] + r->noise_mm * hil_rng_gauss(&r->rng);
            float hf = m2si_update(&r->m2f, (float)h, r->frame_no, (float)r->delay_s);
            ct_height_t m;
            m.raw_mm = clamp16(lround_half_even(h));
            m.filt_mm = clamp16(lround_half_even(hf));
            m.vel_mm_s = clamp16(lround_half_even(r->m2f.v));
            m.flags = CT_HFLAG_RAW_VALID | CT_HFLAG_FILT_VALID;
            if (r->camera == HIL_CAM_BRIDGED) /* the filter predicts, no real measurement behind it */
                m.flags = CT_HFLAG_FILT_VALID | CT_HFLAG_BRIDGED;
            m.frame_no = r->frame_no;
            m.capture_us = (uint64_t)(seen_t * 1e6);
            m.fps_x10 = 600;
            uint8_t payload[CT_MAX_PAYLOAD];
            uint8_t len = ct_pack_height(payload, &m);
            if (r->camera == HIL_CAM_REPEATED && r->have_real_payload) {
                memcpy(payload, r->last_real_payload, r->last_real_len); /* fresh sequence, stale frame */
                len = r->last_real_len;
            } else if (r->camera == HIL_CAM_OK) {
                r->have_real_rx = true;
                r->last_real_rx_s = now;
                memcpy(r->last_real_payload, payload, len);
                r->last_real_len = len;
                r->have_real_payload = true;
            }
            ct_height_t sent;
            if (ct_unpack_height(payload, len, &sent)) {
                r->have_meas = true;
                r->last_meas = sent.filt_mm;
            }
            *usb_n = ct_encode_frame(usb, CT_HEIGHT, r->m2_session, r->frame_no, payload, len);
        }
        r->frame_no++;
    }

    if (now >= r->next_fs && r->fan_state_on) { /* M1: fan_state 100 Hz */
        r->next_fs += 0.010;
        ct_fan_state_t s = {(uint16_t)r->plant.rpm, 0, 0, r->m1.state, r->m1.fault_code, r->m1.last_seq};
        uint8_t payload[CT_FAN_STATE_LEN];
        uint8_t len = ct_pack_fan_state(payload, &s);
        *m1_n = ct_encode_frame(m1, CT_FAN_STATE, r->m1_session, r->fs_seq++, payload, len);
        r->have_fs_rx = true;
        r->last_fan_state_rx_s = now;
    }
}
