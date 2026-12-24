/*
 * Gateway tests against the mock modules: R5.2, R5.3, R5.4, R5.5, R5.6, R5.7, R5.9 (b).
 *
 * The gateway, the mock modules and the test browsers (WebSocket clients behaving like the
 * dashboard) run in one thread: while a browser waits, the gateway's event loop keeps running
 * (wsc_idle_hook), so the tests are deterministic and need no threads.
 *
 *   test_gateway [--long] [--only NAME]
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ev.h"
#include "gw_core.h"
#include "gw_server.h"
#include "gw_trace.h"
#include "mock.h"
#include "uc_results.h"
#include "uc_files.h"
#include "uc_json.h"
#include "uc_msg.h"
#include "wsclient.h"

static int LONG_RUN;
static char TMP[1024];

/* ================================================================== harness */

typedef struct {
    ev_loop loop;
    mock_modules mocks;
    gw_server srv;
    int have_mocks, have_srv;
} harness;

static harness *H;

static void hook(void *ud)
{
    (void)ud;
    if (H) ev_run_once(&H->loop, 0.5);
}

static void dir_for(char *out, size_t cap, const char *name)
{
    snprintf(out, cap, "%s/%s", TMP, name);
    ev_mkdirs(out);
}

static int harness_start(harness *h, const char *logdir, const char *silent, const char *replay)
{
    memset(h, 0, sizeof *h);
    ev_loop_init(&h->loop);
    H = h;
    wsc_idle_hook = hook;
    gw_server_cfg cfg;
    gw_server_cfg_defaults(&cfg);
    snprintf(cfg.bind_host, sizeof cfg.bind_host, "127.0.0.1");
    snprintf(cfg.http_host, sizeof cfg.http_host, "127.0.0.1");
    cfg.udp_port = 0;
    cfg.http_port = 0;
    snprintf(cfg.log_dir, sizeof cfg.log_dir, "%s", logdir);
    static const uint16_t any[3] = {0, 0, 0};
    if (mock_start(&h->mocks, &h->loop, "127.0.0.1", 0, "m2,m3,m4", silent ? silent : "", any) != 0) return -1;
    h->have_mocks = 1;
    if (!replay) {
        for (int k = 0; k < 3; k++) {
            snprintf(cfg.core.dest[k].host, sizeof cfg.core.dest[k].host, "127.0.0.1");
            cfg.core.dest[k].port = h->mocks.port[k];
        }
    } else {
        snprintf(cfg.replay_file, sizeof cfg.replay_file, "%s", replay);
        /* the mocks only listen: any datagram they get in replay would be a command reaching the rig */
        for (int k = 0; k < 3; k++) h->mocks.only[k] = 0;
        ev_timer_stop(&h->mocks.timer);
    }
    if (gw_server_start(&h->srv, &h->loop, &cfg) != 0) return -1;
    h->have_srv = 1;
    h->mocks.gw_port = h->srv.cfg.udp_port;
    return 0;
}

static void harness_stop(harness *h)
{
    if (h->have_srv) gw_server_stop(&h->srv);
    if (h->have_mocks) mock_stop(&h->mocks);
    h->have_srv = h->have_mocks = 0;
    H = NULL;
    wsc_idle_hook = NULL;
}

static double gw_now(void) { return H ? gw_server_clock(&H->srv) : 0; }

/* ---- a test browser ---- */
#define MAXMSG 40000
typedef struct {
    wsc ws;
    int open;
    int n;
    double *t;   /* gateway clock at reception */
    char **text; /* each message, NUL-terminated */
    int client;
} browser;

static void b_store(browser *b, const char *m, size_t n)
{
    if (b->n >= MAXMSG) return;
    char *c = (char *)malloc(n + 1);
    memcpy(c, m, n);
    c[n] = '\0';
    b->text[b->n] = c;
    b->t[b->n] = gw_now();
    b->n++;
}

static int b_open(browser *b, uint16_t port)
{
    memset(b, 0, sizeof *b);
    b->t = (double *)calloc(MAXMSG, sizeof(double));
    b->text = (char **)calloc(MAXMSG, sizeof(char *));
    char url[64];
    snprintf(url, sizeof url, "ws://127.0.0.1:%u/ws", port);
    if (wsc_connect(&b->ws, url, 3000) != 0) return -1;
    b->open = 1;
    return 0;
}

static void b_drain(browser *b)
{
    if (!b->open) return;
    for (;;) {
        const char *m;
        size_t n;
        void (*saved)(void *) = wsc_idle_hook;
        wsc_idle_hook = NULL; /* no recursion into the loop from here */
        int r = wsc_recv(&b->ws, 0, &m, &n);
        wsc_idle_hook = saved;
        if (r <= 0) {
            if (r < 0) b->open = 0;
            return;
        }
        b_store(b, m, n);
    }
}

static browser *BROWSERS[8];
static int NB;

static void pump(double ms)
{
    double end = ev_now_ms() + ms;
    do {
        if (H) ev_run_once(&H->loop, 1.0);
        for (int k = 0; k < NB; k++) b_drain(BROWSERS[k]);
    } while (ev_now_ms() < end);
}

static void b_add(browser *b)
{
    BROWSERS[NB++] = b;
}

static void b_close(browser *b)
{
    if (b->open) wsc_close(&b->ws);
    b->open = 0;
    for (int k = 0; k < NB; k++)
        if (BROWSERS[k] == b) BROWSERS[k] = BROWSERS[--NB];
    pump(20);
}

