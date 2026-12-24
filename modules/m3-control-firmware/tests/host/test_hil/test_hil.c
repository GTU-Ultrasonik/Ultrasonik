/* The HIL tools themselves: a person's actions in scenario manual, M5 as the only target sender,
 * the raw serial frames of the game board and fan_config, the M2 stand-in, options and failures. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "hil_run.h"
#include "host.h"
#include "unity.h"

static hil_run_t run;

void setUp(void) {}
void tearDown(void) {}

static void begin(int argc, const char *const *argv)
{
    static hil_args_t a;
    char err[256];
    TEST_ASSERT_TRUE_MESSAGE(hil_args_parse(&a, argc, argv, err, sizeof err), err);
    snprintf(a.output_dir, sizeof a.output_dir, "reports/generated/test_hil");
    TEST_ASSERT_TRUE_MESSAGE(hil_run_begin(&run, &a, err, sizeof err), err);
    run.no_plot = true;
}
#define BEGIN(...) do { const char *const av[] = {__VA_ARGS__}; begin((int)(sizeof av / sizeof av[0]), av); } while (0)

static void until(double t)
{
    while (run.now < t - 1e-9) TEST_ASSERT_TRUE(hil_run_step(&run));
}
static const char *state(void) { return HIL_STATE_NAMES[run.link.vb.ctrl.fsm.state & 3]; }
static void expect_ack(unsigned back, const char *reason, bool ok, double applied)
{
    const hil_ack_t *k = &run.op.ack_log[(run.op.n_acks_seen - 1u - back) % HIL_OP_ACK_LOG];
    TEST_ASSERT_EQUAL_STRING(reason, k->reason);
    TEST_ASSERT_EQUAL(ok, k->ok);
    TEST_ASSERT_TRUE(k->have_applied);
    TEST_ASSERT_TRUE(fabs(k->applied - applied) < 1e-3);
}

void test_R3_2_person_flies_and_recovers_from_every_failure(void)
{
    static const struct {
        hil_switch_t sw;
        const char *cause;
    } F[] = {{HIL_SW_CAMERA_OFF, "no_height"}, {HIL_SW_BRIDGED, "no_height"}, {HIL_SW_M1_FAULT, "m1_fault"},
             {HIL_SW_ESTOP, "estop"},          {HIL_SW_FAN_STATE_OFF, "fan_state_lost"}};
    BEGIN("--scenario", "manual", "--seed", "22", "--duration", "43");
    until(0.5);
    TEST_ASSERT_EQUAL_STRING("Fault", state()); /* nothing starts by itself */
    hil_run_command(&run, "reset", "");
    until(1.2);
    hil_run_command(&run, "start", "");
    until(3.0);
    TEST_ASSERT_EQUAL_STRING("Run", state());
    hil_run_command(&run, "stop", "");
    until(3.8);
    TEST_ASSERT_EQUAL_STRING("Idle", state());
    hil_run_command(&run, "start", "");
    until(5.0);
    hil_run_level(&run, 600.0);
    until(6.0);
    hil_run_command(&run, "set", "\"param\":\"kp\",\"value\":2.2");
    until(6.3);
    expect_ack(0, "ok", true, 2.2);
    hil_run_command(&run, "set", "\"param\":\"kp\",\"value\":999");
    until(6.6);
    expect_ack(0, "out_of_range", false, 2.2);
    hil_run_command(&run, "set", "\"param\":\"abs_max_rpm\",\"value\":6000");
    until(7.5);
    expect_ack(0, "read_only", false, 6000.0);
    TEST_ASSERT_TRUE(run.op.have_target && run.op.target_mm == 600.0);
    for (unsigned i = 0; i < sizeof F / sizeof F[0]; i++) {
        double t = 9.0 + 7.0 * i;
        until(t);
        TEST_ASSERT_EQUAL_STRING("Run", state());
        hil_run_switch(&run, F[i].sw, true);
        until(t + 0.6);
        TEST_ASSERT_EQUAL_STRING("Fault", state());
        TEST_ASSERT_EQUAL_STRING(F[i].cause, run.op.fault);
        TEST_ASSERT_TRUE(run.rig.m1.rpm_cmd == 0.0f);
        until(t + 0.9);
        hil_run_switch(&run, F[i].sw, false);
        until(t + 2.0);
        TEST_ASSERT_EQUAL_STRING("Fault", state()); /* the cause is gone, only Reset leaves Fault */
        hil_run_command(&run, "reset", "");
        until(t + 2.9);
        hil_run_command(&run, "start", "");
        until(t + 4.2);
        TEST_ASSERT_EQUAL_STRING("Run", state());
    }
    TEST_ASSERT_TRUE(hil_run_finish(&run));
}

