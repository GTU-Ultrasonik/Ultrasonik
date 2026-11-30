/*
 * Serial message contract as far as M1 uses it (Section 2.3 of the project documentation).
 *
 * PROVISIONAL: the frame format is exactly as documented; the PAYLOAD layouts are
 * the same placeholders M3 uses (modules/m3-control-firmware/src/core/contract),
 * so the two boards can be joined without changes. This is M1's own copy: no module
 * compiles another module's code. Replace with M5's frozen contract when it arrives.
 *
 * Frame: A5 5A | type(1) | len(1) | session(4) | seq(4) | payload(len) | crc(2)
 * All multi-byte fields little-endian. CRC-16/CCITT-FALSE over type..payload.
 */
#ifndef M1_CONTRACT_H
#define M1_CONTRACT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CT_START0 0xA5u
#define CT_START1 0x5Au
#define CT_HEADER_LEN 10u /* type, len, session, seq */
#define CT_MAX_PAYLOAD 255u
#define CT_MAX_FRAME (2u + CT_HEADER_LEN + CT_MAX_PAYLOAD + 2u)

typedef enum {
    CT_FAN_CMD = 0x10,    /* M3 -> M1 */
    CT_FAN_CONFIG = 0x11, /* M3 -> M1 */
    CT_FAN_STATE = 0x12,  /* M1 -> M3 */
    CT_SIM_CTRL = 0x7F    /* M1-local, simulated-blower builds only: test tool -> board */
} ct_type_t;

/* ---- payloads (PROVISIONAL layouts, same as M3) ---- */

#define CT_FCMD_ENABLE 0x01u
#define CT_FCMD_REARM 0x02u
#define CT_FCMD_BENCH 0x04u   /* M1-local (characterization tool only): bottom_rpm carries power, per mille */

typedef struct {
    uint16_t bottom_rpm;
    uint8_t top_level; /* 0..3 */
    uint8_t flags;     /* CT_FCMD_* */
} ct_fan_cmd_t;
#define CT_FAN_CMD_LEN 4u

typedef struct {
    uint16_t kp_x1000;       /* per mille of power per rpm, x1000 */
    uint16_t ki_x1000;       /* per mille of power per rpm-second, x1000 */
    uint16_t rate_rpm_s;     /* speed set-point ramp */
    uint16_t power_limit_pm; /* can only lower the fixed maximum */
} ct_fan_config_t;
#define CT_FAN_CONFIG_LEN 8u

typedef enum { M1_OFF = 0, M1_ARMED = 1, M1_RUN = 2, M1_FAULT = 3, M1_ESTOP = 4 } ct_m1_state_t;

typedef struct {
    uint16_t bottom_rpm;
    uint16_t bottom_power_pm;
    uint16_t top_power_pm;
    uint8_t state;      /* ct_m1_state_t */
    uint8_t fault_code; /* m1_fault_t */
    uint32_t echo_seq;  /* sequence number of the last accepted fan_cmd */
} ct_fan_state_t;
#define CT_FAN_STATE_LEN 12u

/* M1-local test frame for the simulated-blower firmware (never sent by M3) */
#define CT_SIM_ESTOP 0x01u       /* E-stop pressed */
#define CT_SIM_NO_SIGNAL 0x02u   /* speed wire cut: no pulses */
#define CT_SIM_STALL 0x04u       /* rotor blocked: no speed */
#define CT_SIM_FREEZE 0x08u      /* firmware hangs (watchdog test): control loop stops */
typedef struct {
    uint8_t flags;           /* CT_SIM_* */
} ct_sim_ctrl_t;
#define CT_SIM_CTRL_LEN 1u

/* ---- CRC ---- */
uint16_t ct_crc16(const uint8_t *data, size_t len);

/* ---- framing ---- */
size_t ct_encode_frame(uint8_t *out, uint8_t type, uint32_t session, uint32_t seq,
                       const uint8_t *payload, uint8_t len);

typedef struct {
    uint8_t type;
    uint8_t len;
    uint32_t session;
    uint32_t seq;
    uint8_t payload[CT_MAX_PAYLOAD];
} ct_frame_t;

typedef struct {
    uint8_t buf[CT_HEADER_LEN + CT_MAX_PAYLOAD + 2u];
    uint16_t pos;
    uint16_t need;
    uint8_t state;
    uint32_t crc_errors;
    uint32_t frames_ok;
} ct_decoder_t;

void ct_decoder_init(ct_decoder_t *d);
/* Feeds one byte; returns true and fills *out when a frame with a correct CRC completes. */
bool ct_decoder_feed(ct_decoder_t *d, uint8_t byte, ct_frame_t *out);

typedef struct {
    bool have;
    uint32_t session;
    uint32_t last_seq;
} ct_seq_track_t;

typedef enum { CT_SEQ_OLD = 0, CT_SEQ_NEW = 1, CT_SEQ_NEW_SESSION = 2 } ct_seq_result_t;
ct_seq_result_t ct_seq_accept(ct_seq_track_t *t, uint32_t session, uint32_t seq);

uint8_t ct_pack_fan_cmd(uint8_t *p, const ct_fan_cmd_t *m);
bool ct_unpack_fan_cmd(const uint8_t *p, uint8_t len, ct_fan_cmd_t *m);
uint8_t ct_pack_fan_config(uint8_t *p, const ct_fan_config_t *m);
bool ct_unpack_fan_config(const uint8_t *p, uint8_t len, ct_fan_config_t *m);
uint8_t ct_pack_fan_state(uint8_t *p, const ct_fan_state_t *m);
bool ct_unpack_fan_state(const uint8_t *p, uint8_t len, ct_fan_state_t *m);
bool ct_unpack_sim_ctrl(const uint8_t *p, uint8_t len, ct_sim_ctrl_t *m);

#ifdef __cplusplus
}
#endif
#endif
