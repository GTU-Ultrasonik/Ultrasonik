/*
 * The virtual control board as a library: the SAME m3_core + contract + net code as the
 * ESP32 firmware, wired like src/firmware/main.cpp, with the serial links, the UDP socket
 * and the clock given by the caller. vboard.c puts it behind a stdin/stdout link (for the
 * Python HIL simulator); m3_hil links it directly.
 *
 * One simulated millisecond: hand over what arrived (vb_rx_*), then vb_tick, which runs the
 * board's tick and returns what it sent in that millisecond.
 */
#ifndef VBOARD_CORE_H
#define VBOARD_CORE_H

#include <stddef.h>
#include <stdint.h>

#include "m3_command.h"
#include "m3_contract.h"
#include "m3_ctrl.h"
#include "m3_net.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VB_SERIAL_CAP 4096u
#define VB_UDP_CAP 8192u
#define VB_STATUS_PERIOD_MS 33u

typedef struct {
    m3_ctrl_t ctrl;
    m3_net_t net;
    ct_decoder_t usb, m1, game;
    ct_seq_track_t height_seq;
    uint32_t heights_used, net_bad;
    uint32_t game_seq;
    uint32_t next_status_ms;
    uint8_t last_fan_flags;
    /* written in the current millisecond, handed out by vb_tick */
    uint8_t serial[VB_SERIAL_CAP]; /* Serial2: fan_cmd and fan_config frames to M1 */
    size_t serial_len;
    char udp[VB_UDP_CAP];          /* UDP datagrams (acks, status), each followed by '\n' */
    size_t udp_len;
} vb_t;

/* Power-up: Fault, hold target as main.cpp. */
void vb_init(vb_t *b, float hold_target_mm);

void vb_rx_usb(vb_t *b, const uint8_t *p, size_t n, uint32_t now_ms);  /* height frames (M2) */
void vb_rx_m1(vb_t *b, const uint8_t *p, size_t n, uint32_t now_ms);   /* fan_state frames (M1) */
void vb_rx_game(vb_t *b, const uint8_t *p, size_t n, uint32_t now_ms); /* game_out frames (M5) */
void vb_rx_udp(vb_t *b, const char *p, size_t n, uint32_t now_ms);     /* one datagram on 5005 */

/* End of the millisecond: tick, fan_config, 30 Hz status. The caller reads b->serial and
 * b->udp, then calls vb_clear_out before the next millisecond. */
void vb_tick(vb_t *b, uint32_t now_ms);
void vb_clear_out(vb_t *b);

/* game_in snapshot as main.cpp sends it every 33 ms; returns the frame length. */
size_t vb_game_in(vb_t *b, uint32_t now_ms, uint8_t *frame);

/* Test-only fan_config policy (never on the real board). */
void vb_stage_fan_config(vb_t *b, const uint8_t *payload, size_t len);

#ifdef __cplusplus
}
#endif
#endif
