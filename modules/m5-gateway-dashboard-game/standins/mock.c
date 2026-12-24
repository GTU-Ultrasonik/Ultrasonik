/* Mock M2, M3 and M4; see mock.h. */
#include "mock.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "uc_json.h"
#include "uc_msg.h"
#include "uc_tables.h"

static const char *const NAMES[3] = {"m2", "m3", "m4"};
#define P(name) (m->rig.params[UC_PARAM_##name])

static double r1(double v) { return floor(v * 10.0 + 0.5) / 10.0; }

/* Gaussian noise (Box-Muller over xorshift64*) */
static double uniform(mock_modules *m)
{
    m->rng ^= m->rng >> 12;
    m->rng ^= m->rng << 25;
    m->rng ^= m->rng >> 27;
    return ((double)((m->rng * 2685821657736338717ull) >> 11) + 0.5) / 9007199254740992.0;
}

static double gauss(mock_modules *m, double sigma)
{
    double u = uniform(m), v = uniform(m);
    return sigma * sqrt(-2.0 * log(u)) * cos(6.283185307179586 * v);
}

/* ---------------------------------------------------------------- plant */

static double wanted_target(mock_modules *m, double now_s)
{
    mock_rig *r = &m->rig;
    if (r->mode == UC_M3_MODE_GAME) return r->target;
    if (r->shape == UC_SHAPE_HOLD) return P(CENTRE_MM) != 0 ? P(CENTRE_MM) : P(TARGET_MM);
    double ph = 6.283185307179586 * P(FREQ_HZ) * (now_s - r->wave_t0);
    double s = sin(ph);
    if (r->shape == UC_SHAPE_SINE) return P(CENTRE_MM) + P(AMP_UP_MM) * s;
    return P(CENTRE_MM) + (s >= 0 ? P(AMP_UP_MM) : P(AMP_DOWN_MM)) * s;
}

/* blower speed lags the wanted speed, ball height follows the speed */
static void step(mock_modules *m, double dt, double now_s)
{
    mock_rig *r = &m->rig;
    double want = 0;
    if (r->state == UC_M3_STATE_LAUNCH || r->state == UC_M3_STATE_RUN) {
        r->target = wanted_target(m, now_s);
        double err = r->target - r->h;
        want = P(HOVER_RPM) + 2.5 * err - 0.8 * r->v;
        if (r->state == UC_M3_STATE_LAUNCH && r->h > 30) r->state = UC_M3_STATE_RUN;
    }
    if (want < 0) want = 0;
    if (want > 6000) want = 6000;
    r->rpm += (want - r->rpm) * (dt / 0.1 < 1.0 ? dt / 0.1 : 1.0);
    double hover = P(HOVER_RPM) > 1 ? P(HOVER_RPM) : 1;
    double q = r->rpm / hover;
    double acc = 9810.0 * (q * q - 1.0) * 0.25 - 2.0 * r->v; /* air push grows with speed; hover at hover_rpm */
    r->v += acc * dt;
    r->h += r->v * dt;
    if (r->h <= 0) {
        r->h = 0;
        if (r->v < 0) r->v = 0;
    }
    if (r->h >= 950) {
        r->h = 950;
        if (r->v > 0) r->v = 0;
    }
    r->model_h += (r->h - r->model_h) * (dt / 0.3 < 1.0 ? dt / 0.3 : 1.0);
}

/* ---------------------------------------------------------------- sending */

static void begin(mock_modules *m, uj_w *w, char *buf, size_t cap, int k, const char *type)
{
    uj_w_init(w, buf, cap);
    uj_w_obj(w);
    uj_w_key(w, "type"); uj_w_str(w, type);
    uj_w_key(w, "src"); uj_w_str(w, NAMES[k]);
    uj_w_key(w, "session"); uj_w_uint(w, m->session[k]);
    uj_w_key(w, "t"); uj_w_int(w, (int64_t)floor(ev_now_ms()));
}

static void finish_send(mock_modules *m, uj_w *w, int k)
{
    uj_w_obj_end(w);
    int n = uj_w_finish(w);
    if (n > 0 && m->only[k]) ev_sendto(m->sock[k], w->buf, (size_t)n, m->gw_host, m->gw_port);
}

