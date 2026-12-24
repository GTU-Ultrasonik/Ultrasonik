/*
 * Ultrasonik shared message contract - serial frames (C99 / C++11, header only).
 *
 * Contract version 1.2.0 (1.1.0: game_out for the zone game, 7 bytes; 1.2.0: M1 fault code 7
 * new_session, and the M1-local fan_cmd BENCH flag and SIM_CTRL frame recorded). Written by hand from schemas/contract.json and checked
 * against test_vectors/vectors.json, the same vectors the Python module passes,
 * so both implementations produce and accept exactly the same bytes (R5.1).
 *
 * Frame: A5 5A | type u8 | len u8 | session u32 | seq u32 | payload | crc u16
 * All multi-byte fields little-endian. CRC-16/CCITT-FALSE (poly 0x1021, init
 * 0xFFFF, no reflection, xorout 0) over type..payload; check("123456789") = 0x29B1.
 *
 * The payload layouts are the ones M3 has been running since its first HIL tests,
 * made official here; the byte layout is identical to M3's m3_contract.h.
 *
 * No hardware calls, no allocation; every function is static inline, so the
 * header is simply included from C or C++:
 *     #include "ultrasonik_contract.h"
 */
#ifndef ULTRASONIK_CONTRACT_H
#define ULTRASONIK_CONTRACT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UC_CONTRACT_VERSION "1.2.0"

#define UC_START0 0xA5u
#define UC_START1 0x5Au
#define UC_HEADER_LEN 10u /* type, len, session, seq */
#define UC_MAX_PAYLOAD 255u
#define UC_MAX_FRAME (2u + UC_HEADER_LEN + UC_MAX_PAYLOAD + 2u)
#define UC_BAUD 115200ul

/* ---- message types ---- */
enum {
    UC_HEIGHT = 0x01,     /* M2 -> M3 */
    UC_FAN_CMD = 0x10,    /* M3 -> M1 */
    UC_FAN_CONFIG = 0x11, /* M3 -> M1 */
    UC_FAN_STATE = 0x12,  /* M1 -> M3 */
    UC_GAME_IN = 0x20,    /* M3 -> game board */
    UC_GAME_OUT = 0x21,   /* game board -> M3 */
    UC_SIM_CTRL = 0x7F    /* M1-local: test tool -> simulated-blower builds only; never from M3 */
};

/* ---- timeouts (ms), fixed safety values: never changed by a message ---- */
#define UC_T_M3_NO_REAL_HEIGHT_MS 200u
#define UC_T_M1_NO_FAN_CMD_MS 100u
#define UC_T_M3_NO_FAN_STATE_MS 100u
#define UC_T_GAME_NO_GAME_IN_MS 200u

/* ---- enums ---- */
enum { UC_M1_OFF = 0, UC_M1_ARMED, UC_M1_RUN, UC_M1_FAULT, UC_M1_ESTOP };
enum {
    UC_M1F_NONE = 0, UC_M1F_LINK_LOST, UC_M1F_NO_SPEED_AT_START, UC_M1F_SPEED_SIGNAL_LOST,
    UC_M1F_ESTOP, UC_M1F_POWER_UP, UC_M1F_INTERNAL,
    UC_M1F_NEW_SESSION /* 1.2.0: M3 restarted (new session) while M1 was armed or running */
};
enum { UC_GAME_WAITING = 0, UC_GAME_COUNTDOWN, UC_GAME_PLAYING, UC_GAME_PAUSED, UC_GAME_OVER };

/* ---- payloads ---- */
#define UC_HFLAG_RAW_VALID 0x01u
#define UC_HFLAG_FILT_VALID 0x02u
#define UC_HFLAG_BRIDGED 0x04u

typedef struct {
    int16_t raw_mm;
    int16_t filt_mm;
    int16_t vel_mm_s;
    uint8_t flags; /* UC_HFLAG_* */
    uint32_t frame_no;
    uint64_t capture_us; /* camera clock */
    uint16_t fps_x10;
} uc_height_t;
#define UC_HEIGHT_LEN 21u

