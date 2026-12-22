#include "hil_game.h"

#include <math.h>
#include <string.h>

/* the script, see hil_game.h */
static const struct {
    double at;
    uint8_t zone;
    uint16_t knob;
} PLAN[] = {{0.0, 5, 1000}, {7.0, 2, 400}, {18.0, 4, 700}, {28.0, 1, 200}};
#define N_PLAN (sizeof PLAN / sizeof PLAN[0])
#define STOP_AT 6.0
#define MODE_AT 8.0
#define SILENT_FROM 25.0
#define SILENT_TO 28.0
#define OVER_AT 35.0
#define END_STOP_AT 36.5
#define N_MAX_RPM 5800u /* the board's default; the scenario does not change it */

unsigned hil_game_knob_rpm(unsigned knob_pm)
{
    return knob_pm ? 800u + (knob_pm * (N_MAX_RPM - 800u) + 500u) / 1000u : 0u;
}

static unsigned plan_at(double t)
{
    unsigned i = 0;
    for (unsigned k = 1; k < N_PLAN; k++)
        if (PLAN[k].at <= t) i = k;
    return i;
}

void hil_game_init(hil_game_t *g, hil_op_t *op, double hold_target_mm)
{
    /* the blower has reached its speed; the silent one starts after M3's 200 ms and the ramp down */
    static const double WINDOWS[HIL_GAME_WINDOWS][2] = {
        {16.0, 18.0}, {26.0, 28.0}, {33.0, 35.0}, {OVER_AT + 0.5, END_STOP_AT}};
    memset(g, 0, sizeof *g);
    g->hold_target_mm = hold_target_mm;
    g->session = hil_new_session();
    ct_decoder_init(&g->dec);
    for (unsigned i = 0; i < HIL_GAME_WINDOWS; i++) {
        double from = WINDOWS[i][0];
        bool off = (from >= SILENT_FROM && from < SILENT_TO) || from >= OVER_AT;
        g->win[i].from_s = from;
        g->win[i].to_s = WINDOWS[i][1];
        g->win[i].knob_pm = off ? 0u : PLAN[plan_at(from)].knob;
        g->win[i].want_rpm = hil_game_knob_rpm(g->win[i].knob_pm);
    }
    hil_op_schedule(op, STOP_AT, "stop", "");
    hil_op_schedule(op, MODE_AT, "mode", "\"mode\":\"game\""); /* mode changes only while not flying */
    hil_op_schedule(op, END_STOP_AT, "stop", "");
}

size_t hil_game_out(hil_game_t *g, double now, uint8_t *frame)
{
    const double period = 1.0 / 30.0;
    if (now < g->next_out) return 0;
    g->next_out = g->next_out + period > now ? g->next_out + period : now + period;
    if (now >= SILENT_FROM && now < SILENT_TO) return 0;
    bool over = now >= OVER_AT;
    unsigned i = plan_at(now);
    unsigned knob = over ? 0u : PLAN[i].knob, score = (unsigned)((over ? OVER_AT : now) * 10.0);
    const uint8_t p[CT_GAME_OUT_LEN] = {
        PLAN[i].zone, 1, over ? CT_GAME_PHASE_OVER : CT_GAME_PHASE_PLAYING, (uint8_t)(score & 0xFFu),
        (uint8_t)(score >> 8), (uint8_t)(knob & 0xFFu), (uint8_t)(knob >> 8)};
    g->sent++;
    return ct_encode_frame(frame, CT_GAME_OUT, g->session, g->seq++, p, sizeof p);
}

bool hil_game_in_due(hil_game_t *g, double now)
{
    if (now < g->next_in) return false;
    g->next_in = now + HIL_GAME_IN_PERIOD_S;
    return true;
}

