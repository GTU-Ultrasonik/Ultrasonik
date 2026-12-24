#include "hil_run.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "hil_plot.h"
#include "host.h"

#define SETTLED_BAND_MM 20.0
const char *const HIL_STATE_NAMES[4] = {"Idle", "Launch", "Run", "Fault"};

/* failure scenarios: the cause the board must report, the requirement, and the time limit to Fault
 * and to blowers off on the virtual board (the requirement's or tighter) and on a real one, where
 * the serial adapters add their delay */
static const struct {
    const char *name, *cause, *req;
    double limit_ms, board_limit_ms;
} FAULTS[] = {
    {"camera_loss", "no_height", "R3.5", 200.0, 200.0},    /* M2 silent */
    {"bridged_only", "no_height", "R3.6", 200.0, 200.0},   /* only predicted heights, no real one */
    {"repeated_frame", "no_height", "R3.5", 200.0, 200.0}, /* a stale camera frame with fresh sequence numbers */
    {"m2_restart", "no_height", "R3.5", 200.0, 200.0},     /* heights stop, come back from a new M2 session */
    {"m1_fault", "m1_fault", "R3.11", 20.0, 100.0},        /* M1 reports a blower fault (code 7) */
    {"estop", "estop", "R3.11", 20.0, 100.0},              /* E-stop pressed */
    {"fan_state_lost", "fan_state_lost", "R3.11", 100.0, 100.0},
};
#define N_FAULTS (sizeof FAULTS / sizeof FAULTS[0])

static int fault_index(const char *scenario)
{
    for (unsigned i = 0; i < N_FAULTS; i++)
        if (!strcmp(scenario, FAULTS[i].name)) return (int)i;
    return -1;
}

bool hil_is_fault_scenario(const char *name) { return fault_index(name) >= 0; }

/* ---------------- options */

/* The simulated ball from a JSON file: M4's model file (hover_rpm, terminal_velocity_mm_s and
 * tau_bottom_s; its other numbers are not used here), or m3_plant_params_t's own names. A file
 * without usable names is refused, never flown as the textbook ball. */
static bool load_plant(m3_plant_params_t *p, const char *path, char *err, size_t cap)
{
    static char text[16384];
    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(err, cap, "cannot read the plant parameters in %s", path);
        return false;
    }
    size_t n = fread(text, 1, sizeof text, f);
    fclose(f);
    const struct {
        const char *key;
        float *v;
    } K[] = {{"mass_kg", &p->mass_kg}, {"g", &p->g},         {"k_air", &p->k_air},
             {"c_drag", &p->c_drag},   {"tau_s", &p->tau_s}, {"rpm_min_run", &p->rpm_min_run},
             {"rpm_max", &p->rpm_max}, {"top_mm", &p->top_mm}};
    static const char *const M4[] = {"hover_rpm", "terminal_velocity_mm_s", "tau_bottom_s"};
    const char *why = NULL;
    unsigned own = 0, m4 = 0;
    double v, m[3] = {0.0, 0.0, 0.0};
    if (n == sizeof text) {
        why = "the file is too long";
        n--;
    }
    text[n] = '\0';
    for (unsigned i = 0; i < sizeof K / sizeof K[0]; i++)
        if (hil_json_num(text, n, K[i].key, &v)) *K[i].v = (float)v, own++;
    for (unsigned i = 0; i < 3; i++)
        if (hil_json_num(text, n, M4[i], &m[i])) m4++;
    if (!why && !own && !m4) why = "no known names (M4's hover_rpm, terminal_velocity_mm_s, tau_bottom_s; or k_air, c_drag, tau_s)";
    if (!why && own && m4) why = "M4's names and k_air, c_drag, tau_s, ... in one file";
    if (!why && m4 && m4 < 3) why = "needs all of hover_rpm, terminal_velocity_mm_s, tau_bottom_s";
    if (!why && m4 && !(m[0] >= 100.0 && m[0] <= 6000.0 && m[1] >= 100.0 && m[1] <= 30000.0 && m[2] >= 0.005 && m[2] <= 5.0))
        why = "hover_rpm, terminal_velocity_mm_s or tau_bottom_s is out of range";
    if (!why && m4) m3_plant_set_m4_model(p, (float)m[0], (float)m[1], (float)m[2]);
    if (!why && !(p->mass_kg > 0.0f && p->g > 0.0f && p->c_drag > 0.0f && p->k_air > 0.0f && p->tau_s > 0.0f))
        why = "mass_kg, g, k_air, c_drag and tau_s must be above 0";
    if (why) snprintf(err, cap, "cannot use the plant parameters in %s: %s", path, why);
    return why == NULL;
}

static bool copy(char *dst, size_t cap, const char *src)
{
    int n = snprintf(dst, cap, "%s", src);
    return n >= 0 && (size_t)n < cap;
}

