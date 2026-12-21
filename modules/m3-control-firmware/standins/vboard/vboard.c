/*
 * Virtual control board (R3.13): vboard_core (the SAME m3_core + contract + net code as the
 * ESP32 firmware, wired like src/firmware/main.cpp) behind a stdin/stdout link, for the Python
 * HIL simulator (standins/hil/hil_sim.py). The C HIL tool m3_hil links vboard_core directly.
 * On the rig the real board replaces this program and the simulator only changes its link.
 *
 *   gcc -O2 -std=gnu11 -Isrc/core/contract -Isrc/core/m3_core standins/vboard/vboard.c \
 *       standins/vboard/vboard_core.c src/core/contract/m3_contract.c src/core/m3_core/m3_[a-z_]*.c \
 *       -lm -o vboard
 *
 * Lock-step link (little-endian). Simulator -> board, one record each:
 *   u8 kind, u32 now_ms, u16 len, len bytes
 *     kind 0: bytes arriving on the USB serial (height frames from M2)
 *     kind 1: bytes arriving on Serial2       (fan_state frames from M1)
 *     kind 2: one UDP datagram arriving on port 5005 (command / target_points JSON)
 *     kind 3: end of this millisecond, len 0 -> board runs its tick and answers
 *     kind 4: bytes arriving on Serial1 (game_out from M5)
 *     kind 5: request a game_in snapshot, len 0
 *             -> u16 frame length, followed by encoded frame bytes
 *     kind 6: stage fan_config payload (test-only policy)
 * Board -> simulator, after every kind 3:
 *   u16 len, bytes written to Serial2 (fan_cmd frames)
 *   u8 fsm state, u8 stuck
 *   u16 len, UDP datagrams sent (acks, 30 Hz status), each followed by '\n'
 *
 * Argument: hold target in mm (default 500, as main.cpp).
 */
#include <stdio.h>
#include <stdlib.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include "vboard_core.h"

static vb_t g_board;

static int read_exact(void *buf, size_t n) { return fread(buf, 1, n, stdin) == n; }

static void write_block(const void *p, size_t n)
{
    uint8_t lenb[2] = {(uint8_t)n, (uint8_t)(n >> 8)};
    fwrite(lenb, 1, 2, stdout);
    fwrite(p, 1, n, stdout);
}

int main(int argc, char **argv)
{
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    vb_init(&g_board, argc > 1 ? (float)atof(argv[1]) : 500.0f);
    static uint8_t data[65535];

    for (;;) {
        uint8_t hdr[7];
        if (!read_exact(hdr, sizeof hdr)) return 0; /* simulator closed the link */
        uint8_t kind = hdr[0];
        uint32_t now = (uint32_t)hdr[1] | (uint32_t)hdr[2] << 8 | (uint32_t)hdr[3] << 16 | (uint32_t)hdr[4] << 24;
        uint16_t len = (uint16_t)(hdr[5] | hdr[6] << 8);
        if (len && !read_exact(data, len)) return 1;

        switch (kind) {
        case 0: vb_rx_usb(&g_board, data, len, now); break;
        case 1: vb_rx_m1(&g_board, data, len, now); break;
        case 2: vb_rx_udp(&g_board, (const char *)data, len, now); break;
        case 3: {
            vb_tick(&g_board, now);
            uint8_t tail[2] = {(uint8_t)g_board.ctrl.fsm.state, (uint8_t)(g_board.ctrl.stuck.warning ? 1 : 0)};
            write_block(g_board.serial, g_board.serial_len);
            fwrite(tail, 1, 2, stdout);
            write_block(g_board.udp, g_board.udp_len);
            fflush(stdout);
            vb_clear_out(&g_board);
            break;
        }
        case 4: vb_rx_game(&g_board, data, len, now); break;
        case 5: {
            uint8_t frame[CT_MAX_FRAME];
            write_block(frame, vb_game_in(&g_board, now, frame));
            fflush(stdout);
            break;
        }
        case 6: vb_stage_fan_config(&g_board, data, len); break;
        default: return 2;
        }
    }
}