void test_R3_7_wave_then_hold_then_stop(void)
{
    BEGIN("--scenario", "manual", "--seed", "21", "--duration", "11");
    until(0.2);
    hil_run_command(&run, "reset", "");
    until(0.6);
    hil_run_command(&run, "mode", "\"mode\":\"wave\"");
    until(0.8);
    hil_run_wave(&run, true);
    until(1.0);
    hil_run_command(&run, "start", "");
    until(2.5);
    TEST_ASSERT_EQUAL_STRING("Run", state());
    TEST_ASSERT_TRUE(run.op.target_mm > 550.0); /* 500 + 100 sin(2 pi 0.2 1.7) */
    until(4.0);
    hil_run_command(&run, "stop", "");
    until(4.3);
    hil_run_command(&run, "mode", "\"mode\":\"hold\"");
    hil_run_wave(&run, false);
    until(4.6);
    hil_run_command(&run, "start", "");
    until(7.0);
    hil_run_level(&run, 450.0);
    until(9.0);
    TEST_ASSERT_EQUAL_STRING("Run", state());
    TEST_ASSERT_TRUE(run.op.target_mm == 450.0);
    until(10.0);
    hil_run_command(&run, "stop", "");
    until(10.2);
    TEST_ASSERT_EQUAL_STRING("Idle", state());
    TEST_ASSERT_TRUE(run.rig.m1.rpm_cmd == 0.0f);
    TEST_ASSERT_TRUE(hil_run_finish(&run));
}

void test_R3_10_m5_alone_sets_the_height_and_stops(void)
{
    BEGIN("--scenario", "manual", "--no-m4", "--seed", "21", "--duration", "8");
    until(0.1);
    hil_run_command(&run, "reset", "");
    until(0.4);
    hil_run_command(&run, "start", "");
    until(2.0);
    hil_run_command(&run, "set", "\"param\":\"target_mm\",\"value\":450");
    until(6.8);
    expect_ack(0, "ok", true, 450.0);
    TEST_ASSERT_EQUAL_STRING("Run", state());
    TEST_ASSERT_TRUE(run.m4.sent == 0 && run.op.target_mm == 450.0);
    TEST_ASSERT_TRUE(fabs(run.rig.plant.h_mm - 450.0) < 35.0);
    until(7.0);
    hil_run_command(&run, "stop", "");
    until(7.9);
    TEST_ASSERT_EQUAL_STRING("Idle", state());
    TEST_ASSERT_TRUE(hil_run_finish(&run));
}

/* ---- raw frames into the virtual board */
static vb_t b;

static void rx_height(uint32_t seq, uint32_t now)
{
    uint8_t p[CT_MAX_PAYLOAD], f[CT_MAX_FRAME];
    ct_height_t h = {.raw_mm = 520, .filt_mm = 520, .flags = CT_HFLAG_RAW_VALID | CT_HFLAG_FILT_VALID,
                     .frame_no = seq, .capture_us = now * 1000u, .fps_x10 = 600};
    vb_rx_usb(&b, f, ct_encode_frame(f, CT_HEIGHT, 2, seq, p, ct_pack_height(p, &h)), now);
}
static void rx_armed(uint32_t now)
{
    uint8_t p[CT_MAX_PAYLOAD], f[CT_MAX_FRAME];
    ct_fan_state_t s = {.state = M1_ARMED};
    vb_rx_m1(&b, f, ct_encode_frame(f, CT_FAN_STATE, 3, 1, p, ct_pack_fan_state(p, &s)), now);
}
static void rx_cmd(uint32_t id, const char *fields, uint32_t now)
{
    char d[256];
    int n = snprintf(d, sizeof d, "{\"type\":\"command\",\"src\":\"m5\",\"session\":1,\"t\":%lu,\"request_id\":%lu,%s}",
                     (unsigned long)now, (unsigned long)id, fields);
    vb_rx_udp(&b, d, (size_t)n, now);
}
static unsigned frames_of(uint8_t type, ct_frame_t *last)
{
    ct_decoder_t d;
    ct_frame_t f;
    unsigned n = 0;
    ct_decoder_init(&d);
    for (size_t i = 0; i < b.serial_len; i++)
        for (bool got = ct_decoder_feed(&d, b.serial[i], &f); got; got = ct_decoder_poll(&d, &f))
            if (f.type == type) n++, *last = f;
    return n;
}

