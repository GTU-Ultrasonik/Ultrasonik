#include "m1_contract.h"

#include <string.h>

uint16_t ct_crc16(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)data[i] << 8;
        for (int b = 0; b < 8; b++)
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
    }
    return crc;
}

static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

size_t ct_encode_frame(uint8_t *out, uint8_t type, uint32_t session, uint32_t seq,
                       const uint8_t *payload, uint8_t len)
{
    if (!out || (len && !payload)) return 0;
    out[0] = CT_START0;
    out[1] = CT_START1;
    out[2] = type;
    out[3] = len;
    put32(&out[4], session);
    put32(&out[8], seq);
    if (len) memcpy(&out[12], payload, len);
    put16(&out[12 + len], ct_crc16(&out[2], CT_HEADER_LEN + len));
    return 2u + CT_HEADER_LEN + len + 2u;
}

enum { S_START0 = 0, S_START1, S_HEAD, S_BODY };

void ct_decoder_init(ct_decoder_t *d)
{
    memset(d, 0, sizeof(*d));
    d->state = S_START0;
}

/* The longest message on this link. Without this limit a length byte changed by noise makes the decoder swallow up to
 * 267 bytes with all good frames in them: longer than the 98 ms after which M1 switches the motor off. */
#define LONGEST_PAYLOAD CT_FAN_STATE_LEN

bool ct_decoder_feed(ct_decoder_t *d, uint8_t byte, ct_frame_t *out)
{
    switch (d->state) {
    case S_START0:
        if (byte == CT_START0) d->state = S_START1;
        return false;
    case S_START1:
        if (byte == CT_START1) { d->state = S_HEAD; d->pos = 0; }
        else d->state = (byte == CT_START0) ? S_START1 : S_START0;
        return false;
    case S_HEAD:
        d->buf[d->pos++] = byte;
        if (d->pos == 2u && byte > LONGEST_PAYLOAD) {
            d->crc_errors++;
            d->state = byte == CT_START0 ? S_START1 : S_START0;
            return false;
        }
        if (d->pos == CT_HEADER_LEN) {
            d->need = (uint16_t)(CT_HEADER_LEN + d->buf[1] + 2u);
            d->state = S_BODY;
        }
        return false;
    case S_BODY:
    default:
        d->buf[d->pos++] = byte;
        if (d->pos < d->need) return false;
        d->state = S_START0;
        {
            uint8_t len = d->buf[1];
            if (ct_crc16(d->buf, CT_HEADER_LEN + len) != get16(&d->buf[CT_HEADER_LEN + len])) {
                d->crc_errors++;
                return false;
            }
            out->type = d->buf[0];
            out->len = len;
            out->session = get32(&d->buf[2]);
            out->seq = get32(&d->buf[6]);
            memcpy(out->payload, &d->buf[CT_HEADER_LEN], len);
            d->frames_ok++;
            return true;
        }
    }
}

ct_seq_result_t ct_seq_accept(ct_seq_track_t *t, uint32_t session, uint32_t seq)
{
    if (!t->have || session != t->session) {
        t->have = true;
        t->session = session;
        t->last_seq = seq;
        return CT_SEQ_NEW_SESSION;
    }
    if (seq <= t->last_seq) return CT_SEQ_OLD;
    t->last_seq = seq;
    return CT_SEQ_NEW;
}

uint8_t ct_pack_fan_cmd(uint8_t *p, const ct_fan_cmd_t *m)
{
    put16(&p[0], m->bottom_rpm);
    p[2] = m->top_level;
    p[3] = m->flags;
    return CT_FAN_CMD_LEN;
}

bool ct_unpack_fan_cmd(const uint8_t *p, uint8_t len, ct_fan_cmd_t *m)
{
    if (len != CT_FAN_CMD_LEN) return false;
    m->bottom_rpm = get16(&p[0]);
    m->top_level = p[2];
    m->flags = p[3];
    return true;
}

uint8_t ct_pack_fan_config(uint8_t *p, const ct_fan_config_t *m)
{
    put16(&p[0], m->kp_x1000);
    put16(&p[2], m->ki_x1000);
    put16(&p[4], m->rate_rpm_s);
    put16(&p[6], m->power_limit_pm);
    return CT_FAN_CONFIG_LEN;
}

bool ct_unpack_fan_config(const uint8_t *p, uint8_t len, ct_fan_config_t *m)
{
    if (len != CT_FAN_CONFIG_LEN) return false;
    m->kp_x1000 = get16(&p[0]);
    m->ki_x1000 = get16(&p[2]);
    m->rate_rpm_s = get16(&p[4]);
    m->power_limit_pm = get16(&p[6]);
    return true;
}

uint8_t ct_pack_fan_state(uint8_t *p, const ct_fan_state_t *m)
{
    put16(&p[0], m->bottom_rpm);
    put16(&p[2], m->bottom_power_pm);
    put16(&p[4], m->top_power_pm);
    p[6] = m->state;
    p[7] = m->fault_code;
    put32(&p[8], m->echo_seq);
    return CT_FAN_STATE_LEN;
}

bool ct_unpack_fan_state(const uint8_t *p, uint8_t len, ct_fan_state_t *m)
{
    if (len != CT_FAN_STATE_LEN) return false;
    m->bottom_rpm = get16(&p[0]);
    m->bottom_power_pm = get16(&p[2]);
    m->top_power_pm = get16(&p[4]);
    m->state = p[6];
    m->fault_code = p[7];
    m->echo_seq = get32(&p[8]);
    return true;
}

bool ct_unpack_sim_ctrl(const uint8_t *p, uint8_t len, ct_sim_ctrl_t *m)
{
    if (len != CT_SIM_CTRL_LEN) return false;
    m->flags = p[0];
    return true;
}