static void send_periodic(mock_modules *m, double now)
{
    mock_rig *r = &m->rig;
    char buf[1400];
    uj_w w;
    m->frame++;
    double h = r->h + gauss(m, 1.5);
    begin(m, &w, buf, sizeof buf, 0, "height");
    uj_w_key(&w, "raw_mm"); uj_w_num(&w, r1(h));
    uj_w_key(&w, "raw_valid"); uj_w_bool(&w, 1);
    uj_w_key(&w, "filt_mm"); uj_w_num(&w, r1(r->h));
    uj_w_key(&w, "vel_mm_s"); uj_w_num(&w, r1(r->v));
    uj_w_key(&w, "filt_valid"); uj_w_bool(&w, 1);
    uj_w_key(&w, "bridged"); uj_w_bool(&w, 0);
    uj_w_key(&w, "frame"); uj_w_int(&w, m->frame);
    uj_w_key(&w, "capture_us"); uj_w_int(&w, (int64_t)(now * 1000.0));
    uj_w_key(&w, "fps"); uj_w_num(&w, 60.0);
    finish_send(m, &w, 0);
    if (now < m->next_30) return;
    m->next_30 += 1000.0 / 30.0;
    if (m->next_30 < now) m->next_30 = now + 1000.0 / 30.0;
    int flying = r->state == UC_M3_STATE_LAUNCH || r->state == UC_M3_STATE_RUN;
    begin(m, &w, buf, sizeof buf, 1, "status");
    uj_w_key(&w, "state"); uj_w_str(&w, uc_enum_name(UC_ENUM_M3_STATE, r->state));
    uj_w_key(&w, "fault"); uj_w_str(&w, uc_enum_name(UC_ENUM_M3_FAULT, r->fault));
    uj_w_key(&w, "mode"); uj_w_str(&w, uc_enum_name(UC_ENUM_M3_MODE, r->mode));
    uj_w_key(&w, "target_valid"); uj_w_bool(&w, 1);
    uj_w_key(&w, "target_mm"); uj_w_num(&w, r1(r->target));
    uj_w_key(&w, "h_used_mm"); uj_w_num(&w, r1(r->h));
    uj_w_key(&w, "n_wanted_rpm"); uj_w_int(&w, (int64_t)floor(r->rpm + 0.5));
    uj_w_key(&w, "rpm"); uj_w_int(&w, (int64_t)floor(r->rpm + 0.5));
    uj_w_key(&w, "bottom_power_pm"); uj_w_int(&w, (int64_t)floor(r->rpm / 6.0 + 0.5));
    uj_w_key(&w, "top_power_pm"); uj_w_int(&w, 0);
    uj_w_key(&w, "top_level"); uj_w_int(&w, 0);
    uj_w_key(&w, "m1_state"); uj_w_int(&w, flying ? UC_M1_STATE_RUN : UC_M1_STATE_ARMED);
    uj_w_key(&w, "m1_fault_code"); uj_w_int(&w, UC_M1_FAULT_NONE);
    int demo = m->zone_demo && r->mode == UC_M3_MODE_GAME;
    uj_w_key(&w, "game_phase"); uj_w_int(&w, demo ? m->game.phase : 0);
    uj_w_key(&w, "game_score"); uj_w_int(&w, demo ? m->game.score : r->score);
    if (demo) {
        uj_w_key(&w, "game_zone"); uj_w_int(&w, m->game.zone);
        uj_w_key(&w, "game_in_zone"); uj_w_bool(&w, m->game.in_zone);
    }
    uj_w_key(&w, "ball_stuck"); uj_w_bool(&w, 0);
    finish_send(m, &w, 1);
    begin(m, &w, buf, sizeof buf, 2, "target_points");
    uj_w_key(&w, "points");
    uj_w_arr(&w);
    int64_t tm = (int64_t)floor(now);
    for (int i = 0; i < 7; i++) {
        uj_w_obj(&w);
        uj_w_key(&w, "t"); uj_w_int(&w, tm + 33 * i);
        uj_w_key(&w, "h"); uj_w_num(&w, r1(wanted_target(m, now / 1000.0 + 0.033 * i)));
        uj_w_key(&w, "ff"); uj_w_int(&w, 0);
        uj_w_key(&w, "top"); uj_w_int(&w, 0);
        uj_w_obj_end(&w);
    }
    uj_w_arr_end(&w);
    finish_send(m, &w, 2);
    begin(m, &w, buf, sizeof buf, 2, "model_height");
    uj_w_key(&w, "h_mm"); uj_w_num(&w, r1(r->model_h));
    uj_w_key(&w, "valid"); uj_w_bool(&w, 1);
    uj_w_key(&w, "reset"); uj_w_bool(&w, 0);
    finish_send(m, &w, 2);
}