void test_R3_10_game_out_with_a_bad_crc_is_ignored(void)
{
    const uint8_t p[CT_GAME_OUT_LEN] = {5, 1, CT_GAME_PHASE_PLAYING, 55, 0, 1000u & 0xFFu, 1000u >> 8};
    uint8_t f[CT_MAX_FRAME];
    vb_init(&b, 500.0f);
    rx_height(1, 1);
    rx_armed(2);
    rx_cmd(1, "\"cmd\":\"mode\",\"mode\":\"game\"", 3);
    rx_cmd(2, "\"cmd\":\"reset\"", 4);
    vb_tick(&b, 5);
    rx_cmd(3, "\"cmd\":\"start\"", 6);
    vb_tick(&b, 10);
    vb_clear_out(&b);
    size_t n = ct_encode_frame(f, CT_GAME_OUT, 9, 1, p, sizeof p);
    f[n - 1] ^= 1u;
    vb_rx_game(&b, f, n, 11);
    rx_height(2, 12);
    ct_frame_t last;
    ct_fan_cmd_t c;
    TEST_ASSERT_TRUE(frames_of(CT_FAN_CMD, &last) > 0 && ct_unpack_fan_cmd(last.payload, last.len, &c));
    TEST_ASSERT_EQUAL(0, c.bottom_rpm);
    f[n - 1] ^= 1u;
    vb_rx_game(&b, f, n, 13);
    rx_height(3, 30); /* the knob is applied with the next height */
    vb_tick(&b, 40);
    double score = 0.0;
    TEST_ASSERT_TRUE(frames_of(CT_FAN_CMD, &last) > 0 && ct_unpack_fan_cmd(last.payload, last.len, &c));
    TEST_ASSERT_TRUE(c.bottom_rpm > 0 && (c.flags & CT_FCMD_ENABLE));
    TEST_ASSERT_TRUE(hil_json_num(b.udp, b.udp_len, "game_score", &score) && score == 55.0);
}

void test_fan_config_sent_once_and_only_when_allowed(void)
{
    const ct_fan_config_t good = {1234, 567, 2500, 800}, bad = {1234, 567, 2500, 901};
    uint8_t p[CT_FAN_CONFIG_LEN], q[CT_FAN_CONFIG_LEN];
    ct_pack_fan_config(p, &good);
    ct_pack_fan_config(q, &bad);
    ct_frame_t f;
    vb_init(&b, 500.0f);
    vb_stage_fan_config(&b, p, sizeof p); /* in Fault: refused */
    rx_height(1, 1);
    rx_armed(2);
    rx_cmd(1, "\"cmd\":\"reset\"", 3);
    vb_tick(&b, 5);
    TEST_ASSERT_EQUAL(0, frames_of(CT_FAN_CONFIG, &f));
    vb_clear_out(&b);
    vb_stage_fan_config(&b, p, sizeof p);
    vb_tick(&b, 7);
    TEST_ASSERT_EQUAL(1, frames_of(CT_FAN_CONFIG, &f));
    TEST_ASSERT_EQUAL(sizeof p, f.len);
    TEST_ASSERT_EQUAL_MEMORY(p, f.payload, sizeof p);
    vb_clear_out(&b);
    vb_stage_fan_config(&b, p, sizeof p); /* the same again: not resent */
    vb_tick(&b, 15);
    vb_stage_fan_config(&b, q, sizeof q); /* over the power limit */
    vb_tick(&b, 25);
    TEST_ASSERT_EQUAL(0, frames_of(CT_FAN_CONFIG, &f));
}

