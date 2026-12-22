/*
 * m3_hil: the HIL simulator in C (R3.13) on the virtual board: hold, step, targets (R3.7),
 * commands (R3.10), game (the zone game's mode, see hil_game.h) and the seven failure scenarios
 * (R3.2, R3.5, R3.6, R3.11). The simulated rig (ball, blower, M1, camera, M2 filter) runs against the
 * virtual board (vboard_core: the firmware's own m3_core, contract and net code) in lock
 * step, one simulated millisecond at a time, and the run is measured against the
 * requirement limits. The same scenarios, inputs, measurements and limits as
 * standins/hil/hil_sim.py, which it replaces scenario by scenario.
 *
 *   m3_hil --scenario NAME [options]      prints the result as JSON, exit 0 = every check passed
 *
 * Failure scenarios: the failure starts at --fault-at (10 s), its cause is cleared 1 s later and
 * the operator sends Reset, then Start, 1 s after that. Measured: time to blowers off and to
 * Fault, the cause in status, Fault kept until Reset, and the recovery to Run.
 *
 * Writes a CSV trace (10 ms) and the JSON result to --output-dir (reports/generated).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "hil_game.h"
#include "hil_op.h"
#include "hil_rig.h"
#include "vboard_core.h"

#define SETTLED_BAND_MM 20.0
static const char *const STATE_NAMES[] = {"Idle", "Launch", "Run", "Fault"};

/* failure scenarios: the cause the board must report, the requirement and the time limit to
 * Fault and to blowers off (the requirement's, or the tighter one of tests/python/test_hil_virtual.py) */
static const struct {
    const char *name, *cause, *req;
    double limit_ms;
} FAULTS[] = {
    {"camera_loss", "no_height", "R3.5", 200.0},    /* M2 silent */
    {"bridged_only", "no_height", "R3.6", 200.0},   /* only predicted heights, no real one */
    {"repeated_frame", "no_height", "R3.5", 200.0}, /* a stale camera frame with fresh sequence numbers */
    {"m2_restart", "no_height", "R3.5", 200.0},     /* heights stop, come back from a new M2 session */
    {"m1_fault", "m1_fault", "R3.11", 20.0},        /* M1 reports a blower fault (code 7) */
    {"estop", "estop", "R3.11", 20.0},              /* E-stop pressed */
    {"fan_state_lost", "fan_state_lost", "R3.11", 100.0},
};
#define N_FAULTS (sizeof FAULTS / sizeof FAULTS[0])

static int fault_index(const char *scenario)
{
    for (unsigned i = 0; i < N_FAULTS; i++)
        if (!strcmp(scenario, FAULTS[i].name)) return (int)i;
    return -1;
}

/* -1 not measured, 0 false, 1 true (JSON null / false / true) */
typedef int tristate_t;

typedef struct {
    const char *scenario;
    double duration, settle, target, step_from, step_to, move_at;
    double noise_mm, drop, model_scale, camera_delay, fault_at, amp, freq, max_delay;
    unsigned long long seed;
    bool have_seed;
    const char *output_dir;
} args_t;

typedef struct {
    double mean_err, p2p, overshoot, settle_s;
    bool have_err, have_overshoot, have_settle;
    const char *final_state;
    unsigned m1_state, fan_cmds, crc_errors;
    double started_at;
    bool started;
    double elapsed, exec_s;
    /* failure scenarios */
    bool have_off, have_fault_seen, have_lr, have_lfs, have_restarted;
    double off_after_loss_ms, fault_after_ms, restarted_at;
    double last_real_to_disable_ms, last_real_to_fault_ms, last_fs_to_disable_ms, last_fs_to_fault_ms;
    char fault_cause[24];
    tristate_t pre_fault_running, disabled_command_zero, unexpected_reenable, in_fault_until_reset;
    bool session_restarted;
    /* targets: the board's target in its status against what M4 sent for that time */
    bool have_target_err, have_refused;
    double target_err_mean, target_err_max, targets_refused;
} result_t;

/* status receive time, the board's time in it and its target, for the targets measurement */
#define STATUS_LOG 16384u
static struct {
    double rx, t, target;
} status_log[STATUS_LOG];
static unsigned n_status_log;