bool hil_args_parse(hil_args_t *a, int argc, const char *const *argv, char *err, size_t cap)
{
    static const char *const OTHER[] = {"hold", "step", "targets", "commands", "game", "manual"};
    memset(a, 0, sizeof *a);
    copy(a->scenario, sizeof a->scenario, "hold");
    copy(a->output_dir, sizeof a->output_dir, "reports/generated");
    a->duration = 30.0;
    a->settle = 15.0;
    a->target = a->step_to = 500.0;
    a->step_from = 300.0;
    a->move_at = 4.0;
    a->noise_mm = a->model_scale = 1.0;
    a->fault_at = 10.0;
    a->amp = 100.0;
    a->freq = 0.2;
    a->max_delay = 0.150;
    a->restart = true;
    err[0] = '\0';

    /* the config file first, the options change it */
    const char *config = NULL, *plant = NULL;
    for (int i = 0; i + 1 < argc; i++) {
        if (!strcmp(argv[i], "--config")) config = argv[i + 1];
        if (!strcmp(argv[i], "--board") || !strcmp(argv[i], "--real-m1")) a->board = true;
    }
    if (argc > 0 && (!strcmp(argv[argc - 1], "--board") || !strcmp(argv[argc - 1], "--real-m1"))) a->board = true;
    hil_config_default(&a->cfg);
    char fitted[256] = "";
    if (config || a->board) {
        const char *path = config ? config : "config/hil_config.json";
        if (!hil_config_load(&a->cfg, path) && config) {
            snprintf(err, cap, "cannot read %s", config);
            return false;
        }
    }
    a->camera_delay = a->cfg.camera_delay_s;
    m3_plant_default_params(&a->plant);

    const struct {
        const char *key;
        double *v, lo, hi;
    } NUM[] = {{"--duration", &a->duration, 0.5, 86400.0}, {"--settle", &a->settle, 0.0, 86400.0},
               {"--target", &a->target, 100.0, 900.0},     {"--step-from", &a->step_from, 100.0, 900.0},
               {"--step-to", &a->step_to, 100.0, 900.0},   {"--move-at", &a->move_at, 0.0, 86400.0},
               {"--noise-mm", &a->noise_mm, 0.0, 100.0},   {"--drop", &a->drop, 0.0, 1.0},
               {"--model-scale", &a->model_scale, 0.1, 3.0}, {"--camera-delay", &a->camera_delay, 0.0, 4.0},
               {"--fault-at", &a->fault_at, 2.0, 86400.0}, {"--amp", &a->amp, 0.0, 400.0},
               {"--freq", &a->freq, 0.01, 2.0},            {"--max-delay", &a->max_delay, 0.0, 2.0},
               {"--net-load", &a->net_load, 0.0, 1000.0}};
    const struct {
        const char *key;
        char *v;
        size_t cap;
    } STR[] = {{"--scenario", a->scenario, sizeof a->scenario},
               {"--output-dir", a->output_dir, sizeof a->output_dir},
               {"--height-port", a->cfg.height_port, sizeof a->cfg.height_port},
               {"--m1-port", a->cfg.m1_port, sizeof a->cfg.m1_port},
               {"--game-port", a->cfg.game_port, sizeof a->cfg.game_port},
               {"--board-ip", a->cfg.board_ip, sizeof a->cfg.board_ip},
               {"--plant-params", fitted, sizeof fitted}};
    bool have_duration = false;
    for (int i = 0; i < argc; i++) {
        const char *k = argv[i];
        if (!strcmp(k, "-h") || !strcmp(k, "--help")) return false;
        if (!strcmp(k, "--board")) continue;
        if (!strcmp(k, "--real-m1")) { a->real_m1 = true; continue; }
        if (!strcmp(k, "--no-restart")) { a->restart = false; continue; }
        if (!strcmp(k, "--no-m4")) { a->no_m4 = true; continue; }
        const char *v = i + 1 < argc ? argv[++i] : NULL;
        if (!v) {
            snprintf(err, cap, "%s is unknown or needs a value", k);
            return false;
        }
        if (!strcmp(k, "--config")) continue;
        char *end = NULL;
        if (!strcmp(k, "--seed")) {
            a->seed = strtoull(v, &end, 10);
            a->have_seed = true;
        } else if (!strcmp(k, "--listen")) {
            a->cfg.hil_udp_port = (int)strtol(v, &end, 10);
        }
        bool known = end != NULL;
        for (unsigned j = 0; !known && j < sizeof NUM / sizeof NUM[0]; j++)
            if (!strcmp(k, NUM[j].key)) {
                known = true;
                *NUM[j].v = strtod(v, &end);
                if (end != v && !*end && !(*NUM[j].v >= NUM[j].lo && *NUM[j].v <= NUM[j].hi)) {
                    snprintf(err, cap, "%s %s: must be %g to %g", k, v, NUM[j].lo, NUM[j].hi);
                    return false;
                }
                if (j == 0) have_duration = true;
            }
        if (end && (end == v || *end)) {
            snprintf(err, cap, "%s: %s is not a number", k, v);
            return false;
        }
        for (unsigned j = 0; !known && j < sizeof STR / sizeof STR[0]; j++)
            if (!strcmp(k, STR[j].key)) {
                known = true;
                if (!copy(STR[j].v, STR[j].cap, v)) {
                    snprintf(err, cap, "%s: too long", k);
                    return false;
                }
            }
        if (!known) {
            snprintf(err, cap, "unknown option %s", k);
            return false;
        }
    }

    plant = fitted[0] ? fitted : a->cfg.plant_params;
    if (plant[0] && !load_plant(&a->plant, plant, err, cap)) return false;
    const char *sc = a->scenario;
    bool known = hil_is_fault_scenario(sc);
    for (unsigned i = 0; i < sizeof OTHER / sizeof OTHER[0]; i++) known = known || !strcmp(sc, OTHER[i]);
    if (!known) {
        snprintf(err, cap, "unknown scenario %s", sc);
        return false;
    }
    bool step = !strcmp(sc, "step"), manual = !strcmp(sc, "manual"), game = !strcmp(sc, "game");
    if (manual && !have_duration) a->duration = 3600.0;
    if (game && a->duration < HIL_GAME_DURATION_S) a->duration = HIL_GAME_DURATION_S; /* the whole script */
    const char *why = NULL;
    if (hil_is_fault_scenario(sc)) {
        if (a->fault_at + 3.0 >= a->duration) why = "the run must last over 3 s after --fault-at (recovery)";
    } else if (!manual && !game && a->settle >= a->duration) {
        why = "--settle must be before the end of the run";
    }
    if (step && a->move_at >= a->settle) why = "--move-at must be before --settle";
    if (step && a->settle + 4.0 >= a->duration) why = "step needs over 4 s after --settle";
    if (!strcmp(sc, "commands") && a->settle + 2.0 >= a->duration) why = "commands needs over 2 s after --settle";
    if (!strcmp(sc, "targets") && (a->target - a->amp < 100.0 || a->target + a->amp > 900.0))
        why = "the wave must stay within 100-900 mm";
    if (a->real_m1 && (hil_is_fault_scenario(sc) || game)) why = "failures and the game need the M1 stand-in, not --real-m1";
    if (why) snprintf(err, cap, "%s", why);
    return why == NULL;
}

/* ---------------- one run */

/* The board's state, as M5 sees it (a real board) or directly (the virtual one). */
static int board_state(const hil_run_t *r)
{
    if (r->link.is_virtual) return r->link.vb.ctrl.fsm.state & 3;
    static const char *const LOWER[4] = {"idle", "launch", "run", "fault"};
    for (int i = 0; i < 4; i++)
        if (!strcmp(r->op.state, LOWER[i])) return i;
    return -1;
}

static void path_of(char *out, size_t cap, const hil_run_t *r, const char *suffix)
{
    snprintf(out, cap, "%s%s", r->base, suffix);
}

