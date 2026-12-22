/*
 * The rig around the control board, simulated for m3_hil: the ball and blower (m3_plant,
 * the same equations as the firmware's simulated ball), M1 (link timeout, latching faults,
 * re-arm) and M2 (60 fps camera, 30 ms delay, noise, lost frames, the M2 stand-in filter).
 * Bytes from the board go in, bytes for the board's USB serial and Serial2 come out.
 */
#ifndef HIL_RIG_H
#define HIL_RIG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "m2_standin.h"
#include "m3_contract.h"
#include "m3_plant.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- random numbers: xorshift64*, Box-Muller */
typedef struct {
    uint64_t s;
} hil_rng_t;
void hil_rng_seed(hil_rng_t *r, uint64_t seed);
double hil_rng_uniform(hil_rng_t *r); /* [0, 1) */
double hil_rng_gauss(hil_rng_t *r);   /* mean 0, sigma 1 */

/* A new random session id, as every real sender picks at start; never from the seed, so two
 * runs with the same seed still look like two restarts to a real board. */
uint32_t hil_new_session(void);

/* ---- M1 stand-in */
typedef struct {
    uint8_t state;          /* ct_m1_state_t */
    float rpm_cmd;          /* what the blower is driven with */
    int32_t requested_rpm;  /* the board's last bottom_rpm, -1 before the first fan_cmd */
    bool enabled;
    bool have_cmd;
    double last_cmd_t;
    ct_seq_track_t seq;
    uint32_t last_seq;
    uint8_t fault_code;
    uint32_t cmds;          /* valid (not repeated) fan_cmd frames */
    bool board_enable;      /* enable flag of the board's last fan_cmd */
    bool fault_latched;     /* a blower fault: re-arm refused until the cause is cleared */
    bool estop_pressed;
} hil_m1_t;

#define HIL_M1_LINK_TIMEOUT_S 0.100

void hil_m1_inject_fault(hil_m1_t *m, uint8_t code);
void hil_m1_press_estop(hil_m1_t *m);
void hil_m1_clear(hil_m1_t *m); /* cause gone: still off until M3 re-arms */

/* ---- the rig */
typedef enum { HIL_CAM_OK = 0, HIL_CAM_OFF, HIL_CAM_BRIDGED, HIL_CAM_REPEATED } hil_camera_t;

#define HIL_HISTORY 4096u /* 1 ms samples: camera delays up to 4 s */
#define HIL_RIG_OUT_CAP CT_MAX_FRAME

typedef struct {
    m3_plant_t plant;
    hil_m1_t m1;
    hil_rng_t rng;
    double noise_mm, drop, delay_s;
    ct_decoder_t dec;       /* fan_cmd frames from the board */
    uint32_t m2_session, m1_session;
    uint32_t frame_no, fs_seq;
    double next_frame, next_fs;
    double hist_t[HIL_HISTORY];
    float hist_h[HIL_HISTORY];
    uint64_t hist_head, hist_tail;
    hil_camera_t camera;
    bool fan_state_on;
    bool real_m1;           /* a real M1 is on the board: the ball is driven by real_rpm */
    float real_rpm;
    bool have_meas;
    float last_meas;        /* filtered height in the last height frame sent */
    bool have_real_rx;
    double last_real_rx_s;  /* when the last real (not bridged, not repeated) frame was sent */
    bool have_real_payload;
    uint8_t last_real_payload[CT_MAX_PAYLOAD];
    uint8_t last_real_len;
    bool have_fs_rx;
    double last_fan_state_rx_s;
    m2si_t m2f;
} hil_rig_t;

void hil_rig_init(hil_rig_t *r, const m3_plant_params_t *p, double noise_mm, double drop, double delay_s,
                  uint64_t seed);

/* Advances the rig to now (dt since the last step) with the board's Serial2 bytes; fills the
 * bytes for the board's USB serial (height) and Serial2 (fan_state), HIL_RIG_OUT_CAP each. */
void hil_rig_step(hil_rig_t *r, double now, double dt, const uint8_t *from_board, size_t n,
                  uint8_t *usb, size_t *usb_n, uint8_t *m1, size_t *m1_n);

#ifdef __cplusplus
}
#endif
#endif