/* ---- the M2 stand-in must not be better than what M2 itself has to deliver (m2_standin.h) */
void test_R3_13_m2_standin_smooths_less_than_m2_must(void)
{
    m2si_t f;
    hil_rng_t g;
    double sz = 0, sz2 = 0, sf = 0, sf2 = 0;
    unsigned n = 0;
    m2si_init(&f);
    hil_rng_seed(&g, 1);
    for (unsigned k = 0; k < 6000; k++) {
        double z = 500.0 + 5.0 * hil_rng_gauss(&g), x = m2si_update(&f, (float)z, k, 0.030f);
        if (k < 60) continue;
        z -= 500.0;
        x -= 500.0;
        sz += z, sz2 += z * z, sf += x, sf2 += x * x, n++;
    }
    double ratio = sqrt((sf2 / n - sf / n * sf / n) / (sz2 / n - sz / n * sz / n));
    TEST_ASSERT_TRUE(ratio > 0.5 && ratio < 0.8); /* R2.5: M2 must reach below 0.5 */
}

static double sine(double t) { return 500.0 + 150.0 * sin(2.0 * 3.14159265358979 * 0.5 * t); }

void test_R3_13_m2_standin_tracks_worse_than_m2_must(void)
{
    static double t[1200], x[1200];
    m2si_t f;
    hil_rng_t g;
    m2si_init(&f);
    hil_rng_seed(&g, 1);
    for (unsigned k = 0; k < 1200; k++) {
        t[k] = k / 60.0;
        x[k] = m2si_update(&f, (float)(sine(t[k] - 0.030) + 2.0 * hil_rng_gauss(&g)), k, 0.030f);
    }
    double best = INFINITY, rms = 0.0;
    int best_lag = 0;
    for (int lag = -60; lag <= 60; lag++) {
        double s = 0.0;
        for (unsigned k = 120; k < 1200; k++) s += pow(x[k] - sine(t[k] - lag / 1000.0), 2);
        if (lag == 0) rms = sqrt(s / 1080.0);
        if (s < best) best = s, best_lag = lag;
    }
    TEST_ASSERT_TRUE(rms > 5.0);                       /* R2.4: M2 must stay below 5 mm RMS */
    TEST_ASSERT_TRUE(best_lag > -15 && best_lag < 15); /* R2.10: the camera delay is compensated */
}

/* ---- options and the verdict */
static bool parses(int argc, const char *const *argv)
{
    static hil_args_t a;
    char err[256];
    return hil_args_parse(&a, argc, argv, err, sizeof err);
}
#define PARSES(...) parses((int)(sizeof((const char *const[]){__VA_ARGS__}) / sizeof(char *)), (const char *const[]){__VA_ARGS__})

void test_options_are_checked(void)
{
    TEST_ASSERT_TRUE(PARSES("--scenario", "step", "--step-from", "300"));
    TEST_ASSERT_FALSE(PARSES("--scenario", "nothing"));
    TEST_ASSERT_FALSE(PARSES("--target", "nan"));
    TEST_ASSERT_FALSE(PARSES("--target", "5000"));
    TEST_ASSERT_FALSE(PARSES("--drop", "abc"));
    TEST_ASSERT_FALSE(PARSES("--seed"));
    TEST_ASSERT_FALSE(PARSES("--bogus", "1"));
    TEST_ASSERT_FALSE(PARSES("--scenario", "targets", "--amp", "400", "--target", "300"));
    TEST_ASSERT_FALSE(PARSES("--scenario", "camera_loss", "--duration", "12"));
    TEST_ASSERT_FALSE(PARSES("--scenario", "estop", "--real-m1"));
}

/* --plant-params reads M4's model file; a file it does not understand is refused, not ignored */
static bool plant_file(const char *json, m3_plant_params_t *p, char *err, size_t cap)
{
    const char *path = "reports/generated/test_hil/plant.json";
    static hil_args_t a;
    host_mkdirs("reports/generated/test_hil");
    FILE *f = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(f);
    fputs(json, f);
    fclose(f);
    const char *const av[] = {"--plant-params", path};
    bool ok = hil_args_parse(&a, 2, av, err, cap);
    *p = a.plant;
    return ok;
}

