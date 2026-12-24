/*
 * Plays the control board (M3) for the game board in the zone game (contract 1.1.0).
 *
 * It sends game_in at 30 Hz with the height of a simulated ball and reads game_out. The
 * player's knob value in game_out drives a simulated blower, and the blower moves the ball,
 * the way M3 and the rig would. So turning the real potentiometer on a real game board moves
 * the simulated ball and the game on the LED strips is played for real.
 *
 *   board_script --virtual --auto --ascii       the real game logic in-process, automatic player
 *   board_script --port COM5                     the game board on a serial port (CP2102 on GPIO16/17)
 *   options: --seconds S  --seed N  --knob PM (virtual, fixed knob)  --csv FILE (every game_out)
 *
 * The virtual run is lock-step on a 1 ms clock and finishes a 60 s game in a fraction of a
 * second of CPU time.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ev.h"
#include "serial.h"
#include "ultrasonik_contract.h"
#include "vgame.h"

#define RANGE_LO 100 /* usable range sent in game_in: strips every 100 mm */
#define RANGE_HI 700
static const char *const PHASES[] = {"waiting", "countdown", "playing", "paused", "over"};

/* M3 + blower + ball, as simple as possible: the blower follows the knob with a lag, the ball
 * is pushed up by the blower against its weight and its own drag. knob 500 holds it still. */
typedef struct {
    double blower, h, v;
} fake_rig;
#define HOVER_PM 500.0

static void rig_step(fake_rig *r, double dt, int knob_pm)
{
    r->blower += (knob_pm - r->blower) * (dt / 0.15 < 1.0 ? dt / 0.15 : 1.0);
    double q = r->blower / HOVER_PM;
    double push = 9810.0 * (q * q - 1.0) * 0.08;
    r->v += (push - 3.0 * r->v) * dt;
    r->h += r->v * dt;
    if (r->h <= 20.0) {
        r->h = 20.0;
        if (r->v < 0) r->v = 0;
    }
    if (r->h >= 950.0) {
        r->h = 950.0;
        if (r->v > 0) r->v = 0;
    }
}

/* M3's side of the link: session, sequence numbers */
typedef struct {
    uint32_t session, seq;
} control_board;

static size_t game_in(control_board *cb, uint8_t *out, int ball_mm)
{
    uc_game_in_t m = {(int16_t)ball_mm, RANGE_LO, RANGE_HI, 1, 3};
    uint8_t p[UC_GAME_IN_LEN];
    return uc_encode_frame(out, UC_GAME_IN, cb->session, cb->seq++, p, uc_pack_game_in(p, &m));
}

static double zone_centre(int z) { return RANGE_LO + (RANGE_HI - RANGE_LO) / 6.0 * (z + 0.5); }

/* turns the knob like a careful player: towards the centre of the target zone */
static int auto_knob(double h, double *last_h, int zone, double dt)
{
    double v = *last_h < 0 ? 0.0 : (h - *last_h) / dt;
    *last_h = h;
    double k = HOVER_PM + 0.6 * (zone_centre(zone) - h) - 0.35 * v;
    return (int)(k < 0 ? 0 : k > 1000 ? 1000 : k);
}

static void ascii_strips(const vgame_view *vw, double h, int zone)
{
    static const char SYM[] = ".#@:+x";
    for (int s = (int)GAME_STRIPS - 1; s >= 0; s--) {
        char leds[GAME_STRIP_LEDS + 1];
        for (unsigned l = 0; l < GAME_STRIP_LEDS; l++) leds[l] = SYM[vw->leds[s][l] % 6];
        leds[GAME_STRIP_LEDS] = '\0';
        printf("%d %s  %4.0f mm\n", s + 1, leds, RANGE_LO + (RANGE_HI - RANGE_LO) / 6.0 * s);
        if (s > 0) {
            double lo = RANGE_LO + (RANGE_HI - RANGE_LO) / 6.0 * (s - 1);
            int ball = lo <= h && h < lo + (RANGE_HI - RANGE_LO) / 6.0;
            printf("  %8s  %-7s%s\n", "", ball ? "o ball" : "", s - 1 == zone ? "<- target" : "");
        }
    }
}

typedef struct {
    int zone, in_zone, phase, score, knob;
} game_state;