bool hil_run_begin(hil_run_t *r, const hil_args_t *a, char *err, size_t cap)
{
    memset(r, 0, sizeof *r);
    r->a = *a;
    r->t_start = host_now_s();
    char stamp[32], path[512];
    time_t t = time(NULL);
    strftime(stamp, sizeof stamp, "%Y-%m-%d_%H-%M-%S", localtime(&t));
    snprintf(r->base, sizeof r->base, "%s/m3hil_%s_%s_%s_%u", a->output_dir, a->scenario,
             a->board ? "board" : "virtual", stamp, (unsigned)(hil_new_session() & 0xFFFFu));
    host_mkdirs(a->output_dir);
    path_of(path, sizeof path, r, ".csv");
    r->csv = fopen(path, "w");
    path_of(path, sizeof path, r, "_fan_timing.csv");
    r->fan_csv = fopen(path, "w");
    if (!r->csv || !r->fan_csv) {
        snprintf(err, cap, "cannot write in %s", a->output_dir);
        if (r->csv) fclose(r->csv);
        if (r->fan_csv) fclose(r->fan_csv);
        return false;
    }
    fputs("t_s,true_h_mm,meas_mm,board_target_mm,ref_mm,rpm,rpm_cmd,m1_state,board_state,requested_rpm\n", r->csv);
    fputs("t_s,session,seq,interval_ms,seq_delta,batch_size\n", r->fan_csv);

    m3_plant_params_t pp = a->plant;
    pp.c_drag *= (float)a->model_scale; /* R3.9: scale the aerodynamic coefficients */
    pp.k_air *= (float)a->model_scale;
    uint64_t seed = a->have_seed ? a->seed : (uint64_t)time(NULL);
    hil_rig_init(&r->rig, &pp, a->noise_mm, a->drop, a->camera_delay, seed);
    r->rig.real_m1 = a->real_m1;
    hil_op_init(&r->op);
    hil_level_init(&r->m4, a->target, seed * 2654435761u);
    ct_decoder_init(&r->out_dec);

    const char *sc = a->scenario;
    r->is_step = !strcmp(sc, "step");
    r->is_targets = !strcmp(sc, "targets");
    r->is_game = r->game_start_due = !strcmp(sc, "game");
    r->is_manual = !strcmp(sc, "manual");
    r->m4_sends = r->is_step || r->is_targets || (r->is_manual && !a->no_m4);
    r->step_at = a->settle;
    if (r->is_step) { /* M4 moves the hold level: down to --step-from, then the measured step */
        hil_level_set(&r->m4, a->move_at, a->step_from);
        hil_level_set(&r->m4, r->step_at, a->step_to);
    }
    if (r->is_targets) /* M4 plays a wave: +-amp around the target, from 5 s before the measurement */
        hil_level_wave(&r->m4, a->settle > 5.0 ? a->settle - 5.0 : 0.0, a->amp, a->freq, a->max_delay);
    if (!strcmp(sc, "commands")) { /* live commands while flying (R3.10) */
        hil_op_schedule(&r->op, a->settle, "set", "\"param\":\"kp\",\"value\":1.2");
        hil_op_schedule(&r->op, a->settle + 0.5, "set", "\"param\":\"abs_max_rpm\",\"value\":7000"); /* safety limit */
        hil_op_schedule(&r->op, a->settle + 1.0, "set", "\"param\":\"kp\",\"value\":999");          /* out of range */
        hil_op_schedule(&r->op, a->settle + 1.5, "mode", "\"mode\":\"game\"");                         /* flying */
    }
    if (r->is_manual) hil_op_manual(&r->op);
    if (r->is_game) hil_game_init(&r->game, &r->op, a->target);

    r->fi = fault_index(sc);
    r->clear_at = a->fault_at + 1.0;
    r->restart_at = a->fault_at + 2.0;
    r->fault_latched = true;
    r->lo = INFINITY;
    r->hi = -INFINITY;
    r->settled_since = r->last_sample = -1.0;
    r->res.pre_fault_running = r->res.disabled_command_zero = r->res.unexpected_reenable =
        r->res.in_fault_until_reset = -1;

    if (!a->board) {
        hil_link_open_virtual(&r->link, (float)a->target);
    } else if (!hil_link_open_serial(&r->link, &a->cfg, r->is_game, a->real_m1, a->restart, err, cap)) {
        fclose(r->csv);
        fclose(r->fan_csv);
        return false;
    }
    path_of(r->link.usb_log, sizeof r->link.usb_log, r, "_board_usb.log");
    r->t0 = host_now_s();
    return true;
}

/* The failure scenarios' script, before the rig moves: failure, cause gone, operator. */
static void fault_script(hil_run_t *r)
{
    hil_rig_t *rig = &r->rig;
    const char *sc = r->a.scenario;
    double now = r->now;
    int state_before = board_state(r); /* after the last step, as the operator sees it */
    if (now >= r->a.fault_at && now < r->clear_at) { /* the failure */
        if (!strcmp(sc, "camera_loss") || !strcmp(sc, "m2_restart")) rig->camera = HIL_CAM_OFF;
        else if (!strcmp(sc, "repeated_frame")) rig->camera = HIL_CAM_REPEATED;
        else if (!strcmp(sc, "bridged_only")) rig->camera = HIL_CAM_BRIDGED;
        else if (!strcmp(sc, "fan_state_lost")) rig->fan_state_on = false;
        else if (!strcmp(sc, "m1_fault") && rig->m1.state != M1_FAULT) hil_m1_inject_fault(&rig->m1, 7);
        else if (!strcmp(sc, "estop") && !rig->m1.estop_pressed) hil_m1_press_estop(&rig->m1);
    }
    if (now >= r->clear_at &&
        (rig->camera != HIL_CAM_OK || !rig->fan_state_on || rig->m1.fault_latched || rig->m1.estop_pressed)) {
        if (!strcmp(sc, "m2_restart") && !r->res.session_restarted) { /* M2 comes back restarted */
            uint32_t old = rig->m2_session;
            do rig->m2_session = hil_new_session();
            while (rig->m2_session == old);
            rig->frame_no = 0;
            m2si_init(&rig->m2f);
            r->res.session_restarted = true;
        }
        rig->camera = HIL_CAM_OK; /* the cause is gone */
        rig->fan_state_on = true;
        rig->next_fs = now;
        hil_m1_clear(&rig->m1);
    }
    if (now >= r->restart_at && r->res.in_fault_until_reset < 0) { /* the operator: Reset, then Start */
        r->res.in_fault_until_reset = r->fault_latched && r->fault_seen && state_before == ST_FAULT;
        hil_op_restart(&r->op, now);
    }
    if (now >= r->a.fault_at && r->res.pre_fault_running < 0) {
        r->res.pre_fault_running = state_before == ST_RUN;
        r->have_lr_before = rig->have_real_rx;
        r->last_real_before = rig->last_real_rx_s;
        r->have_fs_before = rig->have_fs_rx;
        r->last_fs_before = rig->last_fan_state_rx_s;
    }
}

/* R3.4: the interval and sequence step of every fan_cmd on the M1 line */
static void fan_timing(hil_run_t *r, const ct_frame_t *f, unsigned batch)
{
    hil_result_t *res = &r->res;
    fprintf(r->fan_csv, "%.6f,%lu,%lu,", r->now, (unsigned long)f->session, (unsigned long)f->seq);
    if (r->have_fan && f->session == r->fan_last_session) {
        double ms = (r->now - r->fan_last_t) * 1000.0;
        uint32_t d = f->seq - r->fan_last_seq;
        fprintf(r->fan_csv, "%.3f,%ld", ms, (long)(int32_t)d);
        if (!r->fan_intervals || ms < res->fan_min_ms) res->fan_min_ms = ms;
        if (!r->fan_intervals || ms > res->fan_max_ms) res->fan_max_ms = ms;
        r->fan_intervals++;
        r->fan_sum_ms += ms;
        if (ms > 12.0) res->fan_gaps_over_12ms++;
        if (d != 1u) res->fan_seq_errors++;
    } else {
        fputc(',', r->fan_csv);
        if (r->have_fan) res->fan_session_changes++;
    }
    fprintf(r->fan_csv, ",%u\n", batch);
    if (batch > 1u) res->fan_batched++;
    res->fan_n++;
    r->have_fan = true;
    r->fan_last_t = r->now;
    r->fan_last_seq = f->seq;
    r->fan_last_session = f->session;
}