static void b_free(browser *b)
{
    for (int k = 0; k < b->n; k++) free(b->text[k]);
    free(b->text);
    free(b->t);
    memset(b, 0, sizeof *b);
}

static void b_send(browser *b, const char *json) { wsc_send_text(&b->ws, json, strlen(json)); }

static uj_tok TK[UC_MAX_TOKENS * 16];

/* does message i match? kind "ws" value plus optional key/value strings */
static int m_kind(const browser *b, int i, uj_doc *d, const char *kind)
{
    if (uj_parse(d, b->text[i], strlen(b->text[i]), TK, sizeof TK / sizeof TK[0]) != UJ_OK) return 0;
    return uj_str_eq(d, uj_get(d, 0, "ws"), kind);
}

/* waits until a cmd_state for client_req with the wanted state ("" = any but pending) arrives */
static int wait_cmd_state(browser *b, long req, const char *state, double timeout_ms, double *at, char *got_state)
{
    double end = ev_now_ms() + timeout_ms;
    int from = 0;
    for (;;) {
        for (int i = from; i < b->n; i++) {
            uj_doc d;
            if (!m_kind(b, i, &d, "cmd_state")) continue;
            if (uj_i64(&d, uj_get(&d, 0, "client_req")) != req) continue;
            int st = uj_get(&d, 0, "state");
            if (state[0] ? !uj_str_eq(&d, st, state) : uj_str_eq(&d, st, "pending")) continue;
            if (at) *at = b->t[i];
            if (got_state) uj_str(&d, st, got_state, 16);
            return 1;
        }
        from = b->n;
        if (ev_now_ms() > end) return 0;
        pump(1);
    }
}

static int count_events(const browser *b, const char *type)
{
    int n = 0;
    for (int i = 0; i < b->n; i++) {
        uj_doc d;
        if (m_kind(b, i, &d, "event") && uj_str_eq(&d, uj_get(&d, uj_get(&d, 0, "msg"), "type"), type)) n++;
    }
    return n;
}

static int count_kind(const browser *b, const char *kind) /* messages of a "ws" kind */
{
    int n = 0;
    for (int i = 0; i < b->n; i++) {
        uj_doc d;
        n += m_kind(b, i, &d, kind);
    }
    return n;
}

static int count_reason(const browser *b, const char *kind, const char *reason)
{
    int n = 0;
    for (int i = 0; i < b->n; i++) {
        uj_doc d;
        if (m_kind(b, i, &d, kind) && uj_str_eq(&d, uj_get(&d, 0, "reason"), reason)) n++;
    }
    return n;
}

static int hello_client(const browser *b)
{
    for (int i = 0; i < b->n; i++) {
        uj_doc d;
        if (m_kind(b, i, &d, "hello")) return (int)uj_i64(&d, uj_get(&d, 0, "client"));
    }
    return 0;
}

/* ================================================================== malformed datagrams */

static unsigned rng_state = 52;
static unsigned rnd(void)
{
    rng_state = rng_state * 1103515245u + 12345u;
    return rng_state >> 8;
}

/* the same ten kinds of bad input as before: random bytes, truncated, wrong JSON shapes, bad
 * enum, unknown type, bad session, oversize/deep, NaN, UTF-16 */
static size_t malformed(int i, char *out, size_t cap)
{
    static const char good[] = "{\"type\":\"status\",\"src\":\"m3\",\"session\":1,\"t\":1,\"state\":\"run\",\"fault\":"
                               "\"none\",\"mode\":\"hold\",\"rpm\":1,\"bottom_power_pm\":1,\"top_power_pm\":0}";
    size_t n = 0;
    switch (i % 10) {
    case 0: {
        n = 1 + rnd() % 300;
        for (size_t k = 0; k < n; k++) out[k] = (char)(rnd() & 255);
        break;
    }
    case 1:
        n = 1 + rnd() % (sizeof good - 2);
        memcpy(out, good, n);
        break;
    case 2: n = (size_t)snprintf(out, cap, "[1,2,3]"); break;
    case 3: n = (size_t)snprintf(out, cap, "{\"type\":\"status\"}"); break;
    case 4:
        n = (size_t)snprintf(out, cap, "{\"type\":\"status\",\"src\":\"m3\",\"session\":1,\"t\":1,\"state\":\"dancing\","
                                       "\"fault\":\"none\",\"mode\":\"hold\",\"rpm\":1,\"bottom_power_pm\":1,\"top_power_pm\":0}");
        break;
    case 5: n = (size_t)snprintf(out, cap, "{\"type\":\"nope\",\"src\":\"m3\",\"session\":1,\"t\":1}"); break;
    case 6: n = (size_t)snprintf(out, cap, "{\"type\":\"height\",\"src\":\"m2\",\"session\":-4,\"t\":1}"); break;
    case 7:
        n = 5000 < cap ? 5000 : cap;
        memset(out, '{', n);
        break;
    case 8: n = (size_t)snprintf(out, cap, "{\"type\":\"ack\",\"src\":\"m3\",\"session\":1,\"t\":NaN}"); break;
    case 9: {
        static const unsigned char u16[] = {0xff, 0xfe, '{', 0, '"', 0, 't', 0, '"', 0, ':', 0, '"', 0, 0xe7, 0, '"', 0, '}', 0};
        n = sizeof u16;
        memcpy(out, u16, n);
        break;
    }
    }
    return n;
}

