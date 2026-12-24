/*
 * Readable live view of the gateway in a terminal (for demos and checks).
 *
 * Connects to the gateway like a browser (watch only, never takes control) and prints
 *   - every command, its ack and the marker on one line each, with the gateway time
 *   - once a second: state, mode, target, height, blower speed, ghost ball, module health
 *
 *   watch                                gateway on this computer, port 8080
 *   watch --url ws://10.42.0.1:8080/ws
 *   watch --raw                          also print every rig message (fast)
 *   watch --every S                      seconds between summary lines
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ev.h"
#include "uc_json.h"
#include "wsclient.h"

static int raw_mode;

/* latest values for the summary line */
static struct {
    char state[16], mode[16];
    double target, height, rpm, ghost, fps;
    int have_target, have_height, have_rpm, have_ghost, have_fps;
    int online[3];
} S;

static void line(double rx, const char *text) { printf("[%8.2f s] %s\n", rx / 1000.0, text); }

static void fmt(char *out, size_t cap, int have, double v, const char *unit)
{
    if (!have) snprintf(out, cap, "\xe2\x80\x94"); /* em dash */
    else snprintf(out, cap, "%.0f%s", v, unit);
}

static void text_of(const uj_doc *d, int t, char *out, size_t cap)
{
    if (t < 0) {
        snprintf(out, cap, "None");
        return;
    }
    if (uj_is_str(d, t)) {
        uj_str(d, t, out, cap);
        return;
    }
    size_t n;
    const char *r = uj_raw(d, t, &n);
    if (!strncmp(r, "null", 4)) snprintf(out, cap, "None");
    else if (!strncmp(r, "true", 4)) snprintf(out, cap, "True");
    else if (!strncmp(r, "false", 5)) snprintf(out, cap, "False");
    else snprintf(out, cap, "%.*s", (int)n, r);
}

static void on_data_msg(const uj_doc *d, int m, double rx)
{
    if (uj_str_eq(d, uj_get(d, m, "type"), "status")) {
        uj_str(d, uj_get(d, m, "state"), S.state, sizeof S.state);
        uj_str(d, uj_get(d, m, "mode"), S.mode, sizeof S.mode);
        int t = uj_get(d, m, "target_mm");
        S.have_target = uj_is_num(d, t);
        S.target = uj_num(d, t);
        S.have_rpm = uj_is_num(d, uj_get(d, m, "rpm"));
        S.rpm = uj_num(d, uj_get(d, m, "rpm"));
    } else if (uj_str_eq(d, uj_get(d, m, "type"), "height")) {
        S.have_height = uj_bool(d, uj_get(d, m, "filt_valid")) && uj_is_num(d, uj_get(d, m, "filt_mm"));
        S.height = uj_num(d, uj_get(d, m, "filt_mm"));
        S.have_fps = uj_is_num(d, uj_get(d, m, "fps"));
        S.fps = uj_num(d, uj_get(d, m, "fps"));
    } else if (uj_str_eq(d, uj_get(d, m, "type"), "model_height")) {
        S.have_ghost = uj_is_num(d, uj_get(d, m, "h_mm"));
        S.ghost = uj_num(d, uj_get(d, m, "h_mm"));
    }
    if (raw_mode) {
        size_t n;
        const char *r = uj_raw(d, m, &n);
        printf("[%8.2f s] %.*s\n", rx / 1000.0, (int)n, r);
    }
}