#define UC_FCMD_ENABLE 0x01u
#define UC_FCMD_REARM 0x02u
#define UC_FCMD_BENCH 0x04u /* M1-local (characterization tool only): bottom_rpm carries power, per mille */

typedef struct {
    uint16_t bottom_rpm;
    uint8_t top_level; /* 0..3 */
    uint8_t flags;     /* UC_FCMD_* */
} uc_fan_cmd_t;
#define UC_FAN_CMD_LEN 4u

typedef struct {
    uint16_t kp_x1000;
    uint16_t ki_x1000;
    uint16_t rate_rpm_s;
    uint16_t power_limit_pm;
} uc_fan_config_t;
#define UC_FAN_CONFIG_LEN 8u

typedef struct {
    uint16_t bottom_rpm;
    uint16_t bottom_power_pm;
    uint16_t top_power_pm;
    uint8_t state;      /* UC_M1_* */
    uint8_t fault_code; /* UC_M1F_* */
    uint32_t echo_seq;
} uc_fan_state_t;
#define UC_FAN_STATE_LEN 12u

#define UC_BALL_INVALID INT16_MIN
typedef struct {
    int16_t ball_mm; /* UC_BALL_INVALID = no valid height */
    int16_t range_lo_mm;
    int16_t range_hi_mm;
    uint8_t game_enabled;
    uint8_t obstacle_speed; /* unused since 1.1.0 (zone game); kept so the layout does not change */
} uc_game_in_t;
#define UC_GAME_IN_LEN 8u

/* Zone game (1.1.0): the player holds the ball between two lit strips with the knob. */
#define UC_GAME_ZONES 6u
typedef struct {
    uint8_t zone;     /* target zone 0..5, 0 = lowest */
    uint8_t in_zone;  /* 1 = the ball is inside the target zone now */
    uint8_t phase;    /* UC_GAME_* */
    uint16_t score;   /* zones held */
    uint16_t knob_pm; /* player's blower setting 0..1000; 0 outside "playing" */
} uc_game_out_t;
#define UC_GAME_OUT_LEN 7u

/* M1-local test frame for the simulated-blower firmware (1.2.0); M3 never sends it */
#define UC_SIM_ESTOP 0x01u     /* E-stop pressed */
#define UC_SIM_NO_SIGNAL 0x02u /* speed wire cut: no pulses */
#define UC_SIM_STALL 0x04u     /* rotor blocked: no speed */
#define UC_SIM_FREEZE 0x08u    /* firmware hangs (watchdog test) */
typedef struct {
    uint8_t flags; /* UC_SIM_* */
} uc_sim_ctrl_t;
#define UC_SIM_CTRL_LEN 1u

/* ---- little-endian helpers ---- */
static inline void uc_put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static inline void uc_put32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static inline void uc_put64(uint8_t *p, uint64_t v)
{
    for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i));
}
static inline uint16_t uc_get16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static inline uint32_t uc_get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline uint64_t uc_get64(const uint8_t *p)
{
    uint64_t v = 0;
    for (int i = 7; i >= 0; i--) v = (v << 8) | p[i];
    return v;
}

/* ---- CRC ---- */
/* Table-driven: one lookup per byte instead of eight shift/xor steps (the table is 512 bytes
 * of constant data, in flash on the boards). Define UC_CRC_BITWISE for the smallest code. */