/* ---- core-only io for the direct tests ---- */
static char sent_host[64];
static uint16_t sent_port;
static int sent_count;
static char client_out[64][2048];
static int client_n;
static void io_udp(void *c, const char *d, size_t n, const char *host, uint16_t port)
{
    (void)c; (void)d; (void)n;
    snprintf(sent_host, sizeof sent_host, "%s", host);
    sent_port = port;
    sent_count++;
}
static void io_client(void *c, int cid, const char *j, size_t n)
{
    (void)c; (void)cid;
    if (client_n < 64) snprintf(client_out[client_n++], sizeof client_out[0], "%.*s", (int)n, j);
}
static void io_bcast(void *c, const char *j, size_t n, int drop)
{
    (void)drop;
    io_client(c, 0, j, n);
}
static double io_clock(void *c) { (void)c; return 0.0; }

/* ================================================================== tests */

static void t_R5_2_core(void)
{
    static gw_core g;
    gw_config cfg;
    gw_config_defaults(&cfg);
    gw_io io = {io_udp, io_client, io_bcast, io_clock, NULL};
    gw_core_init(&g, &cfg, &io, NULL);
    char buf[8192];
    rng_state = 52;
    for (int i = 0; i < 10000; i++) gw_on_datagram(&g, buf, malformed(i, buf, sizeof buf), "127.0.0.1", 9);
    const char *ok = "{\"type\":\"model_height\",\"src\":\"m4\",\"session\":3,\"t\":5,\"h_mm\":400.0,\"valid\":true}";
    gw_on_datagram(&g, ok, strlen(ok), NULL, 0);
    int kept = 0;
    for (int k = 0; k < GW_SLOTS; k++) kept |= g.slots[k].used && !strcmp(g.slots[k].type, "model_height");
    int pass = g.dropped == 10000 && kept;
    char value[64], note[600] = "reasons:";
    snprintf(value, sizeof value, "dropped %ld", g.dropped);
    for (int k = 0; k < g.ndrop; k++) {
        size_t l = strlen(note);
        snprintf(note + l, sizeof note - l, " %s %ld,", g.drop_reason[k], g.drop_count[k]);
    }
    res_record("R5.2", "core_10000_malformed", "10 000 malformed: all dropped and counted; still running", value,
               pass, note);
}

static void t_R5_2_udp(void)
{
    harness h;
    char dir[1100];
    dir_for(dir, sizeof dir, "r52");
    if (harness_start(&h, dir, NULL, NULL) != 0) {
        res_record("R5.2", "udp_10000_malformed", "", "harness failed", 0, "");
        return;
    }
    browser b;
    b_open(&b, h.srv.cfg.http_port);
    b_add(&b);
    pump(300);
    ev_sock s = ev_udp_open("127.0.0.1", 0, NULL, 0);
    long start = h.srv.core.received;
    char buf[8192];
    rng_state = 7;
    for (int i = 0; i < 10000; i++) {
        size_t n = malformed(i, buf, sizeof buf);
        ev_sendto(s, buf, n, "127.0.0.1", h.srv.cfg.udp_port);
        if (i % 10 == 9) {
            /* flow control: wait until the gateway has taken what was sent, so no datagram is lost
             * in the OS buffer (that would test the OS, not the gateway) */
            double t0 = ev_now_ms();
            while (h.srv.core.received - start < i + 1 - 5 && ev_now_ms() - t0 < 2000) pump(0.2);
        }
    }
    ev_close(s);
    pump(500);
    int n_data = count_kind(&b, "data");
    pump(500);
    int alive = count_kind(&b, "data") > n_data;
    long dropped = h.srv.core.dropped, received = h.srv.core.received - start;
    b_close(&b);
    b_free(&b);
    harness_stop(&h);
    char value[96];
    snprintf(value, sizeof value, "dropped %ld of %ld received, live %s", dropped, received, alive ? "yes" : "no");
    res_record("R5.2", "udp_10000_malformed", "UDP: 10 000 malformed dropped, live data continues", value,
               dropped == 10000 && alive, "");
}

static int cmp_d(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y;
}

static double median(double *v, int n)
{
    qsort(v, (size_t)n, sizeof v[0], cmp_d);
    return n ? v[n / 2] : NAN;
}

