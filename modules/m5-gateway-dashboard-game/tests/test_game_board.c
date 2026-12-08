/*
 * Zone game over its serial frames, against the control-board side: the real game logic in
 * the virtual game board (R5.10, R5.11, R5.12 at the frame level, and a full game). Every
 * game_in and game_out goes through the contract's encoder and decoder.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "uc_results.h"
#include "ultrasonik_contract.h"
#include "vgame.h"

#define RANGE_LO 100
#define RANGE_HI 700

typedef struct {
    uint32_t session, seq;
    uint8_t enabled;
} cboard;

static size_t game_in(cboard *cb, uint8_t *out, int ball)
{
    uc_game_in_t m = {(int16_t)ball, RANGE_LO, RANGE_HI, cb->enabled, 3};
    uint8_t p[UC_GAME_IN_LEN];
    return uc_encode_frame(out, UC_GAME_IN, cb->session, cb->seq++, p, uc_pack_game_in(p, &m));
}

static void send_in(vgame_t *b, cboard *cb, int ball)
{
    uint8_t f[UC_MAX_FRAME];
    vgame_input(b, f, game_in(cb, f, ball));
}

typedef struct {
    uc_decoder_t dec;
    uc_seq_track_t track;
    long old;
} reader;

/* one board tick; returns the number of game_out frames decoded into outs[] (with seq) */
typedef struct {
    uc_game_out_t o;
    uint32_t seq;
} out_t;

static int step(vgame_t *b, reader *r, uint32_t t, unsigned buttons, uint16_t knob, out_t *outs, vgame_view *view)
{
    uint8_t bytes[UC_MAX_FRAME];
    size_t n = vgame_tick(b, t, buttons, knob, bytes, sizeof bytes, view);
    int k = 0;
    uc_frame_t f;
    for (size_t i = 0; i < n; i++) {
        if (!uc_decoder_feed(&r->dec, bytes[i], &f)) continue;
        if (f.type != UC_GAME_OUT) continue;
        if (uc_seq_accept(&r->track, f.session, f.seq) == UC_SEQ_OLD) {
            r->old++;
            continue;
        }
        if (uc_unpack_game_out(f.payload, f.len, &outs[k].o)) outs[k++].seq = f.seq;
    }
    return k;
}

static double zone_centre(int z) { return RANGE_LO + (RANGE_HI - RANGE_LO) / 6.0 * (z + 0.5); }

/* game_in every 33 ms, one button press, then the 3 s countdown */
static uint32_t start_playing(vgame_t *b, reader *r, cboard *cb, int ball, uc_game_out_t *last)
{
    uint32_t t = 0;
    out_t o[4];
    for (; t < 3600; t++) {
        if (t % 33 == 0) send_in(b, cb, ball);
        int n = step(b, r, t, t >= 200 && t < 240, 500, o, NULL);
        if (n) *last = o[n - 1].o;
    }
    return t;
}

static void t_full_game(void)
{
    static vgame_t b;
    vgame_init(&b, 11, 0x6A6E);
    reader r;
    memset(&r, 0, sizeof r);
    uc_decoder_init(&r.dec);
    cboard cb = {0x1234, 0, 1};
    double blower = 0, h = 20, v = 0, last_h = -1;
    int zone = 0, knob_out = 0, seen = 0, score = 0;
    long playing_from = -1, playing_to = -1;
    int knob_outside = 0, seq_ok = 1;
    uint32_t last_seq = 0;
    for (uint32_t t = 0; t < 70000; t++) {
        if (t % 33 == 0) send_in(&b, &cb, (int)floor(h + 0.5));
        double vel = last_h < 0 ? 0 : (h - last_h) / 0.001;
        last_h = h;
        double kk = 500 + 0.6 * (zone_centre(zone) - h) - 0.35 * vel;
        int knob = (int)(kk < 0 ? 0 : kk > 1000 ? 1000 : kk);
        out_t o[4];
        int n = step(&b, &r, t, t >= 200 && t < 240, (uint16_t)knob, o, NULL);
        for (int k = 0; k < n; k++) {
            if (seen && o[k].seq <= last_seq) seq_ok = 0;
            last_seq = o[k].seq;
            seen |= 1 << o[k].o.phase;
            zone = o[k].o.zone;
            knob_out = o[k].o.knob_pm;
            score = o[k].o.score;
            if (o[k].o.phase != UC_GAME_PLAYING && o[k].o.knob_pm) knob_outside++;
            if (o[k].o.phase == UC_GAME_PLAYING && playing_from < 0) playing_from = t;
            if (o[k].o.phase == UC_GAME_OVER && playing_to < 0) playing_to = t;
        }
        /* M3 + blower + ball: the blower follows the knob in game_out */
        blower += (knob_out - blower) * (0.001 / 0.15);
        double q = blower / 500.0;
        v += (9810.0 * (q * q - 1.0) * 0.08 - 3.0 * v) * 0.001;
        h += v * 0.001;
        if (h <= 20) { h = 20; if (v < 0) v = 0; }
        if (h >= 950) { h = 950; if (v > 0) v = 0; }
        if (playing_to >= 0) break;
    }
    long length = playing_from >= 0 && playing_to >= 0 ? playing_to - playing_from : -1;
    int all = (seen & 0x17) == 0x17; /* waiting, countdown, playing, over */
    int pass = all && score > 0 && length >= 60000 && length <= 60050 && seq_ok && r.old == 0 && !knob_outside;
    char value[96];
    snprintf(value, sizeof value, "score %d in %.2f s of play", score, length / 1000.0);
    res_record("R5.11", "full_game_against_control_board", "one full zone game against the control-board side",
               value, pass,
               "waiting -> countdown -> playing -> over; the knob drives a simulated blower and ball; knob 0 outside playing");
}

