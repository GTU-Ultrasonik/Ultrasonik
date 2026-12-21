/*
 * m3_hil: the HIL simulator in C (R3.13), first part: the virtual board and the hold and step
 * scenarios. The simulated rig (ball, blower, M1, camera, M2 filter) runs against the
 * virtual board (vboard_core: the firmware's own m3_core, contract and net code) in lock
 * step, one simulated millisecond at a time, and the run is measured against the
 * requirement limits. The same scenarios, inputs, measurements and limits as
 * standins/hil/hil_sim.py, which it replaces scenario by scenario.
 *
 *   m3_hil --scenario hold|step [options]       prints the result as JSON, exit 0 = every check passed
 *
 * Writes a CSV trace (10 ms) and the JSON result to --output-dir (reports/generated).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "hil_op.h"
#include "hil_rig.h"
#include "vboard_core.h"

#define SETTLED_BAND_MM 20.0
static const char *const STATE_NAMES[] = {"Idle", "Launch", "Run", "Fault"};

typedef struct {
    const char *scenario;
    double duration, settle, target, step_from, step_to, move_at;
    double noise_mm, drop, model_scale, camera_delay;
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
} result_t;

static void usage(void)
{
    fputs("usage: m3_hil --scenario hold|step [--duration s] [--settle s] [--target mm]\n"
          "              [--step-from mm] [--step-to mm] [--move-at s] [--noise-mm mm] [--drop f]\n"
          "              [--model-scale f] [--camera-delay s] [--seed n] [--output-dir dir]\n",
          stderr);
}

static bool parse_args(int argc, char **argv, args_t *a)
{
    *a = (args_t){"hold", 30.0, 15.0, 500.0, 300.0, 500.0, 4.0, 1.0, 0.0, 1.0, 0.030, 0, false,
                  "reports/generated"};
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
        else if (!strcmp(k, "--seed")) { a->seed = strtoull(v, NULL, 10); a->have_seed = true; }
        else if (!strcmp(k, "--output-dir")) a->output_dir = v;
        else {
            fprintf(stderr, "m3_hil: unknown option %s\n", k);
            return false;
        }
    }
    if (strcmp(a->scenario, "hold") && strcmp(a->scenario, "step")) {
        fprintf(stderr, "m3_hil: scenario %s is not in the C tool yet (hold, step)\n", a->scenario);
        return false;
    }
    return a->duration > 0.0;
}

/* ---------------- one run */

static void run(const args_t *a, result_t *res, FILE *csv, hil_op_t *op, hil_level_t *m4)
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
        hil_rig_step(&rig, now, 0.001, from_board, from_board_n, usb, &usb_n, m1, &m1_n);

        hil_dgrams_t dg = {.n = 0};
        hil_op_step(op, now, &dg);
        if (step) hil_level_step(m4, now, &dg);
        for (unsigned i = 0; i < dg.n; i++) vb_rx_udp(&board, dg.d[i], dg.len[i], ms);
        if (usb_n) vb_rx_usb(&board, usb, usb_n, ms);
        if (m1_n) vb_rx_m1(&board, m1, m1_n, ms);
        vb_tick(&board, ms);
        memcpy(from_board, board.serial, board.serial_len);
        from_board_n = board.serial_len;
        hil_op_receive(op, now, board.udp, board.udp_len);
        vb_clear_out(&board);

        double ref = step ? hil_level_at(m4, now) : a->target;
        double h = rig.plant.h_mm;
        if (step && now >= step_at) {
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
        } else if (!step && now >= a->settle) {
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
    res->started_at = op->n_starts ? op->started_at : 0.0;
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
    res->exec_s = (double)(clock() - t_start) / CLOCKS_PER_SEC;
}

/* ---------------- checks: the requirement limits, as tests/run_all.py and the Python tests */

typedef struct {
    char text[128];
    bool pass;
} check_t;

static unsigned checks(const args_t *a, const result_t *r, const hil_op_t *op, check_t *c)
{
    unsigned n = 0;
#define CHECK(ok, ...) (snprintf(c[n].text, sizeof c[n].text, __VA_ARGS__), c[n].pass = (ok), n++)
    double run_s = a->duration - (r->started ? r->started_at : a->duration);
    CHECK(r->started, "Reset then Start accepted (at %.3f s)", r->started_at);
    CHECK(!strcmp(r->final_state, "Run") && r->m1_state == M1_RUN, "still flying at the end: board %s, M1 %u",
          r->final_state, r->m1_state);
    CHECK(r->crc_errors == 0, "no CRC errors on the M1 line: %u", r->crc_errors);
    CHECK(op->bad_json == 0, "every datagram from the board is JSON: %u bad", op->bad_json);
    CHECK(r->fan_cmds >= (unsigned)(100.0 * (run_s - 1.0)), "R3.4 fan_cmd every 10 ms: %u in %.1f s flying",
          r->fan_cmds, run_s);
    CHECK(op->n_status >= (unsigned)(a->duration * 30.0 * 0.95) && op->n_status <= (unsigned)(a->duration * 30.0 * 1.05) + 1,
          "status at 30 Hz: %u in %.0f s", op->n_status, a->duration);
    if (!strcmp(a->scenario, "hold")) {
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
    fprintf(f, "},\"simulated_elapsed_s\":%.3f,\"execution_seconds\":%.3f", r->elapsed, r->exec_s);
    json_num(f, "mean_err_mm", r->have_err, r->mean_err);
    json_num(f, "p2p_mm", r->have_err, r->p2p);
    json_num(f, "overshoot_mm", r->have_overshoot, r->overshoot);
    json_num(f, "settle_s", r->have_settle, r->settle_s);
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
    result_t r;
    memset(&r, 0, sizeof r);
    run(&a, &r, csv, &op, &m4);
    fclose(csv);

    check_t c[16];
    unsigned nc = checks(&a, &r, &op, c);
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