static inline uint16_t uc_crc16(const uint8_t *data, size_t len)
{
#ifndef UC_CRC_BITWISE
    static const uint16_t T[256] = {
        0x0000u, 0x1021u, 0x2042u, 0x3063u, 0x4084u, 0x50A5u, 0x60C6u, 0x70E7u,
        0x8108u, 0x9129u, 0xA14Au, 0xB16Bu, 0xC18Cu, 0xD1ADu, 0xE1CEu, 0xF1EFu,
        0x1231u, 0x0210u, 0x3273u, 0x2252u, 0x52B5u, 0x4294u, 0x72F7u, 0x62D6u,
        0x9339u, 0x8318u, 0xB37Bu, 0xA35Au, 0xD3BDu, 0xC39Cu, 0xF3FFu, 0xE3DEu,
        0x2462u, 0x3443u, 0x0420u, 0x1401u, 0x64E6u, 0x74C7u, 0x44A4u, 0x5485u,
        0xA56Au, 0xB54Bu, 0x8528u, 0x9509u, 0xE5EEu, 0xF5CFu, 0xC5ACu, 0xD58Du,
        0x3653u, 0x2672u, 0x1611u, 0x0630u, 0x76D7u, 0x66F6u, 0x5695u, 0x46B4u,
        0xB75Bu, 0xA77Au, 0x9719u, 0x8738u, 0xF7DFu, 0xE7FEu, 0xD79Du, 0xC7BCu,
        0x48C4u, 0x58E5u, 0x6886u, 0x78A7u, 0x0840u, 0x1861u, 0x2802u, 0x3823u,
        0xC9CCu, 0xD9EDu, 0xE98Eu, 0xF9AFu, 0x8948u, 0x9969u, 0xA90Au, 0xB92Bu,
        0x5AF5u, 0x4AD4u, 0x7AB7u, 0x6A96u, 0x1A71u, 0x0A50u, 0x3A33u, 0x2A12u,
        0xDBFDu, 0xCBDCu, 0xFBBFu, 0xEB9Eu, 0x9B79u, 0x8B58u, 0xBB3Bu, 0xAB1Au,
        0x6CA6u, 0x7C87u, 0x4CE4u, 0x5CC5u, 0x2C22u, 0x3C03u, 0x0C60u, 0x1C41u,
        0xEDAEu, 0xFD8Fu, 0xCDECu, 0xDDCDu, 0xAD2Au, 0xBD0Bu, 0x8D68u, 0x9D49u,
        0x7E97u, 0x6EB6u, 0x5ED5u, 0x4EF4u, 0x3E13u, 0x2E32u, 0x1E51u, 0x0E70u,
        0xFF9Fu, 0xEFBEu, 0xDFDDu, 0xCFFCu, 0xBF1Bu, 0xAF3Au, 0x9F59u, 0x8F78u,
        0x9188u, 0x81A9u, 0xB1CAu, 0xA1EBu, 0xD10Cu, 0xC12Du, 0xF14Eu, 0xE16Fu,
        0x1080u, 0x00A1u, 0x30C2u, 0x20E3u, 0x5004u, 0x4025u, 0x7046u, 0x6067u,
        0x83B9u, 0x9398u, 0xA3FBu, 0xB3DAu, 0xC33Du, 0xD31Cu, 0xE37Fu, 0xF35Eu,
        0x02B1u, 0x1290u, 0x22F3u, 0x32D2u, 0x4235u, 0x5214u, 0x6277u, 0x7256u,
        0xB5EAu, 0xA5CBu, 0x95A8u, 0x8589u, 0xF56Eu, 0xE54Fu, 0xD52Cu, 0xC50Du,
        0x34E2u, 0x24C3u, 0x14A0u, 0x0481u, 0x7466u, 0x6447u, 0x5424u, 0x4405u,
        0xA7DBu, 0xB7FAu, 0x8799u, 0x97B8u, 0xE75Fu, 0xF77Eu, 0xC71Du, 0xD73Cu,
        0x26D3u, 0x36F2u, 0x0691u, 0x16B0u, 0x6657u, 0x7676u, 0x4615u, 0x5634u,
        0xD94Cu, 0xC96Du, 0xF90Eu, 0xE92Fu, 0x99C8u, 0x89E9u, 0xB98Au, 0xA9ABu,
        0x5844u, 0x4865u, 0x7806u, 0x6827u, 0x18C0u, 0x08E1u, 0x3882u, 0x28A3u,
        0xCB7Du, 0xDB5Cu, 0xEB3Fu, 0xFB1Eu, 0x8BF9u, 0x9BD8u, 0xABBBu, 0xBB9Au,
        0x4A75u, 0x5A54u, 0x6A37u, 0x7A16u, 0x0AF1u, 0x1AD0u, 0x2AB3u, 0x3A92u,
        0xFD2Eu, 0xED0Fu, 0xDD6Cu, 0xCD4Du, 0xBDAAu, 0xAD8Bu, 0x9DE8u, 0x8DC9u,
        0x7C26u, 0x6C07u, 0x5C64u, 0x4C45u, 0x3CA2u, 0x2C83u, 0x1CE0u, 0x0CC1u,
        0xEF1Fu, 0xFF3Eu, 0xCF5Du, 0xDF7Cu, 0xAF9Bu, 0xBFBAu, 0x8FD9u, 0x9FF8u,
        0x6E17u, 0x7E36u, 0x4E55u, 0x5E74u, 0x2E93u, 0x3EB2u, 0x0ED1u, 0x1EF0u,
    };
    uint16_t crc = 0xFFFFu;
    for (size_t i = 0; i < len; i++) crc = (uint16_t)((crc << 8) ^ T[(uint8_t)((crc >> 8) ^ data[i])]);
    return crc;
#else
    uint16_t crc = 0xFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)((uint16_t)data[i] << 8);
        for (int b = 0; b < 8; b++)
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
    }
    return crc;
