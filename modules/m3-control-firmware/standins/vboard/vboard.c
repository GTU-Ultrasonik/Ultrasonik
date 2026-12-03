/*
 * Virtual control board (R3.13): the SAME m3_core + contract + net code as the
 * ESP32 firmware, wired like src/main.cpp, but the serial links, the UDP socket and
 * the clock come from the HIL simulator over stdin/stdout. This lets
 * standins/hil/hil_sim.py run on Windows and Linux (and in CI) without a board. On the rig
 * the real board replaces this program and the simulator only changes its link.
 *
 *   gcc -O2 -std=gnu11 -Isrc/core/contract -Isrc/core/m3_core standins/vboard/vboard.c \
 *       src/core/contract/m3_contract.c src/core/m3_core/m3_[a-z_]*.c -lm -o vboard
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
#include <string.h>
#include "m3_command.h"
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include "m3_contract.h"
#include "m3_ctrl.h"
#include "m3_net.h"

#define OUT_CAP 4096
#define UDP_CAP 8192
#define STATUS_PERIOD_MS 33u

static m3_ctrl_t g_ctrl;
static m3_net_t g_net;
static uint8_t g_out[OUT_CAP];
static size_t g_out_len;
static char g_udp[UDP_CAP];
static size_t g_udp_len;
static uint32_t g_heights_used, g_net_bad;
static ct_seq_track_t g_height_seq;
static uint8_t g_last_fan_flags;

static int read_exact(void *buf, size_t n) { return fread(buf, 1, n, stdin) == n; }

static void send_fan_cmd(const ct_fan_cmd_t *cmd, uint32_t seq)
{
    uint8_t payload[CT_FAN_CMD_LEN];
    uint8_t n = ct_pack_fan_cmd(payload, cmd);
    if (g_out_len + CT_MAX_FRAME > OUT_CAP)
        return; /* a real UART would drop too */
    g_out_len += ct_encode_frame(g_out + g_out_len, CT_FAN_CMD, g_ctrl.session, seq, payload, n);

    g_last_fan_flags = cmd->flags;
}
static void try_send_fan_config(uint32_t now)
{
    if (g_out_len + CT_MAX_FRAME > OUT_CAP)
        return;

    size_t len = m3_ctrl_build_fan_config_frame(
        &g_ctrl,
        now,
        g_last_fan_flags,
        g_out + g_out_len);

    if (len == 0)
        return;

    g_out_len += len;
    g_ctrl.out_seq++;

    m3_ctrl_fan_config_sent(&g_ctrl);
}

static void send_udp(const char *s, size_t n)
{
    if (!n || g_udp_len + n + 1 > UDP_CAP)
        return;
    memcpy(g_udp + g_udp_len, s, n);
    g_udp_len += n;
    g_udp[g_udp_len++] = '\n';
}

/* Same per-port filtering as rx_task in main.cpp: a port only accepts its own type. */
static void rx_frame(uint8_t want, const ct_frame_t *fp, uint32_t now)
{
    const ct_frame_t f = *fp;
    ct_fan_cmd_t cmd;
    uint32_t seq;
    if (f.type != want)
        return;
    {
        if (want == CT_HEIGHT)
        {
            ct_height_t h;
            if (ct_unpack_height(f.payload, f.len, &h) &&
                ct_seq_accept(&g_height_seq, f.session, f.seq) != CT_SEQ_OLD &&
                m3_ctrl_on_height(&g_ctrl, f.session, &h, now, &cmd, &seq))
            {
                send_fan_cmd(&cmd, seq);
                g_heights_used++;
            }
        }
        else if (want == CT_FAN_STATE)
        {
            ct_fan_state_t s;

            if (ct_unpack_fan_state(f.payload, f.len, &s))
                m3_ctrl_on_fan_state(
                    &g_ctrl, f.session, f.seq, &s, now);
        }
        else if (want == CT_GAME_OUT)
        {
            ct_game_out_t game;

            if (m3_decode_game_out(&f, &game))
                m3_command_game_out(
                    &g_ctrl,
                    f.session,
                    f.seq,
                    &game,
                    now);
        }
    }
}

static void rx_bytes(ct_decoder_t *dec, uint8_t want, const uint8_t *p, size_t n, uint32_t now)
{
    ct_frame_t f;
    for (size_t i = 0; i < n; i++)
        /* after a CRC error several frames can be ready: drain them all */
        for (bool got = ct_decoder_feed(dec, p[i], &f); got; got = ct_decoder_poll(dec, &f))
            rx_frame(want, &f, now);
}

/* net_task + control_task of main.cpp in one: parse, apply, ack. */
static void rx_udp(const char *p, size_t n, uint32_t now)
{
    static m3_net_msg_t msg;
    static char buf[M3_NET_MAX_DATAGRAM];
    m3_netmsg_kind_t k = m3_net_parse(p, n, &msg);
    if (k == NETMSG_BAD)
        g_net_bad++;
    if (k != NETMSG_COMMAND && k != NETMSG_TARGETS)
        return;
    m3_net_ack_t ack;
    if (m3_net_apply(&g_net, &g_ctrl, &msg, now, &ack))
        send_udp(buf, m3_net_format_ack(buf, sizeof buf, g_ctrl.session, now, &ack));
}

