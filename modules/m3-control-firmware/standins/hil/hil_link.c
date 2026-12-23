#include "hil_link.h"

#include <stdio.h>
#include <string.h>

#include "host.h"

void hil_config_default(hil_config_t *c)
{
    memset(c, 0, sizeof *c);
    snprintf(c->board_ip, sizeof c->board_ip, "auto");
    c->board_udp_port = 5005;
    c->hil_udp_port = 5010;
    c->camera_delay_s = 0.030;
}

bool hil_config_load(hil_config_t *c, const char *path)
{
    static char text[8192];
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    size_t n = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[n] = '\0';
    double v;
    hil_json_str(text, n, "height_port", c->height_port, sizeof c->height_port);
    hil_json_str(text, n, "m1_port", c->m1_port, sizeof c->m1_port);
    hil_json_str(text, n, "game_port", c->game_port, sizeof c->game_port);
    hil_json_str(text, n, "board_ip", c->board_ip, sizeof c->board_ip);
    if (hil_json_num(text, n, "board_udp_port", &v)) c->board_udp_port = (int)v;
    if (hil_json_num(text, n, "hil_udp_port", &v)) c->hil_udp_port = (int)v;
    hil_json_str(text, n, "plant_params", c->plant_params, sizeof c->plant_params);
    if (hil_json_num(text, n, "camera_delay_s", &v)) c->camera_delay_s = v;
    return true;
}

void hil_link_open_virtual(hil_link_t *l, float hold_target_mm)
{
    memset(l, 0, sizeof *l);
    l->is_virtual = true;
    vb_init(&l->vb, hold_target_mm);
}

/* The board's next status within limit_s; takes its address and session. */
static bool wait_status(hil_link_t *l, bool any_ip, double limit_s, double *session)
{
    char d[HIL_DGRAM_MAX + 1], type[16];
    double end = host_now_s() + limit_s;
    while (host_now_s() < end) {
        udp_addr_t from;
        size_t n = udp_recv(&l->udp, d, sizeof d - 1, &from, 20);
        d[n] = '\0';
        if (!n || (!any_ip && from.ip != l->board.ip) || !hil_json_str(d, n, "type", type, sizeof type) ||
            strcmp(type, "status"))
            continue;
        l->board.ip = from.ip;
        *session = 0.0;
        hil_json_num(d, n, "session", session);
        return true;
    }
    return false;
}

static bool open_port(serial_port_t *p, const char *name, const char *what, char *err, size_t cap)
{
    if (name[0] && serial_open(p, name)) return true;
    snprintf(err, cap, name[0] ? "cannot open %s (%s): is it connected, or open in another program?"
                               : "%s%s is not set in config/hil_config.json", name[0] ? name : "", what);
    return false;
}

bool hil_link_open_serial(hil_link_t *l, const hil_config_t *c, bool want_game, bool real_m1, bool restart,
                          char *err, size_t err_cap)
{
    memset(l, 0, sizeof *l);
    l->real_m1 = real_m1;
    l->board.port = (uint16_t)c->board_udp_port;
    bool auto_ip = !c->board_ip[0] || !strcmp(c->board_ip, "auto");
    if (!auto_ip && !udp_parse_ip(c->board_ip, &l->board.ip)) {
        snprintf(err, err_cap, "board_ip %s is not an address", c->board_ip);
        return false;
    }
    if (!open_port(&l->height, c->height_port, "height_port", err, err_cap) ||
        (!real_m1 && !open_port(&l->m1, c->m1_port, "m1_port", err, err_cap)) ||
        (want_game && !open_port(&l->game, c->game_port, "game_port", err, err_cap))) {
        hil_link_close(l);
        return false;
    }
    if (!udp_open(&l->udp, (uint16_t)c->hil_udp_port)) {
        snprintf(err, err_cap, "cannot listen on UDP %d: is the gateway or m3_console open?", c->hil_udp_port);
        hil_link_close(l);
        return false;
    }
    double before = -1.0, session = -1.0;
    bool found = wait_status(l, auto_ip, restart ? 3.0 : 20.0, &before);
    if (restart) {
        serial_set_rts(&l->height, true); /* EN low: reset */
        host_sleep_ms(150);
        serial_set_rts(&l->height, false); /* normal boot: GPIO0 stays high (DTR off) */
        bool was_found = found;
        found = false;
        for (double end = host_now_s() + 20.0; !found && host_now_s() < end;)
            found = wait_status(l, auto_ip && !was_found, end - host_now_s(), &session) && (!was_found || session != before);
    }
    if (!found) {
        snprintf(err, err_cap, "no status from the board on UDP %d: same Wi-Fi? firewall?", c->hil_udp_port);
        hil_link_close(l);
        return false;
    }
    serial_flush_input(&l->height); /* boot messages of this intended restart */
    if (l->m1.open) serial_flush_input(&l->m1);
    if (l->game.open) serial_flush_input(&l->game);
    return true;
}