static void t_R5_3(void)
{
    double duration = LONG_RUN ? 600.0 : 30.0;
    harness h;
    char dir[1100];
    dir_for(dir, sizeof dir, "r53");
    harness_start(&h, dir, NULL, NULL);
    browser b1, b2;
    b_open(&b1, h.srv.cfg.http_port);
    b_open(&b2, h.srv.cfg.http_port);
    b_add(&b1);
    b_add(&b2);
    pump(duration * 1000.0);
    static double all[400000];
    int na = 0;
    double growth = 0;
    browser *bs[2] = {&b1, &b2};
    for (int k = 0; k < 2; k++) {
        static double d[200000];
        int nd = 0;
        for (int i = 0; i < bs[k]->n; i++) {
            uj_doc doc;
            if (!m_kind(bs[k], i, &doc, "data")) continue;
            int items = uj_get(&doc, 0, "items");
            for (int it = uj_first(&doc, items); it >= 0; it = uj_next_item(&doc, items, it))
                if (nd < 200000) d[nd++] = bs[k]->t[i] - uj_num(&doc, uj_get(&doc, it, "rx"));
        }
        int q = nd / 5;
        static double first[50000], last[50000];
        memcpy(first, d, sizeof(double) * (size_t)q);
        memcpy(last, d + nd - q, sizeof(double) * (size_t)q);
        double g = median(last, q) - median(first, q);
        if (g > growth) growth = g;
        for (int i = 0; i < nd && na < 400000; i++) all[na++] = d[i];
    }
    qsort(all, (size_t)na, sizeof all[0], cmp_d);
    double p95 = na ? all[(int)(0.95 * (na - 1))] : 1e9;
    b_close(&b1);
    b_close(&b2);
    b_free(&b1);
    b_free(&b2);
    harness_stop(&h);
    char value[96], note[200];
    snprintf(value, sizeof value, "p95 %.1f ms, growth %+.1f ms", p95, growth);
    snprintf(note, sizeof note, "%.0f s, 2 browsers, %d samples; delay = gateway receive -> browser receive%s",
             duration, na, LONG_RUN ? "" : "; quick run (--long for 10 min)");
    res_record("R5.3", "browser_delay_two_browsers", "p95 delay < 100 ms; no growing delay", value,
               p95 < 100 && growth < 20, note);
}

static void t_R5_4_owners(void)
{
    static const struct {
        const char *json;
        int owners; /* bits: 1 m2, 2 m3, 4 m4 */
    } cases[] = {
        {"\"cmd\":\"reset\"", 2},
        {"\"cmd\":\"start\"", 2},
        {"\"cmd\":\"set\",\"param\":\"kp\",\"value\":1.4", 2},
        {"\"cmd\":\"set\",\"param\":\"freq_hz\",\"value\":0.3", 4},
        {"\"cmd\":\"set\",\"param\":\"threshold\",\"value\":180", 1},
        {"\"cmd\":\"recalibrate\"", 1},
        {"\"cmd\":\"mode\",\"mode\":\"sine\"", 6},
        {"\"cmd\":\"stop\"", 2},
    };
    int nc = (int)(sizeof cases / sizeof cases[0]);
    harness h;
    char dir[1100];
    dir_for(dir, sizeof dir, "r54");
    harness_start(&h, dir, NULL, NULL);
    browser b;
    b_open(&b, h.srv.cfg.http_port);
    b_add(&b);
    b_send(&b, "{\"ws\":\"control\",\"action\":\"take\"}");
    pump(300);
    int confirmed = 0, right = 0;
    char states[400] = "";
    for (int i = 0; i < nc; i++) {
        long before[3];
        for (int k = 0; k < 3; k++) before[k] = h.mocks.commands_seen[k];
        char msg[256], st[16] = "?";
        snprintf(msg, sizeof msg, "{\"ws\":\"cmd\",\"client_req\":%d,%s}", i, cases[i].json);
        b_send(&b, msg);
        wait_cmd_state(&b, i, "", 3000, NULL, st);
        int reached = 0;
        for (int k = 0; k < 3; k++)
            if (h.mocks.commands_seen[k] > before[k]) reached |= 1 << k;
        confirmed += !strcmp(st, "confirmed");
        right += reached == cases[i].owners;
        size_t l = strlen(states);
        snprintf(states + l, sizeof states - l, "%s%.12s:%s", i ? "; " : "", cases[i].json + 7, st);
    }
    pump(200);
    int markers = count_events(&b, "marker");
    b_close(&b);
    b_free(&b);
    harness_stop(&h);
    char value[96];
    snprintf(value, sizeof value, "%d/%d confirmed, %d markers, %d/%d at their owner", confirmed, nc, markers, right, nc);
    res_record("R5.4", "commands_reach_owner_and_are_confirmed", "every command to its owner, ack + marker", value,
               confirmed == nc && right == nc && markers == nc, states);
}

/* The Studio mock must publish the zone through the gateway, including the
 * transition from the countdown to a scored point. No browser-side simulation. */
static void t_studio_zone(void)
{
    static const char *const cmds[] = {
        "{\"ws\":\"cmd\",\"client_req\":1,\"cmd\":\"reset\"}",
        "{\"ws\":\"cmd\",\"client_req\":2,\"cmd\":\"mode\",\"mode\":\"game\"}",
        "{\"ws\":\"cmd\",\"client_req\":3,\"cmd\":\"start\"}"
    };
    harness h;
    browser b = {0};
    char dir[1100];
    dir_for(dir, sizeof dir, "studio");
    int ok = harness_start(&h, dir, NULL, NULL) == 0 && b_open(&b, h.srv.cfg.http_port) == 0;
    int countdown = 0, inside = 0, scored = 0;
    if (ok) {
        h.mocks.zone_demo = 1;
        b_add(&b);
        b_send(&b, "{\"ws\":\"control\",\"action\":\"take\"}");
        pump(200);
        for (int k = 0; ok && k < 3; k++) {
            b_send(&b, cmds[k]);
            ok = wait_cmd_state(&b, k + 1, "confirmed", 2000, NULL, NULL);
        }
        double end = ev_now_ms() + 10000;
        int next = 0;
        while (ok && !scored && ev_now_ms() < end) {
            pump(30);
            for (; next < b.n; next++) {
                uj_doc d;
                if (!m_kind(&b, next, &d, "data")) continue;
                int items = uj_get(&d, 0, "items");
                for (int i = uj_first(&d, items); i >= 0; i = uj_next_item(&d, items, i)) {
                    int m = uj_get(&d, i, "msg");
                    if (!uj_str_eq(&d, uj_get(&d, m, "mode"), "game")) continue;
                    int phase = (int)uj_i64(&d, uj_get(&d, m, "game_phase"));
                    if (phase == UC_GAME_COUNTDOWN) countdown = 1;
                    if (phase != UC_GAME_PLAYING) continue;
                    int zone = uj_get(&d, m, "game_zone");
                    ok &= uj_is_num(&d, zone) && uj_i64(&d, zone) >= 0 && uj_i64(&d, zone) < GAME_ZONES;
                    if (uj_bool(&d, uj_get(&d, m, "game_in_zone"))) inside = 1;
                    if (uj_i64(&d, uj_get(&d, m, "game_score")) > 0) scored = 1;
                }
            }
        }
        b_close(&b);
    }
    b_free(&b);
    harness_stop(&h);
    char value[96];
    snprintf(value, sizeof value, "countdown=%d inside=%d scored=%d", countdown, inside, scored);
    res_record("R5.4", "studio_zone_demo", "game commands confirmed and scoring visible over WebSocket",
               value, ok && countdown && inside && scored, "mock modules and automatic player");
}