/* What the board just sent on the M1 line: when are the blowers commanded off? */
static void watch_m1_line(hil_run_t *r)
{
    ct_frame_t batch[32], f;
    unsigned n = 0;
    for (size_t i = 0; i < r->link.m1_rx_n; i++)
        for (bool got = ct_decoder_feed(&r->out_dec, r->link.m1_rx[i], &f); got; got = ct_decoder_poll(&r->out_dec, &f))
            if (f.type == CT_FAN_CMD && n < 32u) batch[n++] = f;
    hil_result_t *res = &r->res;
    for (unsigned k = 0; k < n; k++) {
        ct_fan_cmd_t c;
        fan_timing(r, &batch[k], n);
        if (!ct_unpack_fan_cmd(batch[k].payload, batch[k].len, &c)) continue;
        if (r->is_game) hil_game_on_fan_cmd(&r->game, r->now, &c);
        if (r->fi < 0 || res->pre_fault_running != 1 || r->now >= r->restart_at) continue;
        if (!res->have_off && !(c.flags & CT_FCMD_ENABLE)) {
            res->have_off = true;
            r->off_at = r->now;
            res->disabled_command_zero = c.bottom_rpm == 0 && c.top_level == 0;
            res->unexpected_reenable = 0;
        } else if (res->have_off) {
            if (c.flags & CT_FCMD_ENABLE) res->unexpected_reenable = 1;
            else if (c.bottom_rpm || c.top_level) res->disabled_command_zero = 0;
        }
    }
}

static void on_new_status(hil_run_t *r)
{
    const hil_op_t *op = &r->op;
    double v;
    char mode[16] = "";
    if (r->is_game) hil_game_on_status(&r->game, r->now, op->status, op->status_len);
    if (r->is_manual && !r->a.no_m4 && hil_json_str(op->status, op->status_len, "mode", mode, sizeof mode))
        r->m4_sends = !strcmp(mode, "hold") || !strcmp(mode, "wave"); /* no targets in game mode */
    if (r->a.real_m1) { /* the real blower drives the simulated ball */
        if (hil_json_num(op->status, op->status_len, "rpm", &v)) r->rig.real_rpm = (float)v;
        if (hil_json_num(op->status, op->status_len, "m1_state", &v)) r->rig.m1.state = (uint8_t)v;
        if (hil_json_num(op->status, op->status_len, "n_wanted_rpm", &v)) {
            r->rig.m1.requested_rpm = (int32_t)v;
            r->rig.m1.rpm_cmd = (float)v;
        }
    }
    if (r->n_status_log < HIL_STATUS_LOG) {
        r->status_log[r->n_status_log].rx = r->now;
        r->status_log[r->n_status_log].t = op->status_t_s;
        r->status_log[r->n_status_log].target = op->have_target ? op->target_mm : NAN;
        r->n_status_log++;
    }
}

static void measure(hil_run_t *r, double ref)
{
    hil_result_t *res = &r->res;
    const hil_args_t *a = &r->a;
    double now = r->now, h = r->rig.plant.h_mm;
    bool sum = false;
    if (r->fi >= 0) {
        if (now < a->fault_at) return;
        int st = board_state(r);
        if (r->fault_seen && now < r->restart_at && st != ST_FAULT) r->fault_latched = false;
        if (res->pre_fault_running == 1 && !r->fault_seen && now < r->restart_at && st == ST_FAULT) {
            r->fault_seen = true;
            r->fault_seen_at = now;
        }
        if (r->fault_seen && !res->fault_cause[0] && r->op.have_status && !strcmp(r->op.state, "fault") &&
            r->op.status_rx_s >= a->fault_at)
            snprintf(res->fault_cause, sizeof res->fault_cause, "%s", r->op.fault);
    } else if (r->is_step) {
        if (now < r->step_at) return;
        double o = (a->step_to >= a->step_from ? 1.0 : -1.0) * (h - a->step_to);
        if (!res->have_overshoot || o > res->overshoot) res->overshoot = o;
        res->have_overshoot = true;
        if (fabs(h - ref) > SETTLED_BAND_MM) r->settled_since = -1.0;
        else if (r->settled_since < 0.0) r->settled_since = now;
        sum = now >= r->step_at + 4.0;
    } else {
        sum = !r->is_game && !r->is_manual && now >= a->settle;
    }
    if (!sum) return;
    r->sum_err += fabs(h - ref);
    r->n_err++;
    if (h < r->lo) r->lo = h;
    if (h > r->hi) r->hi = h;
}

static void sample(hil_run_t *r, double ref)
{
    const hil_rig_t *rig = &r->rig;
    hil_sample_t *s = &r->sample;
    *s = (hil_sample_t){r->now, rig->plant.h_mm, ref, rig->have_meas, r->op.have_target, rig->last_meas,
                        r->op.target_mm, rig->plant.rpm, rig->m1.rpm_cmd, rig->m1.state, board_state(r),
                        rig->m1.requested_rpm};
    r->have_sample = true;
    fprintf(r->csv, "%.3f,%.1f,", s->t, s->h);
    if (s->have_meas) fprintf(r->csv, "%.1f", s->meas);
    fputc(',', r->csv);
    if (s->have_target) fprintf(r->csv, "%g", s->board_target);
    fprintf(r->csv, ",%.1f,%.0f,%.0f,%d,%s,", s->ref, s->rpm, s->rpm_cmd, s->m1_state,
            s->state >= 0 ? HIL_STATE_NAMES[s->state] : "");
    if (s->requested_rpm >= 0) fprintf(r->csv, "%ld", (long)s->requested_rpm);
    fputc('\n', r->csv);
}

bool hil_run_step(hil_run_t *r)
{
    const hil_args_t *a = &r->a;
    double before = r->now;
    r->have_sample = false;
    if (r->link.is_virtual) {
        if (r->ms >= (uint32_t)llround(a->duration * 1000.0)) return false;
        r->now = ++r->ms / 1000.0;
    } else {
        if (!r->no_sleep) host_sleep_ms(1);
        r->now = host_now_s() - r->t0;
        r->ms = (uint32_t)(r->now * 1000.0);
        if (before >= a->duration) return false;
    }
    double now = r->now;
    if (r->fi >= 0) fault_script(r);

    uint8_t usb[HIL_RIG_OUT_CAP], m1[HIL_RIG_OUT_CAP], game_frame[CT_MAX_FRAME];
    hil_link_tx_t tx = {.usb = usb, .m1 = m1, .game = game_frame};
    hil_rig_step(&r->rig, now, r->link.is_virtual ? 0.001 : now - before, r->from_board, r->from_board_n, usb,
                 &tx.usb_n, m1, &tx.m1_n);

    if (r->game_start_due && now >= HIL_GAME_START_AT_S) { /* after Stop and mode game */
        r->game_start_due = false;
        hil_op_restart(&r->op, now);
    }
    hil_dgrams_t dg;
    dg.n = 0;
    hil_op_step(&r->op, now, &dg);
    if (r->m4_sends) hil_level_step(&r->m4, now, &dg);
    else r->m4.next_send = now;
    if (a->net_load > 0.0 && now >= r->next_load) { /* R3.3: valid JSON the board reads and ignores */
        char load[900];
        int n = snprintf(load, sizeof load, "{\"type\":\"load\",\"src\":\"hil\",\"session\":1,\"t\":%lu,\"pad\":\"",
                         (unsigned long)r->ms);
        memset(load + n, 'x', sizeof load - (size_t)n);
        memcpy(load + sizeof load - 3, "\"}", 3);
        hil_dgram_push(&dg, load, (int)sizeof load - 1);
        r->next_load = now + 1.0 / a->net_load;
        r->load_sent++;
    }
    tx.dgrams = &dg;
    if (r->is_game) {
        tx.game_n = hil_game_out(&r->game, now, game_frame);
        tx.game_in_due = r->link.is_virtual && hil_game_in_due(&r->game, now);
    }
    hil_link_exchange(&r->link, r->ms, &tx);

    if (r->is_game) hil_game_on_bytes(&r->game, now, r->link.game_rx, r->link.game_rx_n, r->rig.plant.h_mm);
    watch_m1_line(r);
    memcpy(r->from_board, r->link.m1_rx, r->link.m1_rx_n);
    r->from_board_n = r->link.m1_rx_n;
    unsigned n_status = r->op.n_status;
    hil_op_receive(&r->op, now, r->link.udp_rx, r->link.udp_rx_n);
    if (r->op.n_status != n_status) on_new_status(r);

    double ref = r->is_step || r->is_targets || r->is_manual ? hil_level_at(&r->m4, now) : a->target;
    measure(r, ref);
    if (r->link.is_virtual ? r->ms % 10u == 0 : now - r->last_sample >= 0.010) {
        r->last_sample = now;
        sample(r, ref);
    }
    return true;
}