static void usage(void)
{
    fputs("usage: m3_hil --scenario NAME [--duration s] [--settle s] [--target mm]\n"
          "              [--step-from mm] [--step-to mm] [--move-at s] [--fault-at s] [--noise-mm mm]\n"
          "              [--drop f] [--model-scale f] [--camera-delay s] [--amp mm] [--freq hz]\n"
          "              [--max-delay s] [--seed n] [--output-dir dir]\n"
          "  NAME: hold, step, targets, commands, game, camera_loss, bridged_only, repeated_frame,\n"
          "        m2_restart, m1_fault, estop, fan_state_lost\n",
          stderr);
}

static bool parse_args(int argc, char **argv, args_t *a)
{
    *a = (args_t){"hold", 30.0, 15.0, 500.0, 300.0, 500.0, 4.0, 1.0, 0.0, 1.0, 0.030, 10.0, 100.0, 0.2, 0.150,
                  0, false, "reports/generated"};
    for (int i = 1; i < argc; i++) {
        const char *k = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(k, "-h") || !strcmp(k, "--help")) return false;
        if (!v) {
            fprintf(stderr, "m3_hil: %s needs a value\n", k);
            return false;
        }
        i++;
        if (!strcmp(k, "--scenario")) a->scenario = v;
        else if (!strcmp(k, "--duration")) a->duration = atof(v);
        else if (!strcmp(k, "--settle")) a->settle = atof(v);
        else if (!strcmp(k, "--target")) a->target = atof(v);
        else if (!strcmp(k, "--step-from")) a->step_from = atof(v);
        else if (!strcmp(k, "--step-to")) a->step_to = atof(v);
        else if (!strcmp(k, "--move-at")) a->move_at = atof(v);
        else if (!strcmp(k, "--noise-mm")) a->noise_mm = atof(v);
        else if (!strcmp(k, "--drop")) a->drop = atof(v);
        else if (!strcmp(k, "--model-scale")) a->model_scale = atof(v);
        else if (!strcmp(k, "--camera-delay")) a->camera_delay = atof(v);
        else if (!strcmp(k, "--fault-at") || !strcmp(k, "--loss-at")) a->fault_at = atof(v);
        else if (!strcmp(k, "--amp")) a->amp = atof(v);
        else if (!strcmp(k, "--freq")) a->freq = atof(v);
        else if (!strcmp(k, "--max-delay")) a->max_delay = atof(v);
        else if (!strcmp(k, "--seed")) { a->seed = strtoull(v, NULL, 10); a->have_seed = true; }
        else if (!strcmp(k, "--output-dir")) a->output_dir = v;
        else {
            fprintf(stderr, "m3_hil: unknown option %s\n", k);
            return false;
        }
    }
    if (strcmp(a->scenario, "hold") && strcmp(a->scenario, "step") && strcmp(a->scenario, "targets") &&
        strcmp(a->scenario, "commands") && strcmp(a->scenario, "game") && fault_index(a->scenario) < 0) {
        fprintf(stderr, "m3_hil: scenario %s is not in the C tool yet\n", a->scenario);
        return false;
    }
    if (!strcmp(a->scenario, "game") && a->duration < HIL_GAME_DURATION_S)
        a->duration = HIL_GAME_DURATION_S; /* the whole script */
    return a->duration > 0.0;
}

/* ---------------- one run */

