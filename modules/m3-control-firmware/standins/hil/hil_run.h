/*
 * One HIL run (R3.13): the simulated rig (ball, blower, M1, camera, M2 filter), the M4 and M5
 * stand-ins and the control board, virtual or real (hil_link.h), measured against the
 * requirement limits. m3_hil (one run), m3_verify (suites) and m3_panel (live window) use it.
 *
 *   hil_args_parse, hil_run_begin, hil_run_step until it returns false, hil_run_finish
 *
 * Virtual board: one step is one simulated millisecond, in lock step, as fast as the computer can.
 * Real board: one step is one pass of a loop of about 1 kHz of wall-clock time.
 */
#ifndef HIL_RUN_H
#define HIL_RUN_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "hil_game.h"
#include "hil_link.h"
#include "hil_op.h"
#include "hil_rig.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HIL_OPTIONS_HELP \
    "  scenarios  hold step targets commands game manual camera_loss bridged_only repeated_frame\n" \
    "             m2_restart m1_fault estop fan_state_lost\n" \
    "  run        --duration s  --settle s  --target mm  --seed n  --output-dir dir\n" \
    "  bad data   --noise-mm mm  --drop fraction  --model-scale f  --camera-delay s\n" \
    "  ball       --plant-params file: M4's model file (m4 fit), so the ball is the one M4 computes for\n" \
    "  step       --step-from mm  --step-to mm  --move-at s\n" \
    "  targets    --amp mm  --freq hz  --max-delay s\n" \
    "  failures   --fault-at s\n" \
    "  real board --board  [--config file] [--height-port COM3] [--m1-port COM4] [--game-port COM5]\n" \
    "             [--board-ip a.b.c.d] [--listen port] [--no-restart] [--net-load datagrams/s]\n" \
    "             --real-m1: the real M1 and its blower are on Serial2, only the heights are simulated\n" \
    "  manual     --no-m4: send no target_points, M5's gateway sets the target\n"

typedef struct {
    char scenario[24];
    double duration, settle, target, step_from, step_to, move_at;
    double noise_mm, drop, model_scale, camera_delay, fault_at, amp, freq, max_delay, net_load;
    unsigned long long seed;
    bool have_seed;
    bool board, real_m1, restart, no_m4;
    char output_dir[384];
    hil_config_t cfg; /* ports and addresses, from the config file and the options */
    m3_plant_params_t plant;
} hil_args_t;

/* argv[0] is the first option. false: err says why (empty for --help). */
bool hil_args_parse(hil_args_t *a, int argc, const char *const *argv, char *err, size_t cap);

/* -1 not measured, 0 false, 1 true (JSON null / false / true) */
typedef int hil_tri_t;

typedef struct {
    double mean_err, p2p, overshoot, settle_s;
    bool have_err, have_overshoot, have_settle;
    const char *final_state;
    unsigned m1_state, fan_cmds, crc_errors;
    bool started;
    double started_at, elapsed, exec_s;
    /* failure scenarios */
    bool have_off, have_fault_seen, have_lr, have_lfs, have_restarted;
    double off_after_loss_ms, fault_after_ms, restarted_at;
    double last_real_to_disable_ms, last_real_to_fault_ms, last_fs_to_disable_ms, last_fs_to_fault_ms;
    char fault_cause[24];
    hil_tri_t pre_fault_running, disabled_command_zero, unexpected_reenable, in_fault_until_reset;
    bool session_restarted;
    /* targets: the board's target in its status against what M4 sent for that time */
    bool have_target_err, have_refused;
    double target_err_mean, target_err_max, targets_refused;
    /* fan_cmd intervals on the M1 line (R3.4) */
    unsigned fan_n, fan_gaps_over_12ms, fan_seq_errors, fan_session_changes, fan_batched;
    double fan_mean_ms, fan_min_ms, fan_max_ms;
    /* real board: R3.3 counters from status.diag, one-way Wi-Fi delay above the fastest status */
    bool have_diag, have_net_delay;
    double lat_max_us, lat_over_5ms, heights_lost, heights_used;
    double net_p50_ms, net_p99_ms, net_max_ms;
} hil_result_t;

typedef struct {
    char text[128]; /* starts with the requirement ID when it checks one */
    bool pass;
} hil_check_t;
#define HIL_CHECKS 40u

typedef struct { /* one CSV row, every 10 ms */
    double t, h, ref;
    bool have_meas, have_target;
    double meas, board_target, rpm, rpm_cmd;
    int m1_state, state; /* state: ct's m3_state_t, -1 before the first status */
    int32_t requested_rpm;
} hil_sample_t;

#define HIL_STATUS_LOG 131072u /* over an hour at 30 Hz */

typedef struct {
    hil_args_t a;
    hil_link_t link;
    hil_rig_t rig;
    hil_op_t op;
    hil_level_t m4;
    hil_game_t game;
    hil_result_t res;
    hil_check_t checks[HIL_CHECKS];
    unsigned n_checks;
    bool pass;
    bool no_sleep;  /* set after hil_run_begin: the caller waits 1 ms between steps (real board) */
    bool no_plot;   /* set after hil_run_begin: no SVG files */
    char base[480]; /* output files: base + .csv, _fan_timing.csv, .json, .svg */
    double now;
    bool have_sample; /* sample was filled in this step */
    hil_sample_t sample;
    /* internal */
    FILE *csv, *fan_csv;
    double t_start, t0, last_sample;
    uint32_t ms;
    int fi;
    bool is_step, is_targets, is_game, is_manual, game_start_due, m4_sends;
    double step_at, clear_at, restart_at, next_load;
    unsigned load_sent;
    bool fault_seen, fault_latched, have_lr_before, have_fs_before;
    double fault_seen_at, off_at, last_real_before, last_fs_before;
    double sum_err, lo, hi, settled_since;
    unsigned long n_err;
    ct_decoder_t out_dec;
    uint8_t from_board[VB_SERIAL_CAP];
    size_t from_board_n;
    bool have_fan;
    double fan_last_t, fan_sum_ms;
    uint32_t fan_last_seq, fan_last_session;
    unsigned fan_intervals;
    struct {
        double rx, t, target;
    } status_log[HIL_STATUS_LOG];
    unsigned n_status_log;
} hil_run_t; /* large: static or on the heap */

bool hil_run_begin(hil_run_t *r, const hil_args_t *a, char *err, size_t cap);
bool hil_run_step(hil_run_t *r); /* false: the run is over, call hil_run_finish */
/* Measurements, checks, JSON and SVG files; closes the board. Returns r->pass. */
bool hil_run_finish(hil_run_t *r);
void hil_run_write_json(FILE *f, const hil_run_t *r);

/* ---- a person's actions during scenario manual */
typedef enum { HIL_SW_CAMERA_OFF, HIL_SW_BRIDGED, HIL_SW_FAN_STATE_OFF, HIL_SW_M1_FAULT, HIL_SW_ESTOP, HIL_SWITCHES } hil_switch_t;
void hil_run_command(hil_run_t *r, const char *cmd, const char *fields); /* fields: hil_op_schedule */
void hil_run_level(hil_run_t *r, double mm);
void hil_run_wave(hil_run_t *r, bool on); /* --amp, --freq around the level */
void hil_run_switch(hil_run_t *r, hil_switch_t s, bool on);

extern const char *const HIL_STATE_NAMES[4];
bool hil_is_fault_scenario(const char *name);

#ifdef __cplusplus
}
#endif
#endif