static int cmp_double(const void *x, const void *y)
{
    double a = *(const double *)x, b = *(const double *)y;
    return (a > b) - (a < b);
}

static void status_measurements(hil_run_t *r)
{
    /* The board's clock in status.t is mapped to ours with the offset of the fastest status
     * (smallest receive - send), as M3 does for target_points. */
    hil_result_t *res = &r->res;
    double off = INFINITY, sum = 0.0;
    unsigned n = 0;
    for (unsigned i = 0; i < r->n_status_log; i++) {
        double d = r->status_log[i].rx - r->status_log[i].t;
        if (d < off) off = d;
    }
    for (unsigned i = 0; r->is_targets && i < r->n_status_log; i++) {
        double tb = r->status_log[i].t + off;
        if (tb < r->a.settle || isnan(r->status_log[i].target)) continue;
        double e = fabs(r->status_log[i].target - hil_level_at(&r->m4, tb));
        sum += e;
        if (!n || e > res->target_err_max) res->target_err_max = e;
        n++;
    }
    res->have_target_err = n > 0;
    res->target_err_mean = n ? sum / n : 0.0;
    if (r->link.is_virtual || !r->n_status_log) return;
    double *d = malloc(r->n_status_log * sizeof *d);
    if (!d) return;
    for (unsigned i = 0; i < r->n_status_log; i++) d[i] = (r->status_log[i].rx - r->status_log[i].t - off) * 1000.0;
    qsort(d, r->n_status_log, sizeof *d, cmp_double);
    res->have_net_delay = true;
    res->net_p50_ms = d[r->n_status_log / 2u];
    res->net_p99_ms = d[(unsigned)(r->n_status_log * 0.99)];
    res->net_max_ms = d[r->n_status_log - 1u];
    free(d);
}

static unsigned checks(const hil_run_t *run, hil_check_t *c);

/* in ms, to the microsecond: 300.184 - 299.984 must be 200, not 200.0000001 */
static double ms_between(double to, double from) { return round((to - from) * 1e6) / 1e3; }

bool hil_run_finish(hil_run_t *r)
{
    hil_result_t *res = &r->res;
    const hil_op_t *op = &r->op;
    int st = board_state(r);
    res->final_state = st >= 0 ? HIL_STATE_NAMES[st] : "none";
    res->m1_state = r->rig.m1.state;
    res->fan_cmds = r->rig.m1.cmds;
    res->crc_errors = r->rig.dec.crc_errors;
    res->started = op->n_starts > 0;
    res->started_at = op->n_starts ? op->start_times[0] : 0.0;
    res->elapsed = r->now;
    if (r->fi >= 0) {
        res->off_after_loss_ms = ms_between(r->off_at, r->a.fault_at);
        res->have_fault_seen = r->fault_seen;
        res->fault_after_ms = round((r->fault_seen_at - r->a.fault_at) * 10000.0) / 10.0;
        res->have_lr = r->have_lr_before;
        res->last_real_to_disable_ms = ms_between(r->off_at, r->last_real_before);
        res->last_real_to_fault_ms = ms_between(r->fault_seen_at, r->last_real_before);
        res->have_lfs = r->have_fs_before;
        res->last_fs_to_disable_ms = ms_between(r->off_at, r->last_fs_before);
        res->last_fs_to_fault_ms = ms_between(r->fault_seen_at, r->last_fs_before);
        res->have_restarted = op->n_starts >= 2;
        res->restarted_at = res->have_restarted ? op->start_times[1] : 0.0;
    }
    res->have_err = r->n_err > 0;
    if (r->n_err) {
        res->mean_err = r->sum_err / (double)r->n_err;
        res->p2p = r->hi - r->lo;
    }
    res->have_settle = res->have_overshoot && r->settled_since >= 0.0 && st == ST_RUN;
    res->settle_s = res->have_settle ? r->settled_since - r->step_at : 0.0;
    res->fan_mean_ms = r->fan_intervals ? r->fan_sum_ms / r->fan_intervals : 0.0;
    status_measurements(r);
    if (op->have_status) {
        const char *s = op->status;
        size_t n = op->status_len;
        res->have_refused = hil_json_num(s, n, "targets_refused", &res->targets_refused);
        res->have_diag = hil_json_num(s, n, "lat_max_us", &res->lat_max_us) &&
                         hil_json_num(s, n, "lat_over_5ms", &res->lat_over_5ms) &&
                         hil_json_num(s, n, "heights_lost", &res->heights_lost) &&
                         hil_json_num(s, n, "heights_used", &res->heights_used);
    }
    hil_link_close(&r->link);
    fclose(r->csv);
    fclose(r->fan_csv);
    res->exec_s = host_now_s() - r->t_start;

    r->n_checks = checks(r, r->checks);
    r->pass = r->n_checks > 0;
    for (unsigned i = 0; i < r->n_checks; i++) r->pass = r->pass && r->checks[i].pass;
    char path[512], csv[512], title[96];
    path_of(path, sizeof path, r, ".json");
    FILE *f = fopen(path, "w");
    if (f) {
        hil_run_write_json(f, r);
        fclose(f);
    }
    path_of(csv, sizeof csv, r, ".csv");
    path_of(path, sizeof path, r, ".svg");
    snprintf(title, sizeof title, "M3 HIL - %s - %s", r->a.scenario, r->a.board ? "control board" : "virtual board");
    if (r->no_plot) return r->pass;
    if (!hil_plot_trace(csv, path, title)) fprintf(stderr, "no plot: cannot draw %s\n", csv);
    path_of(csv, sizeof csv, r, "_fan_timing.csv");
    path_of(path, sizeof path, r, "_fan_timing.svg");
    snprintf(title, sizeof title, "M3 fan_cmd timing - %s - %s", r->a.scenario, r->a.board ? "control board" : "virtual board");
    if (!r->a.real_m1) hil_plot_fan_timing(csv, path, title);
    return r->pass;
}

