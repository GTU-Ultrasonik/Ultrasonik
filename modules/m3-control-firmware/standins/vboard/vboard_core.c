#include "vboard_core.h"

#include <string.h>

void vb_init(vb_t *b, float hold_target_mm)
{
    memset(b, 0, sizeof *b);
    m3_ctrl_cfg_t cfg;
    m3_ctrl_default_cfg(&cfg);
    m3_ctrl_init(&b->ctrl, &cfg, 0x5EB0A4D1u, 0); /* starts in Fault, like power-up */
    m3_ctrl_set_hold_target(&b->ctrl, hold_target_mm);
    m3_net_init(&b->net);
    ct_decoder_init(&b->usb);
    ct_decoder_init(&b->m1);
    ct_decoder_init(&b->game);
}

static void send_fan_cmd(vb_t *b, const ct_fan_cmd_t *cmd, uint32_t seq)
{
    uint8_t payload[CT_FAN_CMD_LEN];
    uint8_t n = ct_pack_fan_cmd(payload, cmd);
    if (b->serial_len + CT_MAX_FRAME > VB_SERIAL_CAP) return; /* a real UART would drop too */
    b->serial_len += ct_encode_frame(b->serial + b->serial_len, CT_FAN_CMD, b->ctrl.session, seq, payload, n);
    b->last_fan_flags = cmd->flags;
}

static void try_send_fan_config(vb_t *b, uint32_t now)
{
    if (b->serial_len + CT_MAX_FRAME > VB_SERIAL_CAP) return;
    size_t len = m3_ctrl_build_fan_config_frame(&b->ctrl, now, b->last_fan_flags, b->serial + b->serial_len);
    if (len == 0) return;
    b->serial_len += len;
    b->ctrl.out_seq++;
    m3_ctrl_fan_config_sent(&b->ctrl);
}

static void send_udp(vb_t *b, const char *s, size_t n)
{
    if (!n || b->udp_len + n + 1 > VB_UDP_CAP) return;
    memcpy(b->udp + b->udp_len, s, n);
    b->udp_len += n;
    b->udp[b->udp_len++] = '\n';
}

/* Same per-port filtering as rx_task in main.cpp: a port only accepts its own type. */
static void rx_frame(vb_t *b, uint8_t want, const ct_frame_t *f, uint32_t now)
{
    if (f->type != want) return;
    if (want == CT_HEIGHT) {
        ct_height_t h;
        ct_fan_cmd_t cmd;
        uint32_t seq;
        if (ct_unpack_height(f->payload, f->len, &h) &&
            ct_seq_accept(&b->height_seq, f->session, f->seq) != CT_SEQ_OLD &&
            m3_ctrl_on_height(&b->ctrl, f->session, &h, now, &cmd, &seq)) {
            send_fan_cmd(b, &cmd, seq);
            b->heights_used++;
        }
    } else if (want == CT_FAN_STATE) {
        ct_fan_state_t s;
        if (ct_unpack_fan_state(f->payload, f->len, &s)) m3_ctrl_on_fan_state(&b->ctrl, f->session, f->seq, &s, now);
    } else if (want == CT_GAME_OUT) {
        ct_game_out_t game;
        if (m3_decode_game_out(f, &game)) m3_command_game_out(&b->ctrl, f->session, f->seq, &game, now);
    }
}

static void rx_bytes(vb_t *b, ct_decoder_t *dec, uint8_t want, const uint8_t *p, size_t n, uint32_t now)
{
    ct_frame_t f;
    for (size_t i = 0; i < n; i++)
        /* after a CRC error several frames can be ready: drain them all */
        for (bool got = ct_decoder_feed(dec, p[i], &f); got; got = ct_decoder_poll(dec, &f))
            rx_frame(b, want, &f, now);
}

void vb_rx_usb(vb_t *b, const uint8_t *p, size_t n, uint32_t now) { rx_bytes(b, &b->usb, CT_HEIGHT, p, n, now); }
void vb_rx_m1(vb_t *b, const uint8_t *p, size_t n, uint32_t now) { rx_bytes(b, &b->m1, CT_FAN_STATE, p, n, now); }
void vb_rx_game(vb_t *b, const uint8_t *p, size_t n, uint32_t now) { rx_bytes(b, &b->game, CT_GAME_OUT, p, n, now); }

/* net_task + control_task of main.cpp in one: parse, apply, ack. */
void vb_rx_udp(vb_t *b, const char *p, size_t n, uint32_t now)
{
    static m3_net_msg_t msg; /* large: kept off the stack, as on the board */
    char buf[M3_NET_MAX_DATAGRAM];
    m3_netmsg_kind_t k = m3_net_parse(p, n, &msg);
    if (k == NETMSG_BAD) b->net_bad++;
    if (k != NETMSG_COMMAND && k != NETMSG_TARGETS) return;
    m3_net_ack_t ack;
    if (m3_net_apply(&b->net, &b->ctrl, &msg, now, &ack))
        send_udp(b, buf, m3_net_format_ack(buf, sizeof buf, b->ctrl.session, now, &ack));
}

void vb_tick(vb_t *b, uint32_t now)
{
    ct_fan_cmd_t cmd;
    uint32_t seq;
    if (m3_ctrl_on_tick(&b->ctrl, now, &cmd, &seq)) send_fan_cmd(b, &cmd, seq);
    try_send_fan_config(b, now);
    if ((int32_t)(now - b->next_status_ms) >= 0) {
        char buf[M3_NET_MAX_DATAGRAM];
        b->next_status_ms = now + VB_STATUS_PERIOD_MS;
        m3_net_status_t st;
        m3_net_status_fill(&b->net, &b->ctrl, &st);
        st.heights_used = b->heights_used;
        st.net_bad = b->net_bad; /* latency is a property of the real board: 0 here */
        send_udp(b, buf, m3_net_format_status(buf, sizeof buf, b->ctrl.session, now, &st));
    }
}

void vb_clear_out(vb_t *b)
{
    b->serial_len = 0;
    b->udp_len = 0;
}

size_t vb_game_in(vb_t *b, uint32_t now, uint8_t *frame)
{
    ct_game_in_t msg;
    uint8_t payload[CT_GAME_IN_LEN];
    m3_build_game_in(&b->ctrl, now, &msg);
    uint8_t n = ct_pack_game_in(payload, &msg);
    return ct_encode_frame(frame, CT_GAME_IN, b->ctrl.session, b->game_seq++, payload, n);
}

void vb_stage_fan_config(vb_t *b, const uint8_t *payload, size_t len)
{
    const m3_fcfg_limits_t limits = {{0, 0, 100, 100}, {2000, 2000, 10000, 900}};
    ct_fan_config_t config;
    if (len == CT_FAN_CONFIG_LEN && ct_unpack_fan_config(payload, (uint8_t)len, &config))
        m3_ctrl_stage_fan_config(&b->ctrl, &config, &limits);
}