static void t_R5_4_unconfirmed(void)
{
    harness h;
    char dir[1100];
    dir_for(dir, sizeof dir, "r54b");
    harness_start(&h, dir, "m4", NULL);
    browser b;
    b_open(&b, h.srv.cfg.http_port);
    b_add(&b);
    b_send(&b, "{\"ws\":\"control\",\"action\":\"take\"}");
    pump(200);
    double lo = 1e9, hi = -1e9;
    int ok = 1;
    for (int i = 0; i < 10; i++) {
        char msg[160];
        snprintf(msg, sizeof msg, "{\"ws\":\"cmd\",\"client_req\":%d,\"cmd\":\"set\",\"param\":\"freq_hz\",\"value\":%.2f}",
                 i, 0.2 + 0.01 * i);
        b_send(&b, msg);
        double tp = 0, tu = 0;
        int a = wait_cmd_state(&b, i, "pending", 2000, &tp, NULL);
        int u = wait_cmd_state(&b, i, "unconfirmed", 2000, &tu, NULL);
        if (!a || !u) {
            ok = 0;
            continue;
        }
        double dt = tu - tp;
        if (dt < lo) lo = dt;
        if (dt > hi) hi = dt;
        ok &= dt >= 450 && dt <= 550;
    }
    b_close(&b);
    b_free(&b);
    harness_stop(&h);
    char value[64];
    snprintf(value, sizeof value, "%.0f\xe2\x80\x93%.0f ms", lo, hi);
    res_record("R5.4", "ignored_command_unconfirmed_after_500ms", "unconfirmed after 500 \xc2\xb1 50 ms", value, ok,
               "10 commands to a silent mock M4");
}

static void t_R5_5(void)
{
    harness h;
    char dir[1100];
    dir_for(dir, sizeof dir, "r55");
    harness_start(&h, dir, NULL, NULL);
    browser a, b;
    b_open(&a, h.srv.cfg.http_port);
    b_open(&b, h.srv.cfg.http_port);
    b_add(&a);
    b_add(&b);
    pump(100);
    b_send(&a, "{\"ws\":\"control\",\"action\":\"take\"}");
    pump(50);
    b_send(&b, "{\"ws\":\"control\",\"action\":\"take\"}");
    pump(200);
    int held = h.srv.core.controller == hello_client(&a);
    int b_refused = count_reason(&b, "error", "control_held") > 0;
    b_send(&b, "{\"ws\":\"cmd\",\"client_req\":1,\"cmd\":\"start\"}");
    pump(200);
    int b_cmd_refused = count_reason(&b, "error", "not_controller") > 0;
    b_close(&a); /* controller leaves: control is free again */
    pump(200);
    b_send(&b, "{\"ws\":\"control\",\"action\":\"take\"}");
    pump(200);
    int handover = h.srv.core.controller == hello_client(&b);
    /* stop mock M4 and time until a health event shows it offline */
    h.mocks.only[2] = 0;
    double t_stop = gw_now(), off_at = -1;
    int from = b.n;
    double end = ev_now_ms() + 6000;
    while (off_at < 0 && ev_now_ms() < end) {
        pump(5);
        for (int i = from; i < b.n && off_at < 0; i++) {
            uj_doc d;
            if (!m_kind(&b, i, &d, "event")) continue;
            int m = uj_get(&d, 0, "msg");
            if (!uj_str_eq(&d, uj_get(&d, m, "type"), "health")) continue;
            int on = uj_get(&d, uj_get(&d, uj_get(&d, m, "modules"), "m4"), "online");
            if (d.tok[on].type == UJ_FALSE) off_at = b.t[i];
        }
        from = b.n;
    }
    b_close(&b);
    b_free(&a);
    b_free(&b);
    harness_stop(&h);
    int control_ok = held && b_refused && b_cmd_refused && handover;
    char value[96];
    if (off_at >= 0) snprintf(value, sizeof value, "control ok %s, offline after %.0f ms", control_ok ? "yes" : "no", off_at - t_stop);
    else snprintf(value, sizeof value, "control ok %s, offline not shown", control_ok ? "yes" : "no");
    res_record("R5.5", "one_controller_and_offline_module", "one controller; offline shown within 4 s", value,
               control_ok && off_at >= 0 && off_at - t_stop <= 4000, "");
}