static void frame(const char *json, size_t n)
{
    static uj_tok t[16384];
    uj_doc d;
    if (uj_parse(&d, json, n, t, 16384) != UJ_OK) return;
    int kind = uj_get(&d, 0, "ws");
    double rx = uj_num(&d, uj_get(&d, 0, "rx"));
    char a[96], b[96], c[96], e[160];
    if (uj_str_eq(&d, kind, "hello")) {
        text_of(&d, uj_get(&d, 0, "contract"), a, sizeof a);
        printf("connected as client %lld (%s, contract %s)\n", (long long)uj_i64(&d, uj_get(&d, 0, "client")),
               uj_bool(&d, uj_get(&d, 0, "replay")) ? "REPLAY" : "live", a);
    } else if (uj_str_eq(&d, kind, "data")) {
        int items = uj_get(&d, 0, "items");
        for (int it = uj_first(&d, items); it >= 0; it = uj_next_item(&d, items, it))
            on_data_msg(&d, uj_get(&d, it, "msg"), uj_num(&d, uj_get(&d, it, "rx")));
    } else if (uj_str_eq(&d, kind, "event")) {
        int m = uj_get(&d, 0, "msg");
        int ty = uj_get(&d, m, "type");
        char text[400];
        if (uj_str_eq(&d, ty, "ack")) {
            text_of(&d, uj_get(&d, m, "src"), a, sizeof a);
            text_of(&d, uj_get(&d, m, "cmd"), b, sizeof b);
            int pt = uj_get(&d, m, "param");
            if (pt >= 0 && uj_is_str(&d, pt)) text_of(&d, pt, c, sizeof c);
            else c[0] = '\0';
            text_of(&d, uj_get(&d, m, "reason"), e, sizeof e);
            char extra[96] = "";
            if (uj_get(&d, m, "applied") >= 0) {
                char v[64];
                text_of(&d, uj_get(&d, m, "applied"), v, sizeof v);
                snprintf(extra, sizeof extra, " applied=%s", v);
            }
            snprintf(text, sizeof text, "  ack    %s: %s%s %s reason=%s%s", a,
                     uj_bool(&d, uj_get(&d, m, "ok")) ? "OK " : "NO ", b, c, e, extra);
            line(rx, text);
        } else if (uj_str_eq(&d, ty, "marker")) {
            text_of(&d, uj_get(&d, m, "label"), e, sizeof e);
            text_of(&d, uj_get(&d, m, "module"), a, sizeof a);
            snprintf(text, sizeof text, "  MARKER %s  (module %s)", e, a);
            line(rx, text);
        } else if (uj_str_eq(&d, ty, "health")) {
            int mods = uj_get(&d, m, "modules");
            static const char *const names[3] = {"m2", "m3", "m4"};
            for (int k = 0; k < 3; k++) S.online[k] = uj_bool(&d, uj_get(&d, uj_get(&d, mods, names[k]), "online"));
        }
    } else if (uj_str_eq(&d, kind, "cmd_state")) {
        char what[200];
        text_of(&d, uj_get(&d, 0, "cmd"), a, sizeof a);
        if (!strcmp(a, "set")) {
            text_of(&d, uj_get(&d, 0, "param"), b, sizeof b);
            text_of(&d, uj_get(&d, 0, "value"), c, sizeof c);
            snprintf(what, sizeof what, "set %s = %s", b, c);
        } else if (!strcmp(a, "mode")) {
            text_of(&d, uj_get(&d, 0, "mode"), b, sizeof b);
            snprintf(what, sizeof what, "mode %s", b);
        } else {
            snprintf(what, sizeof what, "%s", a);
        }
        char state[32];
        text_of(&d, uj_get(&d, 0, "state"), state, sizeof state);
        int pending = !strcmp(state, "pending");
        for (char *p = state; *p; p++)
            if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 32);
        char reason[96] = "";
        int rt = uj_get(&d, 0, "reason");
        if (rt >= 0 && uj_is_str(&d, rt) && !uj_str_eq(&d, rt, "ok")) {
            char r[64];
            uj_str(&d, rt, r, sizeof r);
            snprintf(reason, sizeof reason, " (%s)", r);
        }
        printf("%12s %s command %s: %s%s\n", "", pending ? "->" : "<-", what, state, reason);
    } else if (uj_str_eq(&d, kind, "control")) {
        int ct = uj_get(&d, 0, "controller");
        if (uj_is_num(&d, ct)) printf("%12s control: client %lld\n", "", (long long)uj_i64(&d, ct));
        else printf("%12s control: nobody\n", "");
    }
    fflush(stdout);
}

static void summary(void)
{
    char tg[32], h[32], rpm[32], gh[32], fps[32];
    fmt(tg, sizeof tg, S.have_target, S.target, " mm");
    fmt(h, sizeof h, S.have_height, S.height, " mm");
    fmt(rpm, sizeof rpm, S.have_rpm, S.rpm, "");
    fmt(gh, sizeof gh, S.have_ghost, S.ghost, " mm");
    fmt(fps, sizeof fps, S.have_fps, S.fps, "");
    printf("%12s state=%-6s mode=%-5s target=%8s height=%8s rpm=%5s ghost=%8s fps=%3s  M2:%s M3:%s M4:%s\n", "",
           S.state[0] ? S.state : "-", S.mode[0] ? S.mode : "-", tg, h, rpm, gh, fps, S.online[0] ? "on" : "off",
           S.online[1] ? "on" : "off", S.online[2] ? "on" : "off");
    fflush(stdout);
}

int main(int argc, char **argv)
{
    const char *url = "ws://127.0.0.1:8080/ws";
    double every = 1.0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--url") && i + 1 < argc) url = argv[++i];
        else if (!strcmp(argv[i], "--raw")) raw_mode = 1;
        else if (!strcmp(argv[i], "--every") && i + 1 < argc) every = atof(argv[++i]);
        else {
            printf("usage: watch [--url ws://HOST:PORT/ws] [--raw] [--every S]\n");
            return 2;
        }
    }
    ev_platform_init();
    while (!ev_stop_requested()) {
        wsc c;
        if (wsc_connect(&c, url, 2000) != 0) {
            wsc_close(&c);
            printf("gateway not reachable; retrying...\n");
            fflush(stdout);
            ev_sleep_ms(1000);
            continue;
        }
        double next = ev_now_ms() + every * 1000.0;
        for (;;) {
            const char *msg;
            size_t n;
            int left = (int)(next - ev_now_ms());
            int r = wsc_recv(&c, left > 0 ? left : 0, &msg, &n);
            if (r < 0 || ev_stop_requested()) break;
            if (r > 0) frame(msg, n);
            if (ev_now_ms() >= next) {
                summary();
                next += every * 1000.0;
            }
        }
        wsc_close(&c);
        if (ev_stop_requested()) break;
        printf("gateway closed the connection; reconnecting...\n");
        fflush(stdout);
        ev_sleep_ms(1000);
    }
    ev_platform_shutdown();
    return 0;
}
