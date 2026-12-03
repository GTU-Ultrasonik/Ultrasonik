/*
 * Virtual blower controller (R1.13): the SAME m1_core + contract code as the ESP32
 * firmware, against the simulated blower (m1_bench), driven over stdin/stdout in
 * simulated time. The characterization tool and the Python tests use it instead of
 * a board; on the bench the real board replaces it and only the tool's link changes.
 *
 *   gcc -O2 -std=gnu11 -Isrc/core/contract -Isrc/core/m1_core -Isrc/core/m1_bench \
 *       standins/vboard/vboard.c src/core/contract/m1_contract.c src/core/m1_core/m1_*.c \
 *       src/core/m1_bench/m1_bench.c -lm -o vboard
 *
 * Lock-step link, little-endian. Tool -> board records: u8 kind, u16 len, len bytes
 *   kind 0: bytes arriving on the M3 link (fan_cmd / fan_config frames)
 *   kind 1: simulated hardware: u8 flags (CT_SIM_*: E-stop, no signal, stall, freeze),
 *           u16 blower gain x1000 (model error; 0 = keep)
 *   kind 2: advance time: u16 milliseconds -> the board answers
 *             u32 now_ms, u16 n, n bytes written on the M3 link (fan_state frames),
 *             u8 outputs (bit0 bottom enable, bit1 top enable, bit2 heartbeat),
 *             u16 bottom power per mille, u16 measured rpm
 *   kind 9: quit
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include "m1_bench.h"

static m1_bench_t g_b;
static uint8_t g_out[65536];

static int read_exact(void *buf, size_t n) { return n == 0 || fread(buf, 1, n, stdin) == n; }
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }

int main(int argc, char **argv)
{
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    uint32_t session = argc > 1 ? (uint32_t)strtoul(argv[1], NULL, 0) : 0x4D310001u;
    bench_init(&g_b, session, 0);
    uint8_t hdr[3], buf[65536];
    while (read_exact(hdr, 3)) {
        uint16_t len = (uint16_t)(hdr[1] | (hdr[2] << 8));
        if (!read_exact(buf, len)) break;
        if (hdr[0] == 0) {
            bench_raw(&g_b, buf, len);
        } else if (hdr[0] == 1 && len >= 3) {
            uint8_t f = buf[0];
            uint16_t gain = (uint16_t)(buf[1] | (buf[2] << 8));
            m1_ctrl_set_estop(&g_b.ctrl, (f & CT_SIM_ESTOP) != 0, g_b.now_us);
            g_b.sim.no_signal = (f & CT_SIM_NO_SIGNAL) != 0;
            g_b.sim.stalled = (f & CT_SIM_STALL) != 0;
            g_b.frozen = (f & CT_SIM_FREEZE) != 0;
            if (gain) g_b.sim.gain = (float)gain / 1000.0f;
        } else if (hdr[0] == 2 && len >= 2) {
            uint16_t ms = (uint16_t)(buf[0] | (buf[1] << 8));
            size_t n = 0;
            for (uint16_t i = 0; i < ms; i++) {
                bench_step_ms(&g_b);
                if (n + g_b.tx_len + 16 < sizeof g_out - 16) {
                    memcpy(g_out + 6 + n, g_b.tx, g_b.tx_len);
                    n += g_b.tx_len;
                }
            }
            put32(g_out, g_b.now_us / 1000u);
            put16(g_out + 4, (uint16_t)n);
            uint8_t *t = g_out + 6 + n;
            t[0] = (uint8_t)((g_b.ctrl.out.bottom_enable ? 1 : 0) | (g_b.ctrl.out.top_enable ? 2 : 0) |
                             (g_b.ctrl.out.heartbeat ? 4 : 0));
            put16(t + 1, (uint16_t)(g_b.ctrl.out.bottom_pm + 0.5f));
            put16(t + 3, (uint16_t)(g_b.ctrl.rpm_meas + 0.5f));
            fwrite(g_out, 1, 6 + n + 5, stdout);
            fflush(stdout);
        } else if (hdr[0] == 9) {
            break;
        }
    }
    return 0;
}