/* ---- R5.6 ---- */
typedef struct {
    char key[160];
    double rx;
} in_rec;

static int read_ins(const char *path, in_rec **out)
{
    gw_lines r;
    if (gw_lines_open(&r, path) != 0) return 0;
    int n = 0, cap = 4096;
    *out = (in_rec *)malloc(sizeof(in_rec) * (size_t)cap);
    long len;
    static uj_tok t[4096];
    while ((len = gw_lines_next(&r)) >= 0) {
        uj_doc d;
        if (len == 0 || uj_parse(&d, r.line, (size_t)len, t, 4096) != UJ_OK) continue;
        if (!uj_str_eq(&d, uj_get(&d, 0, "dir"), "in")) continue;
        int m = uj_get(&d, 0, "msg");
        if (n == cap) {
            cap *= 2;
            *out = (in_rec *)realloc(*out, sizeof(in_rec) * (size_t)cap);
        }
        char type[24] = "", src[8] = "";
        uj_str(&d, uj_get(&d, m, "type"), type, sizeof type);
        uj_str(&d, uj_get(&d, m, "src"), src, sizeof src);
        snprintf((*out)[n].key, sizeof (*out)[n].key, "%s|%s|%lld|%lld", type, src,
                 (long long)uj_i64(&d, uj_get(&d, m, "session")), (long long)uj_i64(&d, uj_get(&d, m, "t")));
        (*out)[n].rx = uj_num(&d, uj_get(&d, 0, "rx"));
        n++;
    }
    gw_lines_close(&r);
    return n;
}

static int log_valid(const char *path)
{
    gw_lines r;
    if (gw_lines_open(&r, path) != 0) return 0;
    uc_logcheck c;
    uc_logcheck_init(&c, 1, NULL, NULL);
    long n;
    while ((n = gw_lines_next(&r)) >= 0) uc_logcheck_line(&c, r.line, (size_t)n);
    gw_lines_close(&r);
    return c.problems == 0;
}

static void t_R5_6(void)
{
    double rec_s = LONG_RUN ? 60.0 : 8.0;
    char dir_a[1100], dir_b[1100], first[1100], second[1100];
    dir_for(dir_a, sizeof dir_a, "r56a");
    dir_for(dir_b, sizeof dir_b, "r56b");
    harness h;
    harness_start(&h, dir_a, NULL, NULL);
    browser b;
    b_open(&b, h.srv.cfg.http_port);
    b_add(&b);
    b_send(&b, "{\"ws\":\"control\",\"action\":\"take\"}");
    static const char *const cmds[3] = {"\"cmd\":\"reset\"", "\"cmd\":\"start\"",
                                        "\"cmd\":\"set\",\"param\":\"kp\",\"value\":1.3"};
    for (int i = 0; i < 3; i++) {
        pump(rec_s * 250.0);
        char m[160];
        snprintf(m, sizeof m, "{\"ws\":\"cmd\",\"client_req\":%d,%s}", i, cmds[i]);
        b_send(&b, m);
    }
    pump(rec_s * 250.0);
    b_close(&b);
    b_free(&b);
    snprintf(first, sizeof first, "%s", h.srv.log.path);
    harness_stop(&h);

    harness_start(&h, dir_b, NULL, first);
    b_open(&b, h.srv.cfg.http_port);
    b_add(&b);
    b_send(&b, "{\"ws\":\"control\",\"action\":\"take\"}");
    pump(100);
    for (int i = 0; i < 5; i++) { /* commands during replay: none may be sent */
        char m[96];
        snprintf(m, sizeof m, "{\"ws\":\"cmd\",\"client_req\":%d,\"cmd\":\"start\"}", i);
        b_send(&b, m);
    }
    double end = ev_now_ms() + rec_s * 3000.0;
    while (!h.srv.replay_done && ev_now_ms() < end) pump(10);
    pump(200);
    int refused = count_reason(&b, "cmd_state", "replay_mode");
    long received = h.mocks.commands_seen[0] + h.mocks.commands_seen[1] + h.mocks.commands_seen[2];
    long udp_sent = h.srv.core.udp_sent;
    b_close(&b);
    b_free(&b);
    snprintf(second, sizeof second, "%s", h.srv.log.path);
    harness_stop(&h);

    in_rec *a = NULL, *c = NULL;
    int na = read_ins(first, &a), nc = read_ins(second, &c);
    int same = na == nc && na > 0;
    for (int i = 0; same && i < na; i++) same = !strcmp(a[i].key, c[i].key);
    double *err = (double *)malloc(sizeof(double) * (size_t)(na ? na : 1));
    int ne = 0;
    for (int i = 0; i < na && i < nc; i++) err[ne++] = fabs((c[i].rx - c[0].rx) - (a[i].rx - a[0].rx));
    double med = ne ? median(err, ne) : 1e9;
    int valid = log_valid(first) && log_valid(second);
    free(a);
    free(c);
    free(err);
    char value[128], note[160];
    snprintf(value, sizeof value, "%d msgs same=%s, median err %.2f ms, sent %ld", na, same ? "yes" : "no", med, received);
    snprintf(note, sizeof note, "%.0f s session; replay refused %d commands; both logs pass the contract validator: %s",
             rec_s, refused, valid ? "yes" : "no");
    res_record("R5.6", "log_replay_log_again_and_no_commands",
               "same messages and order; median timing error < 10 ms; no command sent in replay", value,
               same && med < 10 && refused == 5 && received == 0 && udp_sent == 0 && valid, note);
}