static void run(const args_t *a, result_t *res, FILE *csv, hil_op_t *op, hil_level_t *m4, hil_game_t *gb)
{
    clock_t t_start = clock();
    bool step = !strcmp(a->scenario, "step");
    m3_plant_params_t pp;
    m3_plant_default_params(&pp);
    pp.c_drag *= (float)a->model_scale; /* R3.9: scale the aerodynamic coefficients */
    pp.k_air *= (float)a->model_scale;
    uint64_t seed = a->have_seed ? a->seed : (uint64_t)time(NULL);

    static hil_rig_t rig;
    static vb_t board;
    hil_rig_init(&rig, &pp, a->noise_mm, a->drop, a->camera_delay, seed);
    vb_init(&board, (float)a->target);
    hil_op_init(op);
    hil_level_init(m4, a->target, seed * 2654435761u);
    double step_at = step ? a->settle : -1.0;
    if (step) { /* M4 moves the hold level: down to --step-from, then the measured step */
        hil_level_set(m4, a->move_at, a->step_from);
        hil_level_set(m4, step_at, a->step_to);
    }
    bool targets = !strcmp(a->scenario, "targets");
    if (targets) /* M4 plays a wave: +-amp around the target, from 5 s before the measurement */
        hil_level_wave(m4, a->settle > 5.0 ? a->settle - 5.0 : 0.0, a->amp, a->freq, a->max_delay);
    if (!strcmp(a->scenario, "commands")) { /* live commands while flying (R3.10) */
        hil_op_schedule(op, a->settle, "set", "\"param\":\"kp\",\"value\":1.2");
        hil_op_schedule(op, a->settle + 0.5, "set", "\"param\":\"abs_max_rpm\",\"value\":7000"); /* safety limit */
        hil_op_schedule(op, a->settle + 1.0, "set", "\"param\":\"kp\",\"value\":999");          /* out of range */
        hil_op_schedule(op, a->settle + 1.5, "mode", "\"mode\":\"game\"");                         /* flying */
    }
    bool game = !strcmp(a->scenario, "game"), game_start_due = game;
    if (game) hil_game_init(gb, op, a->target);
    n_status_log = 0;

    int fi = fault_index(a->scenario);
    bool fault = fi >= 0;
    double fault_at = fault ? a->fault_at : -1.0, clear_at = fault_at + 1.0, restart_at = fault_at + 2.0;
    bool fault_seen = false, fault_latched = true, have_lr_before = false, have_fs_before = false;
    bool have_off = false;
    double fault_seen_at = 0.0, off_at = 0.0, last_real_before = 0.0, last_fs_before = 0.0;
    res->pre_fault_running = res->disabled_command_zero = res->unexpected_reenable = res->in_fault_until_reset = -1;

    double step_dir = a->step_to >= a->step_from ? 1.0 : -1.0;
    double sum_err = 0.0, lo = INFINITY, hi = -INFINITY, overshoot = 0.0, settled_since = -1.0;
    unsigned long n_err = 0;
    bool have_overshoot = false;
    static uint8_t from_board[VB_SERIAL_CAP];
    size_t from_board_n = 0;
    ct_decoder_t out_dec; /* the board's Serial2, read like M1 does */
    ct_decoder_init(&out_dec);

    fprintf(csv, "t_s,true_h_mm,meas_mm,board_target_mm,ref_mm,rpm,rpm_cmd,m1_state,board_state,requested_rpm\n");
    uint32_t total_ms = (uint32_t)llround(a->duration * 1000.0);
    double now = 0.0;
    for (uint32_t ms = 1; ms <= total_ms; ms++) {
        now = ms / 1000.0;
        uint8_t usb[HIL_RIG_OUT_CAP], m1[HIL_RIG_OUT_CAP];
        size_t usb_n, m1_n;
        if (fault) {
            const char *sc = a->scenario;
            uint8_t state_before = board.ctrl.fsm.state; /* after the last millisecond, as the operator sees it */
            if (now >= fault_at && now < clear_at) { /* the failure */
                if (!strcmp(sc, "camera_loss") || !strcmp(sc, "m2_restart")) rig.camera = HIL_CAM_OFF;
                else if (!strcmp(sc, "repeated_frame")) rig.camera = HIL_CAM_REPEATED;
                else if (!strcmp(sc, "bridged_only")) rig.camera = HIL_CAM_BRIDGED;
                else if (!strcmp(sc, "fan_state_lost")) rig.fan_state_on = false;
                else if (!strcmp(sc, "m1_fault") && rig.m1.state != M1_FAULT) hil_m1_inject_fault(&rig.m1, 7);
                else if (!strcmp(sc, "estop") && !rig.m1.estop_pressed) hil_m1_press_estop(&rig.m1);
            }
            if (now >= clear_at && (rig.camera != HIL_CAM_OK || !rig.fan_state_on || rig.m1.fault_latched ||
                                    rig.m1.estop_pressed)) { /* the cause is gone */
                if (!strcmp(sc, "m2_restart") && !res->session_restarted) { /* M2 comes back restarted */
                    uint32_t old = rig.m2_session;
                    do rig.m2_session = hil_new_session();
                    while (rig.m2_session == old);
                    rig.frame_no = 0;
                    m2si_init(&rig.m2f);
                    res->session_restarted = true;
                }
                rig.camera = HIL_CAM_OK;
                rig.fan_state_on = true;
                rig.next_fs = now;
                hil_m1_clear(&rig.m1);
            }
            if (now >= restart_at && res->in_fault_until_reset < 0) { /* the operator: Reset, then Start */
                res->in_fault_until_reset = fault_latched && fault_seen && state_before == ST_FAULT;
                hil_op_restart(op, now);
            }
            if (now >= fault_at && res->pre_fault_running < 0) {
                res->pre_fault_running = state_before == ST_RUN;
                have_lr_before = rig.have_real_rx;
                last_real_before = rig.last_real_rx_s;
                have_fs_before = rig.have_fs_rx;
                last_fs_before = rig.last_fan_state_rx_s;
            }
        }
        hil_rig_step(&rig, now, 0.001, from_board, from_board_n, usb, &usb_n, m1, &m1_n);

        if (game_start_due && now >= HIL_GAME_START_AT_S) { /* after Stop and mode game */
            game_start_due = false;
            hil_op_restart(op, now);
        }
        hil_dgrams_t dg = {.n = 0};
        hil_op_step(op, now, &dg);
        if (step || targets) hil_level_step(m4, now, &dg);
        for (unsigned i = 0; i < dg.n; i++) vb_rx_udp(&board, dg.d[i], dg.len[i], ms);
        if (usb_n) vb_rx_usb(&board, usb, usb_n, ms);
        if (m1_n) vb_rx_m1(&board, m1, m1_n, ms);
        uint8_t game_frame[CT_MAX_FRAME];
        if (game) {
            size_t n = hil_game_out(gb, now, game_frame);
            if (n) vb_rx_game(&board, game_frame, n, ms);
        }
        vb_tick(&board, ms);
        if (game && hil_game_in_due(gb, now)) {
            size_t n = vb_game_in(&board, ms, game_frame);
            hil_game_on_bytes(gb, now, game_frame, n, rig.plant.h_mm);
        }
        ct_frame_t f; /* the board's Serial2 in this millisecond: when are the blowers commanded off? */
        for (size_t i = 0; i < board.serial_len; i++)
            for (bool got = ct_decoder_feed(&out_dec, board.serial[i], &f); got; got = ct_decoder_poll(&out_dec, &f)) {
                ct_fan_cmd_t c;
                if (f.type != CT_FAN_CMD || !ct_unpack_fan_cmd(f.payload, f.len, &c)) continue;
                if (game) hil_game_on_fan_cmd(gb, now, &c);
                if (!fault || res->pre_fault_running != 1 || now >= restart_at) continue;
                if (!have_off && !(c.flags & CT_FCMD_ENABLE)) {
                    have_off = true;
                    off_at = now;
                    res->disabled_command_zero = c.bottom_rpm == 0 && c.top_level == 0;
                    res->unexpected_reenable = 0;
                } else if (have_off) {
                    if (c.flags & CT_FCMD_ENABLE) res->unexpected_reenable = 1;
                    else if (c.bottom_rpm || c.top_level) res->disabled_command_zero = 0;
                }
            }
        memcpy(from_board, board.serial, board.serial_len);
        from_board_n = board.serial_len;
        unsigned n_status_before = op->n_status;
        hil_op_receive(op, now, board.udp, board.udp_len);
        vb_clear_out(&board);
        if (game && op->n_status != n_status_before) hil_game_on_status(gb, now, op->status, op->status_len);
        if (op->n_status != n_status_before && n_status_log < STATUS_LOG) {
            status_log[n_status_log].rx = now;
            status_log[n_status_log].t = op->status_t_s;
            status_log[n_status_log].target = op->have_target ? op->target_mm : NAN;
            n_status_log++;
        }

        double ref = step || targets ? hil_level_at(m4, now) : a->target;
        double h = rig.plant.h_mm;
        if (fault && now >= fault_at) {
            uint8_t st = board.ctrl.fsm.state;
            if (fault_seen && now < restart_at && st != ST_FAULT) fault_latched = false;
            if (res->pre_fault_running == 1 && !fault_seen && now < restart_at && st == ST_FAULT) {
                fault_seen = true;
                fault_seen_at = now;
            }
            if (fault_seen && !res->fault_cause[0] && op->have_status && !strcmp(op->state, "fault") &&
                op->status_rx_s >= fault_at)
                snprintf(res->fault_cause, sizeof res->fault_cause, "%s", op->fault);
        } else if (step && now >= step_at) {
            double o = step_dir * (h - a->step_to);
            if (!have_overshoot || o > overshoot) overshoot = o;
            have_overshoot = true;
            if (fabs(h - ref) > SETTLED_BAND_MM) settled_since = -1.0;
            else if (settled_since < 0.0) settled_since = now;
            if (now >= step_at + 4.0) {
                sum_err += fabs(h - ref);
                n_err++;
                if (h < lo) lo = h;
                if (h > hi) hi = h;
            }
        } else if (!step && !fault && !game && now >= a->settle) {
            sum_err += fabs(h - ref);
            n_err++;
            if (h < lo) lo = h;
            if (h > hi) hi = h;
        }

        if (ms % 10 == 0) { /* one CSV row every 10 ms */
            fprintf(csv, "%.3f,%.1f,", now, h);
            if (rig.have_meas) fprintf(csv, "%.1f", rig.last_meas);
            fputc(',', csv);
            if (op->have_target) fprintf(csv, "%g", op->target_mm);
            fprintf(csv, ",%.1f,%.0f,%.0f,%u,%s,", ref, rig.plant.rpm, rig.m1.rpm_cmd, rig.m1.state,
                    STATE_NAMES[board.ctrl.fsm.state & 3u]);
            if (rig.m1.requested_rpm >= 0) fprintf(csv, "%ld", (long)rig.m1.requested_rpm);
            fputc('\n', csv);
        }
    }

    res->final_state = STATE_NAMES[board.ctrl.fsm.state & 3u];
    res->m1_state = rig.m1.state;
    res->fan_cmds = rig.m1.cmds;
    res->crc_errors = rig.dec.crc_errors;
    res->started = op->n_starts > 0;
    res->started_at = op->n_starts ? op->start_times[0] : 0.0;
    if (fault) {
        res->have_off = have_off;
        res->off_after_loss_ms = (off_at - fault_at) * 1000.0;
        res->have_fault_seen = fault_seen;
        res->fault_after_ms = round((fault_seen_at - fault_at) * 10000.0) / 10.0;
        res->have_lr = have_lr_before;
        res->last_real_to_disable_ms = (off_at - last_real_before) * 1000.0;
        res->last_real_to_fault_ms = (fault_seen_at - last_real_before) * 1000.0;
        res->have_lfs = have_fs_before;
        res->last_fs_to_disable_ms = (off_at - last_fs_before) * 1000.0;
        res->last_fs_to_fault_ms = (fault_seen_at - last_fs_before) * 1000.0;
        res->have_restarted = op->n_starts >= 2;
        res->restarted_at = res->have_restarted ? op->start_times[1] : 0.0;
    }
    res->elapsed = now;
    res->have_err = n_err > 0;
    if (n_err) {
        res->mean_err = sum_err / (double)n_err;
        res->p2p = hi - lo;
    }
    res->have_overshoot = have_overshoot;
    res->overshoot = overshoot;
    res->have_settle = have_overshoot && settled_since >= 0.0 && !strcmp(res->final_state, "Run");
    res->settle_s = res->have_settle ? settled_since - step_at : 0.0;
    if (targets) {
        /* The board's clock in status.t is the simulated clock here; it is mapped with the offset
         * of the fastest status (smallest receive - send), as hil_sim.py does. */
        double off = INFINITY, sum = 0.0;
        unsigned n = 0;
        for (unsigned i = 0; i < n_status_log; i++)
            if (status_log[i].rx - status_log[i].t < off) off = status_log[i].rx - status_log[i].t;
        for (unsigned i = 0; i < n_status_log; i++) {
            double tb = status_log[i].t + off;
            if (tb < a->settle || isnan(status_log[i].target)) continue;
            double e = fabs(status_log[i].target - hil_level_at(m4, tb));
            sum += e;
            if (!n || e > res->target_err_max) res->target_err_max = e;
            n++;
        }
        res->have_target_err = n > 0;
        res->target_err_mean = n ? sum / n : 0.0;
        res->have_refused = op->have_status &&
                            hil_json_num(op->status, op->status_len, "targets_refused", &res->targets_refused);
    }
    res->exec_s = (double)(clock() - t_start) / CLOCKS_PER_SEC;
}