/* Local preview only. The virtual player aims for the lit interval on the
 * 100..900 mm rig. The board core owns countdown, hysteresis and scoring. */
static void play_zone(mock_modules *m, uint32_t now)
{
    mock_rig *r = &m->rig;
    game_t *g = &m->game;
    if (r->mode != UC_M3_MODE_GAME || (r->state != UC_M3_STATE_LAUNCH && r->state != UC_M3_STATE_RUN))
        return;
    uc_game_in_t in = {(int16_t)(r->h + 0.5), 100, 900, 1, 3};
    game_on_game_in(g, &in, now);
    game_buttons(g, g->phase == UC_GAME_WAITING, false, now);
    game_tick(g, now);
    if (g->phase == UC_GAME_PLAYING)
        r->target = (game_strip_mm(g, g->zone) + game_strip_mm(g, g->zone + 1)) * 0.5;
    if (g->phase == UC_GAME_OVER) r->state = UC_M3_STATE_IDLE;
}

/* 60 Hz: integrate the plant in steps of at most 2 ms, then send */
static void on_timer(void *ud)
{
    mock_modules *m = (mock_modules *)ud;
    double now = ev_now_ms();
    if (m->zone_demo) play_zone(m, (uint32_t)(uint64_t)now);
    double dt = (now - m->last_step) / 1000.0;
    if (dt > 0.1) dt = 0.1;
    int n = (int)ceil(dt / 0.002);
    for (int k = 0; k < n; k++) step(m, dt / n, (now - (n - 1 - k) * dt / n * 1000.0) / 1000.0);
    m->last_step = now;
    send_periodic(m, now);
    ev_timer_arm(&m->timer, now + 1000.0 / 60.0);
}

/* ---------------------------------------------------------------- commands */

typedef struct {
    int ok;
    const char *reason;
    int has_param;
    char param[48];
    int applied_kind; /* 0 none, 1 null, 2 number text, 3 double */
    char applied_text[64];
    double applied;
} ack_t;