int main(int argc, char **argv)
{
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    float target = argc > 1 ? (float)atof(argv[1]) : 500.0f;
    m3_ctrl_cfg_t cfg;
    m3_ctrl_default_cfg(&cfg);
    m3_ctrl_init(&g_ctrl, &cfg, 0x5EB0A4D1u, 0); /* starts in Fault, like power-up */
    m3_ctrl_set_hold_target(&g_ctrl, target);
    m3_net_init(&g_net);

    ct_decoder_t usb, m1, game;

    ct_decoder_init(&usb);
    ct_decoder_init(&m1);
    ct_decoder_init(&game);

    uint32_t game_seq = 0;
    static uint8_t data[65535];
    static char sbuf[M3_NET_MAX_DATAGRAM];
    uint32_t next_status = 0;

    for (;;)
    {
        uint8_t hdr[7];
        if (!read_exact(hdr, sizeof hdr))
            return 0; /* simulator closed the link */
        uint8_t kind = hdr[0];
        uint32_t now = (uint32_t)hdr[1] | (uint32_t)hdr[2] << 8 | (uint32_t)hdr[3] << 16 | (uint32_t)hdr[4] << 24;
        uint16_t len = (uint16_t)(hdr[5] | hdr[6] << 8);
        if (len && !read_exact(data, len))
            return 1;

        switch (kind)
        {
        case 0:
            rx_bytes(&usb, CT_HEIGHT, data, len, now);
            break;
        case 1:
            rx_bytes(&m1, CT_FAN_STATE, data, len, now);
            break;
        case 2:
            rx_udp((const char *)data, len, now);
            break;
        case 3:
        {
            ct_fan_cmd_t cmd;
            uint32_t seq;
            if (m3_ctrl_on_tick(&g_ctrl, now, &cmd, &seq))
                send_fan_cmd(&cmd, seq);
            try_send_fan_config(now);
            if ((int32_t)(now - next_status) >= 0)
            {
                next_status = now + STATUS_PERIOD_MS;
                m3_net_status_t st;
                m3_net_status_fill(&g_net, &g_ctrl, &st);
                st.heights_used = g_heights_used;
                st.net_bad = g_net_bad; /* latency is a property of the real board: 0 here */
                send_udp(sbuf, m3_net_format_status(sbuf, sizeof sbuf, g_ctrl.session, now, &st));
            }
            uint8_t lenb[2] = {(uint8_t)g_out_len, (uint8_t)(g_out_len >> 8)};
            uint8_t tail[2] = {(uint8_t)g_ctrl.fsm.state, (uint8_t)(g_ctrl.stuck.warning ? 1 : 0)};
            uint8_t udpb[2] = {(uint8_t)g_udp_len, (uint8_t)(g_udp_len >> 8)};
            fwrite(lenb, 1, 2, stdout);
            fwrite(g_out, 1, g_out_len, stdout);
            fwrite(tail, 1, 2, stdout);
            fwrite(udpb, 1, 2, stdout);
            fwrite(g_udp, 1, g_udp_len, stdout);
            fflush(stdout);
            g_out_len = 0;
            g_udp_len = 0;
            break;
        }
        case 4:
            rx_bytes(
                &game,
                CT_GAME_OUT,
                data,
                len,
                now);
            break;

        case 5:
        {
            ct_game_in_t msg;
            uint8_t payload[CT_GAME_IN_LEN];
            uint8_t frame[CT_MAX_FRAME];

            m3_build_game_in(&g_ctrl, now, &msg);

            uint8_t n = ct_pack_game_in(payload, &msg);

            size_t frame_len = ct_encode_frame(
                frame,
                CT_GAME_IN,
                g_ctrl.session,
                game_seq++,
                payload,
                n);

            uint8_t lenb[2] = {
                (uint8_t)frame_len,
                (uint8_t)(frame_len >> 8)};

            fwrite(lenb, 1, 2, stdout);
            fwrite(frame, 1, frame_len, stdout);
            fflush(stdout);

            break;
        }
        case 6:
        {
            ct_fan_config_t config;

            /* Test-only policy. Never used on the real board. */
            const m3_fcfg_limits_t limits = {
                {0, 0, 100, 100},
                {2000, 2000, 10000, 900}};

            if (len == CT_FAN_CONFIG_LEN &&
                ct_unpack_fan_config(
                    data, (uint8_t)len, &config))
            {
                m3_ctrl_stage_fan_config(
                    &g_ctrl,
                    &config,
                    &limits);
            }

            break;
        }
        default:
            return 2;
        }
    }
}