#endif
}

/* ---- framing ---- */
/* Encodes one frame into out (size >= UC_MAX_FRAME). Returns the total length, 0 on error. */
static inline size_t uc_encode_frame(uint8_t *out, uint8_t type, uint32_t session, uint32_t seq,
                                     const uint8_t *payload, uint8_t len)
{
    if (!out || (len && !payload)) return 0;
    out[0] = UC_START0;
    out[1] = UC_START1;
    out[2] = type;
    out[3] = len;
    uc_put32(&out[4], session);
    uc_put32(&out[8], seq);
    if (len) memcpy(&out[12], payload, len);
    uc_put16(&out[12 + len], uc_crc16(&out[2], UC_HEADER_LEN + len));
    return 2u + UC_HEADER_LEN + len + 2u;
}

typedef struct {
    uint8_t type;
    uint8_t len;
    uint32_t session;
    uint32_t seq;
    uint8_t payload[UC_MAX_PAYLOAD];
} uc_frame_t;

/*
 * Streaming decoder with the same behaviour as the Python Decoder: it searches
 * for A5 5A, waits for the whole frame, and drops a frame with a wrong CRC; the
 * search then restarts ONE byte after that frame's start, so a corrupted length
 * byte cannot swallow the good frames that follow.
 *
 *   uc_decoder_feed(d, byte, &f)  - add one byte; true when a frame is ready in f
 *   uc_decoder_poll(d, &f)        - call again (without a byte) while it returns true,
 *                                   to drain frames already buffered (rare)
 */
#define UC_DEC_BUF (2u * UC_MAX_FRAME)
typedef struct {
    uint8_t buf[UC_DEC_BUF];
    uint16_t n;
    uint32_t crc_errors;
    uint32_t frames_ok;
    uint32_t overflows;
} uc_decoder_t;

static inline void uc_decoder_init(uc_decoder_t *d) { memset(d, 0, sizeof(*d)); }

static inline void uc__drop(uc_decoder_t *d, uint16_t k)
{
    if (k >= d->n) { d->n = 0; return; }
    memmove(d->buf, d->buf + k, (size_t)(d->n - k));
    d->n = (uint16_t)(d->n - k);
}