/* ---------------- a person's actions */

void hil_run_command(hil_run_t *r, const char *cmd, const char *fields)
{
    hil_op_schedule(&r->op, r->now, cmd, fields);
}
void hil_run_level(hil_run_t *r, double mm) { hil_level_set(&r->m4, r->now, mm); }
void hil_run_wave(hil_run_t *r, bool on)
{
    if (on) hil_level_wave(&r->m4, r->now, r->a.amp, r->a.freq, 0.0);
    else r->m4.amp_mm = 0.0;
}
void hil_run_switch(hil_run_t *r, hil_switch_t s, bool on)
{
    hil_rig_t *rig = &r->rig;
    switch (s) {
    case HIL_SW_CAMERA_OFF: rig->camera = on ? HIL_CAM_OFF : HIL_CAM_OK; break;
    case HIL_SW_BRIDGED: rig->camera = on ? HIL_CAM_BRIDGED : HIL_CAM_OK; break;
    case HIL_SW_FAN_STATE_OFF:
        rig->fan_state_on = !on;
        rig->next_fs = r->now;
        break;
    case HIL_SW_M1_FAULT:
        if (on) hil_m1_inject_fault(&rig->m1, 7);
        else hil_m1_clear(&rig->m1);
        break;
    case HIL_SW_ESTOP:
        if (on) hil_m1_press_estop(&rig->m1);
        else hil_m1_clear(&rig->m1);
        break;
    default: break;
    }
}

/* ---------------- checks: the requirement limits */

