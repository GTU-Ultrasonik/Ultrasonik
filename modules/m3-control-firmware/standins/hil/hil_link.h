/*
 * The control board as the HIL session sees it: bytes in, bytes and datagrams out.
 *   virtual   vboard_core in this process, one exchange per simulated millisecond
 *   serial    the real ESP32: USB serial (heights), an adapter on Serial2 (M1's line), a second
 *             adapter on Serial1 (game board, scenario game only) and UDP
 * With real_m1 the real M1 board is on Serial2: only the heights are simulated.
 */
#ifndef HIL_LINK_H
#define HIL_LINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hil_op.h"
#include "serial.h"
#include "udp.h"
#include "vboard_core.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct { /* config/hil_config.json; the command line can override the ports */
    char height_port[64], m1_port[64], game_port[64], board_ip[32];
    int board_udp_port, hil_udp_port;
    double camera_delay_s;
    char plant_params[256]; /* a JSON file with M4's fitted model, or empty */
} hil_config_t;

void hil_config_default(hil_config_t *c);
bool hil_config_load(hil_config_t *c, const char *path); /* false: no such file, c unchanged */

typedef struct {
    bool is_virtual, real_m1;
    vb_t vb;
    serial_port_t height, m1, game;
    udp_sock_t udp;
    udp_addr_t board;
    unsigned send_dropped;
    char usb_text[4096]; /* the board's USB serial: silent, except for boot and crash messages */
    size_t usb_text_n;
    char usb_log[512];   /* everything it wrote goes to this file */
    unsigned restarts;   /* "rst:" seen on it */
    /* what the board sent in the last exchange */
    uint8_t m1_rx[VB_SERIAL_CAP], game_rx[1024];
    size_t m1_rx_n, game_rx_n;
    char udp_rx[4u * VB_UDP_CAP]; /* datagrams, each followed by '\n' */
    size_t udp_rx_n;
} hil_link_t;

void hil_link_open_virtual(hil_link_t *l, float hold_target_mm);
/* Opens the ports and finds the board by its status. restart: through its EN pin, so the run
 * starts from power-up; a real board keeps its mode, gains and targets otherwise. */
bool hil_link_open_serial(hil_link_t *l, const hil_config_t *c, bool want_game, bool real_m1, bool restart,
                          char *err, size_t err_cap);

typedef struct {
    const uint8_t *usb, *m1, *game;
    size_t usb_n, m1_n, game_n;
    const hil_dgrams_t *dgrams;
    bool game_in_due; /* virtual board: main.cpp's 33 ms game_in period */
} hil_link_tx_t;
void hil_link_exchange(hil_link_t *l, uint32_t now_ms, const hil_link_tx_t *tx);
void hil_link_close(hil_link_t *l);

#ifdef __cplusplus
}
#endif
#endif