/* ---------------- checks: the requirement limits, as tests/run_all.py and the Python tests */

typedef struct {
    char text[128];
    bool pass;
} check_t;

static unsigned checks(const args_t *a, const result_t *r, const hil_op_t *op, const hil_level_t *m4,
                       const hil_game_t *g, check_t *c)
{
    unsigned n = 0;
#define CHECK(ok, ...) (snprintf(c[n].text, sizeof c[n].text, __VA_ARGS__), c[n].pass = (ok), n++)
    double run_s = a->duration - (r->started ? r->started_at : a->duration);
    CHECK(r->started, "Reset then Start accepted (at %.3f s)", r->started_at);
    if (strcmp(a->scenario, "game")) /* the game ends with a Stop, checked below */
        CHECK(!strcmp(r->final_state, "Run") && r->m1_state == M1_RUN, "still flying at the end: board %s, M1 %u",
          r->final_state, r->m1_state);
    CHECK(r->crc_errors == 0, "no CRC errors on the M1 line: %u", r->crc_errors);
    CHECK(op->bad_json == 0, "every datagram from the board is JSON: %u bad", op->bad_json);
    CHECK(r->fan_cmds >= (unsigned)(100.0 * (run_s - 1.0)), "R3.4 fan_cmd every 10 ms: %u in %.1f s flying",
          r->fan_cmds, run_s);
    CHECK(op->n_status >= (unsigned)(a->duration * 30.0 * 0.95) && op->n_status <= (unsigned)(a->duration * 30.0 * 1.05) + 1,
          "status at 30 Hz: %u in %.0f s", op->n_status, a->duration);
    int fi = fault_index(a->scenario);
    if (fi >= 0) {
        const char *q = FAULTS[fi].req;
        double lim = FAULTS[fi].limit_ms;
        CHECK(r->pre_fault_running == 1, "%s flying when the failure starts at %.1f s", q, a->fault_at);
        CHECK(r->have_fault_seen && r->fault_after_ms <= lim, "%s board in Fault %.1f ms after the failure <= %.0f", q,
              r->fault_after_ms, lim);
        CHECK(r->have_off && r->off_after_loss_ms <= lim, "%s blowers commanded off %.1f ms after the failure <= %.0f", q,
              r->off_after_loss_ms, lim);
        if (!strcmp(FAULTS[fi].cause, "no_height")) { /* counted from the last real height M2 sent */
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
        CHECK(r->have_restarted && r->restarted_at >= a->fault_at + 2.0 && r->restarted_at < a->fault_at + 3.5,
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
        bool order = op->n_acks == 6;
        for (unsigned i = 2; i < op->n_acks && i < HIL_OP_ACK_LOG; i++) {
            const hil_ack_t *k = &op->ack_log[i];
            snprintf(got + strlen(got), sizeof got - strlen(got), "%s%s", i > 2 ? ", " : "", k->reason);
            if (i - 2 < 4 && strcmp(k->reason, want[i - 2])) order = false;
        }
        CHECK(order, "R3.10 ack reasons: %s (ok, read_only, out_of_range, wrong_state)", got);
        const hil_ack_t *k = op->ack_log;
        bool kp = op->n_acks == 6 && k[2].ok && k[2].have_applied && k[2].applied == 1.2 && !k[4].ok &&
                  k[4].have_applied && k[4].applied == 1.2;
        CHECK(kp, "R3.10 kp 1.2 applied, kp 999 refused and kp still 1.2");
        bool lim = op->n_acks == 6 && !strcmp(k[3].param, "abs_max_rpm") && !k[3].ok && k[3].have_applied &&
                   k[3].applied == 6000.0;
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
        for (unsigned i = 0; i < op->n_acks && i < HIL_OP_ACK_LOG; i++) {
            stop = stop || (op->ack_log[i].ok && !strcmp(op->ack_log[i].cmd, "stop"));
            mode = mode || (op->ack_log[i].ok && !strcmp(op->ack_log[i].cmd, "mode"));
        }
        CHECK(stop && mode, "Stop and mode game accepted");
    } else if (!strcmp(a->scenario, "hold")) {
        /* R3.9 limits: they hold for the bad-data run (5 mm noise, 5 %% drops) and any better one */
        CHECK(r->have_err && r->mean_err <= 30.0, "R3.9 mean error %.2f mm <= 30", r->mean_err);
        CHECK(r->have_err && r->p2p <= 50.0, "R3.9 oscillation %.2f mm <= 50", r->p2p);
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

static void json_tri(FILE *f, const char *key, tristate_t v)
{
    fprintf(f, ",\"%s\":%s", key, v < 0 ? "null" : v ? "true" : "false");
}

static void write_json(FILE *f, const args_t *a, const result_t *r, const hil_op_t *op, const hil_level_t *m4,
                       const check_t *c, unsigned nc, const char *csv_path)
{
    bool pass = true;
    for (unsigned i = 0; i < nc; i++) pass = pass && c[i].pass;
    fprintf(f, "{\"tool\":\"m3_hil\",\"scenario\":\"%s\",\"mode\":\"virtual\",\"duration_s\":%g,\"target_mm\":%g",
            a->scenario, a->duration, !strcmp(a->scenario, "step") ? a->step_to : a->target);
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
    fprintf(f, ",\"status_msgs\":%u,\"bad_json\":%u,\"targets_sent\":%u", op->n_status, op->bad_json, m4->sent);
    fprintf(f, ",\"last_status\":%s", op->have_status ? op->status : "null");
    fprintf(f, ",\"acks\":[%s]", op->acks);
    fputs(",\"log\":\"", f);
    for (const char *p = csv_path; *p; p++) fputc(*p == '\\' ? '/' : *p, f); /* a JSON-safe path */
    fputs("\",\"checks\":[", f);
    for (unsigned i = 0; i < nc; i++)
        fprintf(f, "%s{\"check\":\"%s\",\"pass\":%s}", i ? "," : "", c[i].text, c[i].pass ? "true" : "false");
    fprintf(f, "],\"pass\":%s}\n", pass ? "true" : "false");
}

int main(int argc, char **argv)
{
    args_t a;
    if (!parse_args(argc, argv, &a)) {
        usage();
        return 2;
    }
    char stamp[32], csv_path[512], json_path[512];
    time_t t = time(NULL);
    strftime(stamp, sizeof stamp, "%Y-%m-%d_%H-%M-%S", localtime(&t));
    snprintf(csv_path, sizeof csv_path, "%s/m3hil_%s_virtual_%s_%u.csv", a.output_dir, a.scenario, stamp,
             (unsigned)(hil_new_session() & 0xFFFFu));
    snprintf(json_path, sizeof json_path, "%.*s.json", (int)(strlen(csv_path) - 4), csv_path);
    FILE *csv = fopen(csv_path, "w");
    if (!csv) {
        fprintf(stderr, "m3_hil: cannot write %s (does --output-dir exist?)\n", csv_path);
        return 2;
    }
    static hil_op_t op;
    static hil_level_t m4;
    static hil_game_t game;
    result_t r;
    memset(&r, 0, sizeof r);
    run(&a, &r, csv, &op, &m4, &game);
    fclose(csv);

    check_t c[32];
    unsigned nc = checks(&a, &r, &op, &m4, &game, c);
    bool pass = true;
    for (unsigned i = 0; i < nc; i++) {
        pass = pass && c[i].pass;
        fprintf(stderr, "%s  %s\n", c[i].pass ? "PASS" : "FAIL", c[i].text);
    }
    write_json(stdout, &a, &r, &op, &m4, c, nc, csv_path);
    FILE *jf = fopen(json_path, "w");
    if (jf) {
        write_json(jf, &a, &r, &op, &m4, c, nc, csv_path);
        fclose(jf);
    }
    return pass ? 0 : 1;
}