static void t_R5_11(void)
{
    static vgame_t b;
    vgame_init(&b, 3, 0x6A6E);
    reader r;
    memset(&r, 0, sizeof r);
    uc_decoder_init(&r.dec);
    cboard cb = {0x55, 0, 1};
    uc_game_out_t last;
    uint32_t t = start_playing(&b, &r, &cb, 20, &last);
    int zone = last.zone, other = (zone + 2) % 6, false_reports = 0;
    out_t o[4];
    while (t % 33) step(&b, &r, t++, 0, 500, o, NULL);
    for (int i = 0; i < 30; i++) { /* 1 s in another zone */
        send_in(&b, &cb, (int)zone_centre(other));
        for (int k = 0; k < 33; k++) {
            int n = step(&b, &r, t + (uint32_t)k, 0, 500, o, NULL);
            for (int q = 0; q < n; q++) false_reports += o[q].o.in_zone;
        }
        t += 33;
    }
    uint32_t sent_at = t;
    send_in(&b, &cb, (int)zone_centre(zone));
    long reported = -1;
    while (t < sent_at + 200 && reported < 0) {
        int n = step(&b, &r, t, 0, 500, o, NULL);
        for (int q = 0; q < n; q++)
            if (o[q].o.in_zone) reported = t;
        t++;
    }
    long delay = reported < 0 ? -1 : reported - (long)sent_at;
    char value[96];
    snprintf(value, sizeof value, "%ld ms; %d false reports from another zone", delay, false_reports);
    res_record("R5.11", "in_zone_reported_within_50ms", "in the zone only inside the target zone; game_out within 50 ms (frames)",
               value, delay >= 0 && delay <= 50 && false_reports == 0, "virtual game board");
}

static void t_R5_12(void)
{
    static vgame_t b;
    vgame_init(&b, 5, 0x6A6E);
    reader r;
    memset(&r, 0, sizeof r);
    uc_decoder_init(&r.dec);
    cboard cb = {0x66, 0, 1};
    uc_game_out_t last;
    uint32_t t = start_playing(&b, &r, &cb, 450, &last);
    /* the last new game_in, then only repeats of it (old sequence number): they must not keep it alive */
    uint8_t old[UC_MAX_FRAME];
    size_t old_n = game_in(&cb, old, 450);
    vgame_input(&b, old, old_n);
    out_t o[4];
    step(&b, &r, t, 0, 500, o, NULL);
    uint32_t stop_at = t++;
    long paused_at = -1;
    int knob_paused = 0;
    for (; t < stop_at + 600; t++) {
        if (t % 33 == 0) vgame_input(&b, old, old_n);
        int n = step(&b, &r, t, 0, 500, o, NULL);
        for (int q = 0; q < n; q++)
            if (o[q].o.phase == UC_GAME_PAUSED) {
                knob_paused += o[q].o.knob_pm != 0;
                if (paused_at < 0) paused_at = t;
            }
    }
    uc_game_out_t end = last;
    for (int i = 0; i < 200; i++, t++) {
        if (t % 33 == 0) send_in(&b, &cb, 450);
        int n = step(&b, &r, t, 0, 500, o, NULL);
        if (n) end = o[n - 1].o;
    }
    long delay = paused_at < 0 ? -1 : paused_at - (long)stop_at;
    int resumed = end.phase == UC_GAME_PLAYING;
    char value[96];
    snprintf(value, sizeof value, "paused after %ld ms, resumed %s", delay, resumed ? "yes" : "no");
    res_record("R5.12", "pause_without_game_in_and_resume", "paused within 200 ms after game_in stops; resumes", value,
               delay >= 0 && delay <= 200 && resumed && !knob_paused,
               "measured from the last new game_in; repeats of it (old sequence number) were ignored; knob 0 while paused");
}

static void t_R5_10(void)
{
    static vgame_t b;
    vgame_init(&b, 1, 0x6A6E);
    reader r;
    memset(&r, 0, sizeof r);
    uc_decoder_init(&r.dec);
    cboard cb = {0x77, 0, 0};
    static uint32_t a_[200], b_[200];
    static unsigned bit_[200];
    uint32_t t = 50;
    for (int i = 0; i < 200; i++) {
        uint32_t hold = i % 2 ? 45 : 300, gap = i % 2 ? 45 : 250;
        a_[i] = t;
        b_[i] = t + hold;
        bit_[i] = (i % 4) < 2 ? 1 : 2;
        t += hold + gap;
    }
    uint32_t end = t + 100;
    vgame_view view;
    out_t o[4];
    uint32_t presses = 0;
    int idx = 0;
    for (uint32_t now = 0; now < end; now++) {
        if (now % 33 == 0) send_in(&b, &cb, 20);
        while (idx < 200 && now >= b_[idx]) idx++;
        unsigned buttons = 0;
        if (idx < 200 && now >= a_[idx] && now < b_[idx]) {
            /* bounce: chatter for the first and last 6 ms of each press */
            if (now - a_[idx] < 6 || b_[idx] - now <= 6) buttons = (now % 2) == 0 ? bit_[idx] : 0;
            else buttons = bit_[idx];
        }
        step(&b, &r, now, buttons, 0, o, &view);
        presses = view.presses;
    }
    char value[64];
    snprintf(value, sizeof value, "%u counted", presses);
    res_record("R5.10", "press_script_200_presses", "200 presses quick and slow -> each counted once (frames)", value,
               presses == 200, "press script on the virtual board, both buttons, 6 ms bounce at both edges");
}

int main(void)
{
    t_full_game();
    t_R5_11();
    t_R5_12();
    t_R5_10();
    printf("game board tests: %d failed\n", res_failures);
    return res_failures ? 1 : 0;
}