static void t_R5_7(void)
{
    harness h;
    char dir[1100], log1[1100], log2[1100];
    dir_for(dir, sizeof dir, "r57");
    harness_start(&h, dir, NULL, NULL);
    browser b;
    b_open(&b, h.srv.cfg.http_port);
    b_add(&b);
    pump(300);
    snprintf(log1, sizeof log1, "%s", h.srv.log.path);
    gw_server_cfg cfg = h.srv.cfg; /* same ports */
    long m3_before = h.mocks.commands_seen[1];
    gw_server_stop(&h.srv); /* gateway killed during a run */
    h.have_srv = 0;
    pump(500);
    b_drain(&b);
    int b_closed = !b.open;
    double t_restart = ev_now_ms();
    ev_sleep_ms(1100); /* a new second: a new session file name */
    if (gw_server_start(&h.srv, &h.loop, &cfg) == 0) h.have_srv = 1;
    h.mocks.gw_port = h.srv.cfg.udp_port;
    /* the browser reconnects as the dashboard does (retry) */
    double live_after = -1;
    while (ev_now_ms() - t_restart < 5000 && live_after < 0) {
        browser b2;
        if (b_open(&b2, cfg.http_port) == 0) {
            b_add(&b2);
            double end = ev_now_ms() + 3000;
            while (ev_now_ms() < end && !count_kind(&b2, "data")) pump(5);
            if (count_kind(&b2, "data")) live_after = (ev_now_ms() - t_restart) / 1000.0 - 1.1;
            b_close(&b2);
        }
        b_free(&b2);
        if (live_after < 0) pump(500);
    }
    snprintf(log2, sizeof log2, "%s", h.srv.log.path);
    int mocks_ok = h.mocks.sock[0] != EV_BADSOCK && h.mocks.commands_seen[1] == m3_before;
    b_close(&b);
    b_free(&b);
    harness_stop(&h);
    int new_log = strcmp(log1, log2) != 0 && ev_file_exists(log2);
    char value[128];
    snprintf(value, sizeof value, "mocks running %s, browser told %s, new log %s, live after %.2f s",
             mocks_ok ? "yes" : "no", b_closed ? "yes" : "no", new_log ? "yes" : "no", live_after);
    res_record("R5.7", "gateway_restart_is_harmless", "modules see no error; new session file; browsers live within 3 s",
               value, mocks_ok && new_log && live_after >= 0 && live_after < 3, "restart time excludes the 1.1 s wait for a new file name");
}

static void t_R5_9b_live(void)
{
    harness h;
    char dir[1100], path[1100];
    dir_for(dir, sizeof dir, "r59");
    harness_start(&h, dir, NULL, NULL);
    browser b;
    b_open(&b, h.srv.cfg.http_port);
    b_add(&b);
    b_send(&b, "{\"ws\":\"control\",\"action\":\"take\"}");
    b_send(&b, "{\"ws\":\"cmd\",\"client_req\":1,\"cmd\":\"reset\"}");
    pump(300);
    b_send(&b, "{\"ws\":\"cmd\",\"client_req\":2,\"cmd\":\"start\"}");
    pump(4000); /* settle at 500 mm */
    b_send(&b, "{\"ws\":\"cmd\",\"client_req\":3,\"cmd\":\"set\",\"param\":\"target_mm\",\"value\":300}");
    pump(4000);
    b_close(&b);
    b_free(&b);
    snprintf(path, sizeof path, "%s", h.srv.log.path);
    harness_stop(&h);
    static gw_trace_result r;
    int ok = gw_trace(path, "target_mm", -1, 0, &r) == 0;
    char value[200] = "no command";
    if (ok)
        snprintf(value, sizeof value, "command 0, ack %+.1f, target %+.1f, speed %+.1f, ball %+.1f ms",
                 r.times[1] - r.t_cmd, r.times[2] - r.t_cmd, r.times[3] - r.t_cmd, r.times[4] - r.t_cmd);
    res_record("R5.9", "trace_finds_five_events_in_order", "trace: five events found in the right order", value,
               ok && r.complete && r.in_order, "session with mock modules and a known change target_mm 500 -> 300");
    gw_trace_free(&r);
}