static unsigned checks(const hil_run_t *run, hil_check_t *c)
{
    const hil_args_t *a = &run->a;
    const hil_result_t *r = &run->res;
    const hil_op_t *op = &run->op;
    const hil_level_t *m4 = &run->m4;
    const hil_game_t *g = &run->game;
    bool board = a->board;
    unsigned n = 0;
#define CHECK(ok, ...) (snprintf(c[n].text, sizeof c[n].text, __VA_ARGS__), c[n].pass = (ok), n++)
    double run_s = a->duration - (r->started ? r->started_at : a->duration);
    CHECK(op->bad_json == 0, "every datagram from the board is JSON: %u bad", op->bad_json);
    CHECK(op->n_status > 0, "status received: %u", op->n_status);
    if (!a->real_m1) CHECK(r->crc_errors == 0, "no CRC errors on the M1 line: %u", r->crc_errors);
    if (board) CHECK(run->link.restarts == 0, "the board did not restart during the run: %u", run->link.restarts);
    if (!strcmp(a->scenario, "manual")) return n; /* a person flies: nothing else to expect */
    CHECK(r->started, "Reset then Start accepted (at %.3f s)", r->started_at);
    if (strcmp(a->scenario, "game")) /* the game ends with a Stop, checked below */
        CHECK(!strcmp(r->final_state, "Run") && r->m1_state == M1_RUN, "still flying at the end: board %s, M1 %u",
          r->final_state, r->m1_state);
    if (!a->real_m1) {
        CHECK(r->fan_cmds >= (unsigned)(100.0 * (run_s - 1.0)), "R3.4 fan_cmd every 10 ms: %u in %.1f s flying",
          r->fan_cmds, run_s);
        CHECK(r->fan_n > 1 && r->fan_seq_errors == 0 && r->fan_session_changes == 0,
              "R3.4 every fan_cmd has the next sequence number: %u wrong of %u", r->fan_seq_errors, r->fan_n);
        /* on a real board the adapter and the computer add their own jitter: reported, not checked */
        if (!board && a->duration >= 600.0) CHECK(r->fan_n >= 60000, "R3.4 in 600 s: %u fan_cmd >= 60000", r->fan_n);
        if (!board) CHECK(r->fan_max_ms <= 12.0, "R3.4 longest fan_cmd interval %.1f ms <= 12", r->fan_max_ms);
    }
    if (!board) /* Wi-Fi can lose some */
        CHECK(op->n_status >= (unsigned)(a->duration * 30.0 * 0.95) && op->n_status <= (unsigned)(a->duration * 30.0 * 1.05) + 1,
          "status at 30 Hz: %u in %.0f s", op->n_status, a->duration);
    if (a->net_load > 0.0 && board) {
        CHECK(r->have_diag && r->heights_used >= 1.0 && r->lat_max_us <= 5000.0 && r->lat_over_5ms == 0.0,
              "R3.3 height to fan_cmd: worst %.0f us <= 5000, over 5 ms: %.0f", r->lat_max_us, r->lat_over_5ms);
        CHECK(r->have_diag && r->heights_lost == 0.0, "R3.3 heights lost: %.0f of %.0f", r->heights_lost,
              r->heights_used);
        CHECK(r->elapsed >= 600.0 && run->load_sent > 0, "R3.3 needs 600 s with Wi-Fi load: %.0f s, %u datagrams",
              r->elapsed, run->load_sent);
    }
    int fi = fault_index(a->scenario);
    if (fi >= 0) {
        const char *q = FAULTS[fi].req;
        double lim = board ? FAULTS[fi].board_limit_ms : FAULTS[fi].limit_ms;
        CHECK(r->pre_fault_running == 1, "%s flying when the failure starts at %.1f s", q, a->fault_at);
        if (!board) /* over Wi-Fi the status arrives up to 33 ms and the network delay later */
            CHECK(r->have_fault_seen && r->fault_after_ms <= lim, "%s board in Fault %.1f ms after the failure <= %.0f", q,
              r->fault_after_ms, lim);
        CHECK(r->have_off && r->off_after_loss_ms <= lim, "%s blowers commanded off %.1f ms after the failure <= %.0f", q,
              r->off_after_loss_ms, lim);
        if (board) {
            /* arrival times on the real links include the transport: only the limits above */
        } else if (!strcmp(FAULTS[fi].cause, "no_height")) { /* counted from the last real height M2 sent */
            CHECK(r->have_lr && r->have_fault_seen && r->last_real_to_fault_ms <= lim,
                  "%s Fault %.1f ms after the last real height <= %.0f", q, r->last_real_to_fault_ms, lim);
            CHECK(r->have_lr && r->have_off && r->last_real_to_disable_ms <= lim,
                  "%s off %.1f ms after the last real height <= %.0f", q, r->last_real_to_disable_ms, lim);
        } else if (!strcmp(FAULTS[fi].cause, "fan_state_lost")) { /* from the last fan_state M1 sent */
            CHECK(r->have_lfs && r->have_fault_seen && r->last_fs_to_fault_ms <= lim,
                  "%s Fault %.1f ms after the last fan_state <= %.0f", q, r->last_fs_to_fault_ms, lim);
            CHECK(r->have_lfs && r->have_off && r->last_fs_to_disable_ms <= lim,
                  "%s off %.1f ms after the last fan_state <= %.0f", q, r->last_fs_to_disable_ms, lim);
        }
        CHECK(r->disabled_command_zero == 1, "%s the off command has rpm 0 and top 0", q);
        CHECK(r->unexpected_reenable == 0, "R3.2 blowers stay off until Reset and Start");
        CHECK(!strcmp(r->fault_cause, FAULTS[fi].cause), "%s cause in status: %s (%s)", q,
              r->fault_cause[0] ? r->fault_cause : "none", FAULTS[fi].cause);
        CHECK(r->in_fault_until_reset == 1, "R3.2 Fault kept until the operator's Reset");
        CHECK(r->have_restarted && r->restarted_at >= a->fault_at + 2.0 && r->restarted_at < a->fault_at + (board ? 4.0 : 3.5),
              "R3.2 Start accepted again at %.3f s", r->restarted_at);
        if (!strcmp(a->scenario, "m2_restart"))
            CHECK(r->session_restarted, "R3.5 heights from the new M2 session accepted");
    } else if (!strcmp(a->scenario, "targets")) {
        double wave_s = a->duration - (a->settle > 5.0 ? a->settle - 5.0 : 0.0);
        CHECK(r->have_target_err && r->target_err_max <= 5.0,
              "R3.7 board target vs M4's for that time: max %.2f mm <= 5 (mean %.2f)", r->target_err_max,
              r->target_err_mean);
        CHECK(m4->sent >= (unsigned)(30.0 * (wave_s - 1.0)), "R3.7 target_points at 30 Hz: %u in %.0f s", m4->sent,
              wave_s);
        CHECK(r->have_refused && r->targets_refused < m4->sent * 0.6,
              "R3.7 only late or reordered points refused: %.0f of %u", r->targets_refused, m4->sent);
    } else if (!strcmp(a->scenario, "commands")) {
        /* after Reset and Start: kp 1.2, abs_max_rpm 7000, kp 999, mode game while flying */
        static const char *const want[] = {"ok", "read_only", "out_of_range", "wrong_state"};
        char got[96] = "";
        const hil_ack_t *k[8];
        unsigned nk = 0; /* the acks after Reset and Start (which can be repeated on a slow network) */
        for (unsigned i = 0; i < op->n_acks_seen && i < HIL_OP_ACK_LOG && nk < 8u; i++)
            if (!strcmp(op->ack_log[i].cmd, "set") || !strcmp(op->ack_log[i].cmd, "mode")) k[nk++] = &op->ack_log[i];
        bool order = nk == 4;
        for (unsigned i = 0; i < nk; i++) {
            snprintf(got + strlen(got), sizeof got - strlen(got), "%s%s", i ? ", " : "", k[i]->reason);
            if (i < 4 && strcmp(k[i]->reason, want[i])) order = false;
        }
        CHECK(order, "R3.10 ack reasons: %s (ok, read_only, out_of_range, wrong_state)", got);
        bool kp = nk == 4 && k[0]->ok && k[0]->have_applied && k[0]->applied == 1.2 && !k[2]->ok &&
                  k[2]->have_applied && k[2]->applied == 1.2;
        CHECK(kp, "R3.10 kp 1.2 applied, kp 999 refused and kp still 1.2");
        bool lim = nk == 4 && !strcmp(k[1]->param, "abs_max_rpm") && !k[1]->ok && k[1]->have_applied &&
                   k[1]->applied == 6000.0;
        CHECK(lim, "R3.10 abs_max_rpm read-only, still 6000");
    } else if (!strcmp(a->scenario, "game")) {
        double rate = g->n_rate > 1 ? (g->n_rate - 1) / (g->last_rate_s - g->first_rate_s) : 0.0;
        CHECK(rate >= 27.0 && rate <= 33.0 && g->max_gap_s <= 0.060 && g->seq_gaps == 0,
              "game_in at 30 Hz: %.2f Hz, max gap %.1f ms, seq gaps %u", rate, g->max_gap_s * 1000.0, g->seq_gaps);
        CHECK(g->n_in && g->range_lo == 100 && g->range_hi == 850, "game_in range %d-%d mm", g->range_lo, g->range_hi);
        double ball = g->n_ball ? g->ball_err_sum / g->n_ball : 0.0;
        CHECK(g->n_ball && ball <= 15.0 && g->ball_err_max <= 50.0,
              "game_in ball height vs true: mean %.2f mm <= 15, max %.2f mm <= 50", ball, g->ball_err_max);
        CHECK(g->n_flying && !g->n_flying_off && !g->enabled_in_hold && !g->enabled_after_stop,
              "game_in enabled only while flying in game mode");
        CHECK(g->n_hold && !g->hold_bad && g->hold_target_dev <= 1.0,
              "T3.10 game_out in hold mode ignored: target moved %.2f mm", g->hold_target_dev);
        CHECK(g->n_game && !g->game_bad, "game mode: Run from Start to Stop");
        for (unsigned i = 0; i < HIL_GAME_WINDOWS; i++) {
            const hil_game_window_t *w = &g->win[i];
            CHECK(w->cmds && !w->wrong, "knob %u at %.1f s: fan_cmd %u-%u rpm, want %u", w->knob_pm, w->from_s,
                  w->lo_rpm, w->hi_rpm, w->want_rpm);
        }
        CHECK(g->low_rpm_cmds == 0, "CR-M1-03 never 1-799 rpm while enabled: %u", g->low_rpm_cmds);
        CHECK(g->n_silent && !g->silent_bad, "game board silent: still Run");
        CHECK(g->have_late && g->late_phase == CT_GAME_PHASE_PLAYING && g->late_score > 0.0,
              "status echoes phase %.0f and score %.0f", g->late_phase, g->late_score);
        CHECK(g->n_over && !g->over_bad, "game over is reported, not a Stop");
        CHECK(g->n_stopped && !g->stopped_bad && !strcmp(r->final_state, "Idle"), "operator Stop ends the game: %s",
              r->final_state);
        bool stop = false, mode = false;
        for (unsigned i = 0; i < op->n_acks_seen && i < HIL_OP_ACK_LOG; i++) {
            stop = stop || (op->ack_log[i].ok && !strcmp(op->ack_log[i].cmd, "stop"));
            mode = mode || (op->ack_log[i].ok && !strcmp(op->ack_log[i].cmd, "mode"));
        }
        CHECK(stop && mode, "Stop and mode game accepted");
    } else if (!strcmp(a->scenario, "hold")) {
        /* R3.8 with a good camera and the exact model, else R3.9 (5 mm noise, 5 % drops, +-30 % model) */
        bool good = a->noise_mm <= 2.0 && a->drop == 0.0 && a->model_scale == 1.0 && a->settle >= 15.0;
        const char *q = good ? "R3.8" : "R3.9";
        double err = good ? 20.0 : 30.0, p2p = good ? 30.0 : 50.0;
        CHECK(r->have_err && r->mean_err <= err, "%s mean error %.2f mm <= %.0f", q, r->mean_err, err);
        CHECK(r->have_err && r->p2p <= p2p, "%s oscillation %.2f mm <= %.0f", q, r->p2p, p2p);
    } else {
        CHECK(r->have_overshoot && r->overshoot < 50.0, "R3.8 overshoot %.2f mm < 50", r->overshoot);
        CHECK(r->have_settle && r->settle_s <= 4.0, "R3.8 settled within +-2 cm after %.2f s <= 4", r->settle_s);
        CHECK(r->have_err && r->mean_err <= 20.0, "R3.8 mean error after the step %.2f mm <= 20", r->mean_err);
        CHECK(r->have_err && r->p2p <= 30.0, "R3.8 oscillation after the step %.2f mm <= 30", r->p2p);
    }
#undef CHECK
    return n;
}