static void read_usb_text(hil_link_t *l)
{
    if (l->usb_text_n >= sizeof l->usb_text - 1) { /* keep the end: a tag can be split */
        memmove(l->usb_text, l->usb_text + l->usb_text_n - 8, 8);
        l->usb_text_n = 8;
    }
    size_t from = l->usb_text_n > 3 ? l->usb_text_n - 3 : 0;
    size_t n = serial_read(&l->height, l->usb_text + l->usb_text_n, sizeof l->usb_text - 1 - l->usb_text_n);
    if (!n) return;
    FILE *f = l->usb_log[0] ? fopen(l->usb_log, "ab") : NULL;
    if (f) {
        fwrite(l->usb_text + l->usb_text_n, 1, n, f);
        fclose(f);
    }
    l->usb_text_n += n;
    for (size_t i = from; i + 4 <= l->usb_text_n; i++)
        if (!memcmp(l->usb_text + i, "rst:", 4)) l->restarts++;
}

void hil_link_exchange(hil_link_t *l, uint32_t now_ms, const hil_link_tx_t *tx)
{
    l->m1_rx_n = l->game_rx_n = l->udp_rx_n = 0;
    if (l->is_virtual) {
        for (unsigned i = 0; i < tx->dgrams->n; i++) vb_rx_udp(&l->vb, tx->dgrams->d[i], tx->dgrams->len[i], now_ms);
        if (tx->usb_n) vb_rx_usb(&l->vb, tx->usb, tx->usb_n, now_ms);
        if (tx->m1_n) vb_rx_m1(&l->vb, tx->m1, tx->m1_n, now_ms);
        if (tx->game_n) vb_rx_game(&l->vb, tx->game, tx->game_n, now_ms);
        vb_tick(&l->vb, now_ms);
        if (tx->game_in_due) l->game_rx_n = vb_game_in(&l->vb, now_ms, l->game_rx);
        memcpy(l->m1_rx, l->vb.serial, l->vb.serial_len);
        l->m1_rx_n = l->vb.serial_len;
        memcpy(l->udp_rx, l->vb.udp, l->vb.udp_len);
        l->udp_rx_n = l->vb.udp_len;
        vb_clear_out(&l->vb);
        return;
    }
    if (tx->usb_n) serial_write(&l->height, tx->usb, tx->usb_n);
    if (l->m1.open) {
        if (tx->m1_n) serial_write(&l->m1, tx->m1, tx->m1_n);
        l->m1_rx_n = serial_read(&l->m1, l->m1_rx, sizeof l->m1_rx);
    }
    if (l->game.open) {
        if (tx->game_n) serial_write(&l->game, tx->game, tx->game_n);
        l->game_rx_n = serial_read(&l->game, l->game_rx, sizeof l->game_rx);
    }
    read_usb_text(l);
    for (unsigned i = 0; i < tx->dgrams->n; i++)
        if (!udp_send(&l->udp, &l->board, tx->dgrams->d[i], tx->dgrams->len[i])) l->send_dropped++;
    while (l->udp_rx_n + HIL_DGRAM_MAX + 1 <= sizeof l->udp_rx) {
        udp_addr_t from;
        size_t n = udp_recv(&l->udp, l->udp_rx + l->udp_rx_n, HIL_DGRAM_MAX, &from, 0);
        if (!n) break;
        if (from.ip != l->board.ip) continue; /* another module's message */
        l->udp_rx_n += n;
        l->udp_rx[l->udp_rx_n++] = '\n';
    }
}

void hil_link_close(hil_link_t *l)
{
    serial_close(&l->height);
    serial_close(&l->m1);
    serial_close(&l->game);
    udp_close(&l->udp);
}