static void apply(mock_modules *m, int k, const uj_doc *d, ack_t *a)
{
    mock_rig *r = &m->rig;
    char cmd[16] = "";
    uj_str(d, uj_get(d, 0, "cmd"), cmd, sizeof cmd);
    a->ok = 0;
    a->reason = "unknown_command";
    if (!strcmp(cmd, "set")) {
        a->has_param = 1;
        uj_str(d, uj_get(d, 0, "param"), a->param, sizeof a->param);
        int vt = uj_get(d, 0, "value");
        double value = uj_num(d, vt);
        const uc_param *p = uc_param_by_name(a->param);
        int pi = uc_param_index(a->param);
        if (p && strcmp(p->owner, NAMES[k]) != 0) {
            a->applied_kind = 1;
            a->reason = "unknown_param";
            return;
        }
        a->reason = uc_check_parameter(a->param, uj_is_num(d, vt), value);
        if (strcmp(a->reason, "ok") != 0) {
            if (pi >= 0) {
                a->applied_kind = 3;
                a->applied = r->params[pi];
            } else {
                a->applied_kind = 1;
            }
            return;
        }
        if (k == 2 && (pi == UC_PARAM_AMP_UP_MM || pi == UC_PARAM_AMP_DOWN_MM || pi == UC_PARAM_CENTRE_MM)) {
            double c = P(CENTRE_MM), up = P(AMP_UP_MM), dn = P(AMP_DOWN_MM); /* M4's feasibility check, simplified */
            if (pi == UC_PARAM_CENTRE_MM) c = value;
            if (pi == UC_PARAM_AMP_UP_MM) up = value;
            if (pi == UC_PARAM_AMP_DOWN_MM) dn = value;
            if (c - dn < 40 || c + up > 900) {
                a->applied_kind = 3;
                a->applied = r->params[pi];
                a->reason = "infeasible";
                return;
            }
        }
        r->params[pi] = value;
        if (pi == UC_PARAM_TARGET_MM) P(CENTRE_MM) = value;
        a->ok = 1;
        a->reason = "ok";
        a->applied_kind = 2;
        size_t n;
        const char *raw = uj_raw(d, vt, &n);
        if (n >= sizeof a->applied_text) n = sizeof a->applied_text - 1;
        memcpy(a->applied_text, raw, n);
        a->applied_text[n] = '\0';
        return;
    }
    int flying = r->state == UC_M3_STATE_LAUNCH || r->state == UC_M3_STATE_RUN;
    if (k == 1) {
        if (!strcmp(cmd, "reset")) {
            if (r->state != UC_M3_STATE_FAULT) { a->reason = "wrong_state"; return; }
            r->state = UC_M3_STATE_IDLE;
            r->fault = UC_M3_FAULT_NONE;
            a->ok = 1; a->reason = "ok";
            return;
        }
        if (!strcmp(cmd, "start")) {
            if (r->state != UC_M3_STATE_IDLE) { a->reason = "wrong_state"; return; }
            r->state = UC_M3_STATE_LAUNCH;
            if (m->zone_demo && r->mode == UC_M3_MODE_GAME) {
                game_init(&m->game, NULL, ev_random32(), (uint32_t)(uint64_t)ev_now_ms());
                r->target = 500;
            }
            a->ok = 1; a->reason = "ok";
            return;
        }
        if (!strcmp(cmd, "stop")) {
            if (!flying) { a->reason = "wrong_state"; return; }
            r->state = UC_M3_STATE_IDLE;
            if (m->zone_demo) game_init(&m->game, NULL, 0, 0);
            a->ok = 1; a->reason = "ok";
            return;
        }
        if (!strcmp(cmd, "mode")) {
            int mi = uc_enum_index(UC_ENUM_M3_MODE, d, uj_get(d, 0, "mode"));
            if (mi < 0) return;
            if (mi == UC_M3_MODE_GAME && flying) { a->reason = "wrong_state"; return; }
            r->mode = mi;
            a->ok = 1; a->reason = "ok";
            return;
        }
    }
    if (k == 2 && !strcmp(cmd, "mode")) {
        int si = uc_enum_index(UC_ENUM_SHAPE, d, uj_get(d, 0, "mode"));
        if (si < 0) return;
        r->shape = si;
        r->wave_t0 = ev_now_ms() / 1000.0;
        a->ok = 1; a->reason = "ok";
        return;
    }
    if (k == 0 && !strcmp(cmd, "recalibrate")) {
        a->ok = 1; a->reason = "ok";
    }
}

static void send_ack_text(mock_modules *m, int k, const char *text)
{
    if (m->only[k]) ev_sendto(m->sock[k], text, strlen(text), m->gw_host, m->gw_port);
}

static void handle(mock_modules *m, int k, const char *data, size_t n)
{
    uj_tok t[UC_MAX_TOKENS];
    uj_doc d;
    char reason[200];
    if (!uc_decode(&d, data, n, t, UC_MAX_TOKENS, reason, sizeof reason)) return;
    if (!uj_str_eq(&d, uj_get(&d, 0, "type"), "command") || uc_validate(&d, 0, NULL, 0)) return;
    m->commands_seen[k]++;
    if (m->silent[k] || !m->only[k]) return;
    uint32_t session = (uint32_t)uj_i64(&d, uj_get(&d, 0, "session"));
    uint32_t rid = (uint32_t)uj_i64(&d, uj_get(&d, 0, "request_id"));
    if (m->have_last[k] && m->last_session[k] == session && m->last_rid[k] == rid) {
        send_ack_text(m, k, m->last_ack[k]); /* repeated: answer again, do not apply twice */
        return;
    }
    ack_t a;
    memset(&a, 0, sizeof a);
    apply(m, k, &d, &a);
    char cmd[16] = "";
    uj_str(&d, uj_get(&d, 0, "cmd"), cmd, sizeof cmd);
    uj_w w;
    begin(m, &w, m->last_ack[k], sizeof m->last_ack[k], k, "ack");
    uj_w_key(&w, "request_id"); uj_w_uint(&w, rid);
    uj_w_key(&w, "cmd"); uj_w_str(&w, cmd);
    uj_w_key(&w, "ok"); uj_w_bool(&w, a.ok);
    uj_w_key(&w, "pending"); uj_w_bool(&w, 0);
    if (a.has_param) {
        uj_w_key(&w, "param");
        uj_w_str(&w, a.param);
    }
    if (a.applied_kind) {
        uj_w_key(&w, "applied");
        if (a.applied_kind == 1) uj_w_null(&w);
        else if (a.applied_kind == 2) uj_w_raw(&w, a.applied_text, strlen(a.applied_text));
        else uj_w_num(&w, a.applied);
    }
    uj_w_key(&w, "reason"); uj_w_str(&w, a.reason);
    uj_w_obj_end(&w);
    if (uj_w_finish(&w) < 0) return;
    m->have_last[k] = 1;
    m->last_session[k] = session;
    m->last_rid[k] = rid;
    send_ack_text(m, k, m->last_ack[k]);
}