static void on_game_in(hil_game_t *g, double now, uint32_t seq, const ct_game_in_t *m, double true_h_mm)
{
    if (g->n_in && seq != g->last_seq + 1u) g->seq_gaps++;
    g->last_seq = seq;
    g->n_in++;
    g->range_lo = m->range_lo_mm;
    g->range_hi = m->range_hi_mm;
    if (now >= 1.0 && now < END_STOP_AT) {
        if (!g->n_rate) g->first_rate_s = now;
        else if (now - g->last_rate_s > g->max_gap_s) g->max_gap_s = now - g->last_rate_s;
        g->last_rate_s = now;
        g->n_rate++;
    }
    for (unsigned i = 0; i < HIL_GAME_WINDOWS - 1u; i++) /* steady blower, not the game-over span */
        if (m->ball_mm != INT16_MIN && now >= g->win[i].from_s && now < g->win[i].to_s) {
            double e = fabs(m->ball_mm - true_h_mm);
            g->ball_err_sum += e;
            if (e > g->ball_err_max) g->ball_err_max = e;
            g->n_ball++;
        }
    if (now >= HIL_GAME_START_AT_S + 3.0 && now < END_STOP_AT) {
        g->n_flying++;
        if (m->game_enabled != 1u) g->n_flying_off++;
    }
    if (now >= 2.0 && now < STOP_AT && m->game_enabled) g->enabled_in_hold = true;
    if (now >= END_STOP_AT + 0.5 && m->game_enabled) g->enabled_after_stop = true;
}

static int16_t le16(const uint8_t *p) { return (int16_t)(uint16_t)(p[0] | (uint16_t)p[1] << 8); }

void hil_game_on_bytes(hil_game_t *g, double now, const uint8_t *p, size_t n, double true_h_mm)
{
    ct_frame_t f;
    for (size_t i = 0; i < n; i++)
        for (bool got = ct_decoder_feed(&g->dec, p[i], &f); got; got = ct_decoder_poll(&g->dec, &f))
            if (f.type == CT_GAME_IN && f.len == CT_GAME_IN_LEN) {
                ct_game_in_t m = {le16(&f.payload[0]), le16(&f.payload[2]), le16(&f.payload[4]), f.payload[6],
                                  f.payload[7]};
                on_game_in(g, now, f.seq, &m, true_h_mm);
            }
}

void hil_game_on_fan_cmd(hil_game_t *g, double now, const ct_fan_cmd_t *c)
{
    bool enable = (c->flags & CT_FCMD_ENABLE) != 0;
    if (enable && c->bottom_rpm > 0u && c->bottom_rpm < 800u) g->low_rpm_cmds++;
    for (unsigned i = 0; i < HIL_GAME_WINDOWS; i++) {
        hil_game_window_t *w = &g->win[i];
        if (now < w->from_s || now >= w->to_s) continue;
        if (!w->cmds || c->bottom_rpm < w->lo_rpm) w->lo_rpm = c->bottom_rpm;
        if (!w->cmds || c->bottom_rpm > w->hi_rpm) w->hi_rpm = c->bottom_rpm;
        w->cmds++;
        int d = (int)c->bottom_rpm - (int)w->want_rpm;
        if (!enable || d > 1 || d < -1) w->wrong++;
    }
}

void hil_game_on_status(hil_game_t *g, double now, const char *s, size_t n)
{
    char state[16] = "", mode[16] = "", fault[24] = "";
    double phase = -1.0, score = -1.0, target = 0.0;
    hil_json_str(s, n, "state", state, sizeof state);
    hil_json_str(s, n, "mode", mode, sizeof mode);
    hil_json_str(s, n, "fault", fault, sizeof fault);
    hil_json_num(s, n, "game_phase", &phase);
    hil_json_num(s, n, "game_score", &score);
    bool run = !strcmp(state, "run");
    if (now >= 3.0 && now < STOP_AT && run) { /* game_out while flying in hold mode changes nothing */
        g->n_hold++;
        if (strcmp(mode, "hold") || !hil_json_num(s, n, "target_mm", &target)) g->hold_bad++;
        else if (fabs(target - g->hold_target_mm) > g->hold_target_dev)
            g->hold_target_dev = fabs(target - g->hold_target_mm);
    }
    if (now >= HIL_GAME_START_AT_S + 3.0 && now < END_STOP_AT) {
        g->n_game++;
        if (!run || strcmp(mode, "game")) g->game_bad++;
    }
    if (now >= SILENT_FROM && now < SILENT_TO) {
        g->n_silent++;
        if (!run) g->silent_bad++;
    }
    if (now >= OVER_AT - 2.0 && now < OVER_AT) {
        g->have_late = true;
        g->late_phase = phase;
        g->late_score = score;
    }
    if (now >= OVER_AT + 0.5 && now < END_STOP_AT) {
        g->n_over++;
        if (!run || phase != CT_GAME_PHASE_OVER) g->over_bad++;
    }
    if (now >= END_STOP_AT + 0.5) {
        g->n_stopped++;
        if (strcmp(state, "idle") || strcmp(fault, "none")) g->stopped_bad++;
    }
}