/* ---------------- output */

static void json_num(FILE *f, const char *key, bool have, double v)
{
    if (have) fprintf(f, ",\"%s\":%.4f", key, v);
    else fprintf(f, ",\"%s\":null", key);
}

static void json_tri(FILE *f, const char *key, hil_tri_t v)
{
    fprintf(f, ",\"%s\":%s", key, v < 0 ? "null" : v ? "true" : "false");
}

static void json_path(FILE *f, const char *key, const hil_run_t *r, const char *suffix)
{
    fprintf(f, ",\"%s\":\"", key);
    for (const char *p = r->base; *p; p++) fputc(*p == '\\' ? '/' : *p, f); /* a JSON-safe path */
    fprintf(f, "%s\"", suffix);
}

void hil_run_write_json(FILE *f, const hil_run_t *run)
{
    const hil_args_t *a = &run->a;
    const hil_result_t *r = &run->res;
    const hil_op_t *op = &run->op;
    fprintf(f, "{\"tool\":\"m3_hil\",\"scenario\":\"%s\",\"mode\":\"%s\",\"real_m1\":%s,\"duration_s\":%g,\"target_mm\":%g",
            a->scenario, a->board ? "serial" : "virtual", a->real_m1 ? "true" : "false", a->duration,
            !strcmp(a->scenario, "step") ? a->step_to : a->target);
    fprintf(f, ",\"inputs\":{\"target\":%g,\"duration\":%g,\"settle\":%g,\"noise-mm\":%g,\"drop\":%g,"
               "\"model-scale\":%g,\"camera-delay\":%g,\"seed\":",
            a->target, a->duration, a->settle, a->noise_mm, a->drop, a->model_scale, a->camera_delay);
    if (a->have_seed) fprintf(f, "%llu", a->seed);
    else fputs("null", f);
    if (!strcmp(a->scenario, "step"))
        fprintf(f, ",\"step-from\":%g,\"step-to\":%g,\"move-at\":%g", a->step_from, a->step_to, a->move_at);
    if (!strcmp(a->scenario, "targets"))
        fprintf(f, ",\"amp\":%g,\"freq\":%g,\"max-delay\":%g", a->amp, a->freq, a->max_delay);
    if (fault_index(a->scenario) >= 0) fprintf(f, ",\"fault-at\":%g", a->fault_at);
    fprintf(f, "},\"simulated_elapsed_s\":%.3f,\"execution_seconds\":%.3f", r->elapsed, r->exec_s);
    json_num(f, "mean_err_mm", r->have_err, r->mean_err);
    json_num(f, "p2p_mm", r->have_err, r->p2p);
    json_num(f, "overshoot_mm", r->have_overshoot, r->overshoot);
    json_num(f, "settle_s", r->have_settle, r->settle_s);
    if (!strcmp(a->scenario, "targets")) {
        json_num(f, "target_err_mean_mm", r->have_target_err, r->target_err_mean);
        json_num(f, "target_err_max_mm", r->have_target_err, r->target_err_max);
    }
    int fi = fault_index(a->scenario);
    if (fi >= 0) {
        json_num(f, "off_after_loss_ms", r->have_off, r->off_after_loss_ms);
        json_num(f, "fault_after_ms", r->have_fault_seen, r->fault_after_ms);
        json_num(f, "last_real_to_disable_ms", r->have_lr && r->have_off, r->last_real_to_disable_ms);
        json_num(f, "last_real_to_fault_ms", r->have_lr && r->have_fault_seen, r->last_real_to_fault_ms);
        json_num(f, "last_fan_state_to_disable_ms", r->have_lfs && r->have_off, r->last_fs_to_disable_ms);
        json_num(f, "last_fan_state_to_fault_ms", r->have_lfs && r->have_fault_seen, r->last_fs_to_fault_ms);
        json_num(f, "restarted_at_s", r->have_restarted, r->restarted_at);
        if (r->fault_cause[0]) fprintf(f, ",\"fault_cause\":\"%s\"", r->fault_cause);
        else fputs(",\"fault_cause\":null", f);
        json_tri(f, "pre_fault_running", r->pre_fault_running);
        json_tri(f, "disabled_command_zero", r->disabled_command_zero);
        json_tri(f, "unexpected_reenable", r->unexpected_reenable);
        json_tri(f, "in_fault_until_reset", r->in_fault_until_reset);
        fprintf(f, ",\"session_restarted\":%s,\"fault_at_s\":%g", r->session_restarted ? "true" : "false", a->fault_at);
    }
    fprintf(f, ",\"final_state\":\"%s\",\"m1_state\":%u,\"fan_cmds\":%u,\"crc_errors\":%u", r->final_state, r->m1_state,
            r->fan_cmds, r->crc_errors);
    json_num(f, "started_at_s", r->started, r->started_at);
    fprintf(f, ",\"status_msgs\":%u,\"bad_json\":%u,\"targets_sent\":%u", op->n_status, op->bad_json, run->m4.sent);
    fprintf(f, ",\"last_status\":%s", op->have_status ? op->status : "null");
    fprintf(f, ",\"acks\":[%s]", op->acks);
    if (!a->real_m1)
        fprintf(f, ",\"fan_timing\":{\"count\":%u,\"mean_interval_ms\":%.3f,\"min_interval_ms\":%.3f,"
                   "\"max_interval_ms\":%.3f,\"gaps_over_12ms\":%u,\"sequence_errors\":%u,\"session_changes\":%u,"
                   "\"batched_frames\":%u}",
                r->fan_n, r->fan_mean_ms, r->fan_min_ms, r->fan_max_ms, r->fan_gaps_over_12ms, r->fan_seq_errors,
                r->fan_session_changes, r->fan_batched);
    if (a->board) {
        fprintf(f, ",\"board_restarts\":%u,\"net_load_sent\":%u,\"udp_send_dropped\":%u", run->link.restarts,
                run->load_sent, run->link.send_dropped);
        if (r->have_net_delay)
            fprintf(f, ",\"net_delay_ms\":{\"p50\":%.1f,\"p99\":%.1f,\"max\":%.1f,\"n\":%u}", r->net_p50_ms,
                    r->net_p99_ms, r->net_max_ms, run->n_status_log);
    }
    json_path(f, "log", run, ".csv");
    json_path(f, "fan_timing_log", run, "_fan_timing.csv");
    if (!run->no_plot) json_path(f, "plot", run, ".svg");
    fputs(",\"checks\":[", f);
    for (unsigned i = 0; i < run->n_checks; i++)
        fprintf(f, "%s{\"check\":\"%s\",\"pass\":%s}", i ? "," : "", run->checks[i].text,
                run->checks[i].pass ? "true" : "false");
    fprintf(f, "],\"pass\":%s}\n", run->pass ? "true" : "false");
}