static void on_udp(void *ud, ev_sock s, int events)
{
    mock_modules *m = (mock_modules *)ud;
    (void)events;
    int k = 0;
    while (k < 3 && m->sock[k] != s) k++;
    if (k == 3) return;
    char buf[2048];
    for (;;) {
        long n = ev_recvfrom(s, buf, sizeof buf, NULL, 0, NULL);
        if (n < 0) break;
        handle(m, k, buf, (size_t)n);
    }
}

/* ---------------------------------------------------------------- start / stop */

static int listed(const char *list, const char *name)
{
    if (!list) return 0;
    size_t nl = strlen(name);
    for (const char *p = list; *p;) {
        while (*p == ',' || *p == ' ') p++;
        const char *e = p;
        while (*e && *e != ',') e++;
        if ((size_t)(e - p) == nl && strncmp(p, name, nl) == 0) return 1;
        p = e;
    }
    return 0;
}

int mock_start(mock_modules *m, ev_loop *loop, const char *gw_host, uint16_t gw_port, const char *only,
               const char *silent, const uint16_t *ports)
{
    memset(m, 0, sizeof *m);
    m->loop = loop;
    snprintf(m->gw_host, sizeof m->gw_host, "%s", gw_host);
    m->gw_port = gw_port;
    m->rng = 0x9E3779B97F4A7C15ull ^ ev_random32();
    static const uint16_t contract_ports[3] = {UC_PORT_M2_COMMAND, UC_PORT_M3_CONTROL, UC_PORT_M4_TRAJECTORY};
    mock_rig *r = &m->rig;
    r->state = UC_M3_STATE_FAULT;
    r->fault = UC_M3_FAULT_POWER_UP;
    r->mode = UC_M3_MODE_HOLD;
    r->shape = UC_SHAPE_HOLD;
    r->target = 500.0;
    for (int k = 0; k < uc_n_params && k < 32; k++) r->params[k] = uc_params[k].def;
    for (int k = 0; k < 3; k++) m->sock[k] = EV_BADSOCK;
    for (int k = 0; k < 3; k++) {
        m->only[k] = listed(only ? only : "m2,m3,m4", NAMES[k]);
        m->silent[k] = listed(silent, NAMES[k]);
        m->session[k] = ev_random32();
        m->sock[k] = ev_udp_open("127.0.0.1", ports ? ports[k] : contract_ports[k], &m->port[k], 0);
        if (m->sock[k] == EV_BADSOCK) {
            fprintf(stderr, "mock %s: cannot open UDP port %u (in use?)\n", NAMES[k],
                    ports ? ports[k] : contract_ports[k]);
            mock_stop(m);
            return -1;
        }
        ev_watch(loop, m->sock[k], EV_READ, on_udp, m);
    }
    m->last_step = ev_now_ms();
    m->next_30 = m->last_step;
    ev_timer_add(loop, &m->timer, on_timer, m);
    ev_timer_arm(&m->timer, m->last_step);
    return 0;
}

void mock_stop(mock_modules *m)
{
    for (int k = 0; k < 3; k++) {
        if (m->sock[k] != EV_BADSOCK) {
            ev_unwatch(m->loop, m->sock[k]);
            ev_close(m->sock[k]);
        }
        m->sock[k] = EV_BADSOCK;
    }
    ev_timer_remove(m->loop, &m->timer);
}