static inline bool uc_decoder_poll(uc_decoder_t *d, uc_frame_t *out)
{
    for (;;) {
        uint16_t i = 0;
        while (i + 1u < d->n && !(d->buf[i] == UC_START0 && d->buf[i + 1u] == UC_START1)) i++;
        if (i + 1u >= d->n) { /* no start pair: keep a trailing A5 only */
            if (d->n && d->buf[d->n - 1u] == UC_START0) { d->buf[0] = UC_START0; d->n = 1; }
            else d->n = 0;
            return false;
        }
        uc__drop(d, i);
        if (d->n < 2u + UC_HEADER_LEN) return false;
        uint8_t len = d->buf[3];
        uint16_t total = (uint16_t)(2u + UC_HEADER_LEN + len + 2u);
        if (d->n < total) return false;
        uint16_t crc_rx = uc_get16(&d->buf[total - 2u]);
        if (uc_crc16(&d->buf[2], (size_t)UC_HEADER_LEN + len) != crc_rx) {
            d->crc_errors++;
            uc__drop(d, 1);
            continue;
        }
        out->type = d->buf[2];
        out->len = len;
        out->session = uc_get32(&d->buf[4]);
        out->seq = uc_get32(&d->buf[8]);
        if (len) memcpy(out->payload, &d->buf[12], len);
        d->frames_ok++;
        uc__drop(d, total);
        return true;
    }
}

static inline bool uc_decoder_feed(uc_decoder_t *d, uint8_t byte, uc_frame_t *out)
{
    if (d->n >= UC_DEC_BUF) { /* cannot happen with a correct poll loop; stay safe */
        d->overflows++;
        uc__drop(d, 1);
    }
    d->buf[d->n++] = byte;
    return uc_decoder_poll(d, out);
}

/* ---- sequence / session tracking (one tracker per sender, per receiver) ---- */
typedef struct {
    bool have;
    uint32_t session;
    uint32_t last_seq;
} uc_seq_track_t;

typedef enum { UC_SEQ_OLD = 0, UC_SEQ_NEW = 1, UC_SEQ_NEW_SESSION = 2 } uc_seq_result_t;

/* A frame counts only if it is newer than the last one in the same session, or
 * from a new session (sender restarted). An OLD frame must never refresh a timeout. */
static inline uc_seq_result_t uc_seq_accept(uc_seq_track_t *t, uint32_t session, uint32_t seq)
{
    if (!t->have || session != t->session) {
        t->have = true;
        t->session = session;
        t->last_seq = seq;
        return UC_SEQ_NEW_SESSION;
    }
    if (seq <= t->last_seq) return UC_SEQ_OLD;
    t->last_seq = seq;
    return UC_SEQ_NEW;
}

/* ---- payload pack / unpack: pack returns bytes written; unpack false on a wrong length ---- */
static inline uint8_t uc_pack_height(uint8_t *p, const uc_height_t *m)
{
    uc_put16(&p[0], (uint16_t)m->raw_mm);
    uc_put16(&p[2], (uint16_t)m->filt_mm);
    uc_put16(&p[4], (uint16_t)m->vel_mm_s);
    p[6] = m->flags;
    uc_put32(&p[7], m->frame_no);
    uc_put64(&p[11], m->capture_us);
    uc_put16(&p[19], m->fps_x10);
    return UC_HEIGHT_LEN;
}
static inline bool uc_unpack_height(const uint8_t *p, uint8_t len, uc_height_t *m)
{
    if (len != UC_HEIGHT_LEN) return false;
    m->raw_mm = (int16_t)uc_get16(&p[0]);
    m->filt_mm = (int16_t)uc_get16(&p[2]);
    m->vel_mm_s = (int16_t)uc_get16(&p[4]);
    m->flags = p[6];
    m->frame_no = uc_get32(&p[7]);
    m->capture_us = uc_get64(&p[11]);
    m->fps_x10 = uc_get16(&p[19]);
    return true;
}

static inline uint8_t uc_pack_fan_cmd(uint8_t *p, const uc_fan_cmd_t *m)
{
    uc_put16(&p[0], m->bottom_rpm);
    p[2] = m->top_level;
    p[3] = m->flags;
    return UC_FAN_CMD_LEN;
}
static inline bool uc_unpack_fan_cmd(const uint8_t *p, uint8_t len, uc_fan_cmd_t *m)
{
    if (len != UC_FAN_CMD_LEN) return false;
    m->bottom_rpm = uc_get16(&p[0]);
    m->top_level = p[2];
    m->flags = p[3];
    return true;
}