void test_plant_params_reads_m4s_model_file(void)
{
    m3_plant_params_t p;
    char err[256];
    TEST_ASSERT_TRUE_MESSAGE(plant_file("{\n  \"model\": \"ultrasonik-plant\",\n  \"version\": 1,\n  \"coefficients\": {\n"
                                        "    \"hover_rpm\": 2840.4,\n    \"terminal_velocity_mm_s\": 1713.1,\n"
                                        "    \"tau_bottom_s\": 0.1198,\n    \"top_gain_rpm\": 522.9,\n"
                                        "    \"bottom_max_rpm\": 4300.0\n  },\n  \"fit\": {\"notes\": []}\n}\n",
                                        &p, err, sizeof err), err);
    TEST_ASSERT_FLOAT_WITHIN(0.5f, 2840.4f, m3_plant_hover_rpm(&p));
    TEST_ASSERT_FLOAT_WITHIN(0.001f, 1.7131f, p.k_air * 2840.4f);
    TEST_ASSERT_FLOAT_WITHIN(1e-5f, 0.1198f, p.tau_s);
    m3_plant_params_t demo;
    m3_plant_m4_demo_params(&demo); /* the ball in esp32_simball is this one */
    TEST_ASSERT_FLOAT_WITHIN(1e-7f, demo.k_air, p.k_air);
    TEST_ASSERT_FLOAT_WITHIN(1e-6f, demo.c_drag, p.c_drag);
    /* our own names still work, alone */
    TEST_ASSERT_TRUE_MESSAGE(plant_file("{\"k_air\": 0.003, \"tau_s\": 0.2}", &p, err, sizeof err), err);
    TEST_ASSERT_FLOAT_WITHIN(1e-6f, 0.003f, p.k_air);
}

void test_plant_params_refuses_what_it_cannot_use(void)
{
    static const char *const BAD[] = {
        "{}", "{\"hover\": 3000}",
        "{\"hover_rpm\": 3000}",                                    /* only a part of M4's model */
        "{\"hover_rpm\": 3000, \"terminal_velocity_mm_s\": 0, \"tau_bottom_s\": 0.1}",
        "{\"hover_rpm\": 3000, \"terminal_velocity_mm_s\": 1.7, \"tau_bottom_s\": 0.1}", /* m/s */
        "{\"hover_rpm\": 3000, \"terminal_velocity_mm_s\": 1700, \"tau_bottom_s\": 0.1, \"k_air\": 0.002}",
        "{\"k_air\": -1}"};
    m3_plant_params_t p;
    char err[256];
    for (unsigned i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
        TEST_ASSERT_FALSE_MESSAGE(plant_file(BAD[i], &p, err, sizeof err), BAD[i]);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(err, "plant.json"), err); /* says which file */
    }
    TEST_ASSERT_FALSE(PARSES("--plant-params", "reports/generated/test_hil/no_such_file.json"));
}

void test_a_run_that_cannot_fly_fails(void)
{
    BEGIN("--scenario", "hold", "--drop", "1", "--duration", "4", "--settle", "2", "--seed", "1");
    while (hil_run_step(&run)) {}
    TEST_ASSERT_FALSE(hil_run_finish(&run));
    TEST_ASSERT_FALSE(run.res.started);
}

int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_R3_2_person_flies_and_recovers_from_every_failure);
    RUN_TEST(test_R3_7_wave_then_hold_then_stop);
    RUN_TEST(test_R3_10_m5_alone_sets_the_height_and_stops);
    RUN_TEST(test_R3_10_game_out_with_a_bad_crc_is_ignored);
    RUN_TEST(test_fan_config_sent_once_and_only_when_allowed);
    RUN_TEST(test_R3_13_m2_standin_smooths_less_than_m2_must);
    RUN_TEST(test_R3_13_m2_standin_tracks_worse_than_m2_must);
    RUN_TEST(test_options_are_checked);
    RUN_TEST(test_plant_params_reads_m4s_model_file);
    RUN_TEST(test_plant_params_refuses_what_it_cannot_use);
    RUN_TEST(test_a_run_that_cannot_fly_fails);
    return UNITY_END();
}