static int run_virtual(double seconds, unsigned seed, int autoplay, int knob_fixed, int ascii, const char *csv)
{
    static vgame_t board;
    vgame_init(&board, seed, 0x6A6Eu);
    control_board cb = {ev_random32(), 0};
    fake_rig rig = {0, 20.0, 0};
    double last_h = -1;
    game_state st = {0, 0, 0, 0, 0};
    uc_decoder_t dec;
    uc_decoder_init(&dec);
    uc_seq_track_t track;
    memset(&track, 0, sizeof track);
    FILE *out = csv ? fopen(csv, "w") : NULL;
    if (out) fprintf(out, "t_ms,seq,zone,in_zone,phase,score,knob_pm,ball_mm\n");
    uint32_t t = 0;
    vgame_view view;
    for (; t <= (uint32_t)(seconds * 1000); t++) {
        if (t % 33 == 0) {
            uint8_t f[UC_MAX_FRAME];
            vgame_input(&board, f, game_in(&cb, f, (int)floor(rig.h + 0.5)));
        }
        unsigned buttons = t >= 200 && t < 240 ? 1u : 0u; /* one press: start the game */
        int knob = autoplay ? auto_knob(rig.h, &last_h, st.zone, 0.001) : knob_fixed;
        uint8_t outb[UC_MAX_FRAME];
        size_t n = vgame_tick(&board, t, buttons, (uint16_t)knob, outb, sizeof outb, &view);
        uc_frame_t fr;
        for (size_t i = 0; i < n; i++) {
            if (!uc_decoder_feed(&dec, outb[i], &fr)) continue;
            uc_game_out_t o;
            if (fr.type != UC_GAME_OUT || !uc_unpack_game_out(fr.payload, fr.len, &o)) continue;
            if (uc_seq_accept(&track, fr.session, fr.seq) == UC_SEQ_OLD) continue;
            st.zone = o.zone;
            st.in_zone = o.in_zone;
            st.phase = o.phase;
            st.score = o.score;
            st.knob = o.knob_pm;
            if (out)
                fprintf(out, "%u,%u,%d,%d,%s,%d,%d,%d\n", t, fr.seq, st.zone, st.in_zone, PHASES[st.phase % 5],
                        st.score, st.knob, (int)floor(rig.h + 0.5));
        }
        rig_step(&rig, 0.001, st.knob); /* M3 drives the blower from game_out's knob (0 outside playing) */
        if (ascii && t % 1000 == 0) {
            printf("\n t=%5.1f s  phase=%-9s score=%3d zone=%d in_zone=%s knob=%4d ball=%5.0f mm%s\n", t / 1000.0,
                   PHASES[st.phase % 5], st.score, st.zone + 1, st.in_zone ? "yes" : "no ", st.knob, rig.h,
                   view.buzzer ? "  BEEP" : "");
            ascii_strips(&view, rig.h, st.zone);
        }
        if (st.phase == UC_GAME_OVER && t > 2000) break;
    }
    if (out) fclose(out);
    printf("game finished: phase=%s score=%d at %.1f s\n", PHASES[st.phase % 5], st.score, t / 1000.0);
    return 0;
}

static int run_serial(const char *port, double seconds)
{
    serial_port sp;
    if (serial_open(&sp, port, 115200) != 0) {
        fprintf(stderr, "cannot open %s\n", port);
        return 1;
    }
    control_board cb = {ev_random32(), 0};
    fake_rig rig = {0, 20.0, 0};
    uc_decoder_t dec;
    uc_decoder_init(&dec);
    uc_seq_track_t track;
    memset(&track, 0, sizeof track);
    game_state st = {0, 0, 0, 0, 0};
    double t0 = ev_now_ms(), next_in = t0, last = t0, last_print = 0;
    while (ev_now_ms() - t0 < seconds * 1000.0 && !ev_stop_requested()) {
        double now = ev_now_ms();
        if (now >= next_in) {
            next_in += 1000.0 / 30.0;
            uint8_t f[UC_MAX_FRAME];
            serial_write(&sp, f, game_in(&cb, f, (int)floor(rig.h + 0.5)));
        }
        uint8_t buf[512];
        long n = serial_read(&sp, buf, sizeof buf);
        uc_frame_t fr;
        for (long i = 0; i < n; i++) {
            if (!uc_decoder_feed(&dec, buf[i], &fr)) continue;
            uc_game_out_t o;
            if (fr.type != UC_GAME_OUT || !uc_unpack_game_out(fr.payload, fr.len, &o)) continue;
            if (uc_seq_accept(&track, fr.session, fr.seq) == UC_SEQ_OLD) continue;
            if (o.phase != st.phase || o.zone != st.zone || o.score != st.score)
                printf("%7.2f s  phase=%s zone=%d score=%d\n", (now - t0) / 1000.0, PHASES[o.phase % 5], o.zone + 1,
                       o.score);
            st.zone = o.zone;
            st.in_zone = o.in_zone;
            st.phase = o.phase;
            st.score = o.score;
            st.knob = o.knob_pm;
        }
        rig_step(&rig, (now - last) / 1000.0, st.knob);
        last = now;
        if (now - last_print > 500.0) {
            last_print = now;
            printf("%10s knob=%4d  ball=%5.0f mm  in_zone=%s\n", "", st.knob, rig.h, st.in_zone ? "yes" : "no");
            fflush(stdout);
        }
        ev_sleep_ms(2);
    }
    printf("crc errors: %lu\n", (unsigned long)dec.crc_errors);
    serial_close(&sp);
    return 0;
}

int main(int argc, char **argv)
{
    double seconds = 70;
    unsigned seed = 396;
    int autoplay = 0, knob = 500, ascii = 0, virt = 0;
    const char *csv = NULL, *port = NULL;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        int has = i + 1 < argc;
        if (!strcmp(a, "--virtual")) virt = 1;
        else if (!strcmp(a, "--port") && has) port = argv[++i];
        else if (!strcmp(a, "--seconds") && has) seconds = atof(argv[++i]);
        else if (!strcmp(a, "--seed") && has) seed = (unsigned)atoi(argv[++i]);
        else if (!strcmp(a, "--auto")) autoplay = 1;
        else if (!strcmp(a, "--knob") && has) knob = atoi(argv[++i]);
        else if (!strcmp(a, "--ascii")) ascii = 1;
        else if (!strcmp(a, "--csv") && has) csv = argv[++i];
        else {
            printf("usage: board_script --virtual [--auto] [--ascii] [--knob PM] [--seed N] [--seconds S] [--csv FILE]\n"
                   "       board_script --port COM5|/dev/ttyUSB0 [--seconds S]\n");
            return 2;
        }
    }
    ev_platform_init();
    int r = port ? run_serial(port, seconds) : run_virtual(seconds, seed, autoplay, knob, ascii, csv);
    (void)virt;
    ev_platform_shutdown();
    return r;
}