static inline uint8_t uc_pack_fan_config(uint8_t *p, const uc_fan_config_t *m)
{
    uc_put16(&p[0], m->kp_x1000);
    uc_put16(&p[2], m->ki_x1000);
    uc_put16(&p[4], m->rate_rpm_s);
    uc_put16(&p[6], m->power_limit_pm);
    return UC_FAN_CONFIG_LEN;
}
static inline bool uc_unpack_fan_config(const uint8_t *p, uint8_t len, uc_fan_config_t *m)
{
    if (len != UC_FAN_CONFIG_LEN) return false;
    m->kp_x1000 = uc_get16(&p[0]);
    m->ki_x1000 = uc_get16(&p[2]);
    m->rate_rpm_s = uc_get16(&p[4]);
    m->power_limit_pm = uc_get16(&p[6]);
    return true;
}

static inline uint8_t uc_pack_fan_state(uint8_t *p, const uc_fan_state_t *m)
{
    uc_put16(&p[0], m->bottom_rpm);
    uc_put16(&p[2], m->bottom_power_pm);
    uc_put16(&p[4], m->top_power_pm);
    p[6] = m->state;
    p[7] = m->fault_code;
    uc_put32(&p[8], m->echo_seq);
    return UC_FAN_STATE_LEN;
}
static inline bool uc_unpack_fan_state(const uint8_t *p, uint8_t len, uc_fan_state_t *m)
{
    if (len != UC_FAN_STATE_LEN) return false;
    m->bottom_rpm = uc_get16(&p[0]);
    m->bottom_power_pm = uc_get16(&p[2]);
    m->top_power_pm = uc_get16(&p[4]);
    m->state = p[6];
    m->fault_code = p[7];
    m->echo_seq = uc_get32(&p[8]);
    return true;
}

static inline uint8_t uc_pack_game_in(uint8_t *p, const uc_game_in_t *m)
{
    uc_put16(&p[0], (uint16_t)m->ball_mm);
    uc_put16(&p[2], (uint16_t)m->range_lo_mm);
    uc_put16(&p[4], (uint16_t)m->range_hi_mm);
    p[6] = m->game_enabled;
    p[7] = m->obstacle_speed;
    return UC_GAME_IN_LEN;
}
static inline bool uc_unpack_game_in(const uint8_t *p, uint8_t len, uc_game_in_t *m)
{
    if (len != UC_GAME_IN_LEN) return false;
    m->ball_mm = (int16_t)uc_get16(&p[0]);
    m->range_lo_mm = (int16_t)uc_get16(&p[2]);
    m->range_hi_mm = (int16_t)uc_get16(&p[4]);
    m->game_enabled = p[6];
    m->obstacle_speed = p[7];
    return true;
}

static inline uint8_t uc_pack_game_out(uint8_t *p, const uc_game_out_t *m)
{
    p[0] = m->zone;
    p[1] = m->in_zone;
    p[2] = m->phase;
    uc_put16(&p[3], m->score);
    uc_put16(&p[5], m->knob_pm);
    return UC_GAME_OUT_LEN;
}
static inline bool uc_unpack_game_out(const uint8_t *p, uint8_t len, uc_game_out_t *m)
{
    if (len != UC_GAME_OUT_LEN) return false;
    m->zone = p[0];
    m->in_zone = p[1];
    m->phase = p[2];
    m->score = uc_get16(&p[3]);
    m->knob_pm = uc_get16(&p[5]);
    return true;
}

static inline uint8_t uc_pack_sim_ctrl(uint8_t *p, const uc_sim_ctrl_t *m)
{
    p[0] = m->flags;
    return UC_SIM_CTRL_LEN;
}
static inline bool uc_unpack_sim_ctrl(const uint8_t *p, uint8_t len, uc_sim_ctrl_t *m)
{
    if (len != UC_SIM_CTRL_LEN) return false;
    m->flags = p[0];
    return true;
}

#ifdef __cplusplus
}
#endif
#endif /* ULTRASONIK_CONTRACT_H */