static void t_R5_9b_synthetic(void)
{
    char path[1100];
    snprintf(path, sizeof path, "%s/synthetic.jsonl", TMP);
    FILE *f = fopen(path, "wb");
    const double T[5] = {1000.0, 1040.0, 1070.0, 1103.0, 1900.0};
    fprintf(f, "{\"log\": \"ultrasonik-session\", \"contract\": \"1.2.0\", \"started\": \"x\"}\n");
#define ST(rx, tg, rpm) fprintf(f, "{\"rx\":%g,\"dir\":\"in\",\"peer\":\"m3\",\"msg\":{\"type\":\"status\",\"src\":\"m3\",\"session\":1,\"t\":1,\"state\":\"run\",\"fault\":\"none\",\"mode\":\"hold\",\"target_mm\":%g,\"rpm\":%g,\"bottom_power_pm\":0,\"top_power_pm\":0}}\n", (double)(rx), (double)(tg), (double)(rpm))
#define HH(rx, h) fprintf(f, "{\"rx\":%g,\"dir\":\"in\",\"peer\":\"m2\",\"msg\":{\"type\":\"height\",\"src\":\"m2\",\"session\":1,\"t\":1,\"raw_mm\":%g,\"raw_valid\":true,\"filt_mm\":%g,\"vel_mm_s\":0,\"filt_valid\":true,\"bridged\":false,\"frame\":1,\"capture_us\":1,\"fps\":60}}\n", (double)(rx), (double)(h), (double)(h))
    ST(900, 500, 3000);
    HH(950, 500);
    fprintf(f, "{\"rx\":%g,\"dir\":\"out\",\"peer\":\"m3\",\"msg\":{\"type\":\"command\",\"src\":\"m5\",\"session\":9,\"t\":1,\"request_id\":77,\"cmd\":\"set\",\"param\":\"target_mm\",\"value\":300}}\n", T[0]);
    HH(1010, 500);
    ST(1030, 500, 3000);
    fprintf(f, "{\"rx\":%g,\"dir\":\"in\",\"peer\":\"m3\",\"msg\":{\"type\":\"ack\",\"src\":\"m3\",\"session\":1,\"t\":1,\"request_id\":77,\"cmd\":\"set\",\"ok\":true,\"reason\":\"ok\"}}\n", T[1]);
    ST(T[2], 300, 3000);
    ST(T[3], 300, 2600);
    HH(1500, 400);
    HH(T[4], 315);
    fclose(f);
    static gw_trace_result r;
    int ok = gw_trace(path, NULL, 77, 0, &r) == 0 && r.complete && r.in_order;
    for (int k = 0; ok && k < 5; k++) ok = fabs(r.times[k] - T[k]) < 1e-9;
    res_record("R5.9", "trace_on_synthetic_session_with_known_times", "the five events at their known times",
               ok ? "all five exact" : "differs", ok, "hand-written session: 1000, 1040, 1070, 1103, 1900 ms");
    gw_trace_free(&r);
}

static void t_address_learned(void)
{
    static gw_core g;
    gw_config cfg;
    gw_config_defaults(&cfg);
    gw_io io = {io_udp, io_client, io_bcast, io_clock, NULL};
    gw_core_init(&g, &cfg, &io, NULL);
    sent_count = 0;
    client_n = 0;
    int cid = gw_connect(&g);
    const char *take = "{\"ws\":\"control\",\"action\":\"take\"}", *start1 = "{\"ws\":\"cmd\",\"client_req\":1,\"cmd\":\"start\"}",
               *start2 = "{\"ws\":\"cmd\",\"client_req\":2,\"cmd\":\"start\"}";
    gw_on_client(&g, cid, take, strlen(take));
    gw_on_client(&g, cid, start1, strlen(start1));
    int refused = 0;
    for (int k = 0; k < client_n; k++) refused |= strstr(client_out[k], "module_address_unknown") != NULL;
    int none_sent = sent_count == 0;
    const char *st = "{\"type\":\"status\",\"src\":\"m3\",\"session\":5,\"t\":1,\"state\":\"idle\",\"fault\":\"none\","
                     "\"mode\":\"hold\",\"rpm\":0,\"bottom_power_pm\":0,\"top_power_pm\":0}";
    gw_on_datagram(&g, st, strlen(st), "192.168.137.23", 50000);
    gw_on_client(&g, cid, start2, strlen(start2));
    int ok = refused && none_sent && sent_count == 1 && !strcmp(sent_host, "192.168.137.23") && sent_port == 5005;
    res_record("R5.4", "module_address_learned_from_its_messages",
               "before any message: refused, nothing sent; after: to the address it sent from, contract port",
               ok ? "192.168.137.23:5005" : "wrong", ok, "host \"auto\" (the default)");
}

int main(int argc, char **argv)
{
    const char *only = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--long")) LONG_RUN = 1;
        else if (!strcmp(argv[i], "--only") && i + 1 < argc) only = argv[++i];
    }
    if (getenv("M5_LONG") && !strcmp(getenv("M5_LONG"), "1")) LONG_RUN = 1;
    ev_platform_init();
    snprintf(TMP, sizeof TMP, "%s", getenv("M5_TMP") ? getenv("M5_TMP") : "m5_test_tmp");
    ev_mkdirs(TMP);
    static const struct {
        const char *name;
        void (*fn)(void);
    } tests[] = {{"R5.2a", t_R5_2_core}, {"R5.2b", t_R5_2_udp}, {"R5.3", t_R5_3}, {"R5.4a", t_R5_4_owners},
                 {"R5.4b", t_R5_4_unconfirmed}, {"R5.4c", t_address_learned}, {"studio", t_studio_zone},
                 {"R5.5", t_R5_5},
                 {"R5.6", t_R5_6}, {"R5.7", t_R5_7}, {"R5.9a", t_R5_9b_live}, {"R5.9b", t_R5_9b_synthetic}};
    for (unsigned k = 0; k < sizeof tests / sizeof tests[0]; k++) {
        if (only && !strstr(tests[k].name, only)) continue;
        printf("--- %s\n", tests[k].name);
        fflush(stdout);
        tests[k].fn();
    }
    ev_platform_shutdown();
    printf("gateway tests: %d failed\n", res_failures);
    return res_failures ? 1 : 0;
}
