/*
 * Virtual game board: the real zone-game logic (src/game/core) behind stdin/stdout, so the
 * control-board script can play a full game without the board. Lock-step and
 * deterministic: time comes from the script.
 *
 * stdin : contract frames game_in (0x20), plus the stand-in-only frame
 *         TICK (0xF0): now_ms u32, buttons u8 (bit0 a, bit1 b), knob_pm u16
 * stdout: contract frames game_out (0x21), sent on events and every 33 ms, plus
 *         TICK_DONE (0xF1): now_ms u32, buzzer u8, LEDs 56 bytes (strip-major, strip 0 lowest),
 *                           presses u16 (buttons counted since start; for the press-robot test)
 * The two 0xF* types exist only between this program and its script, never on the rig.
 * A game_in is applied at the next TICK, with that tick's time.
 *
 * Build: gcc -O2 -std=c99 -I../../src/game/core -I../../../../shared/contract/cpp
 *        vgame.c ../../src/game/core/game_core.c -o vgame
 */
#include <stdio.h>
#include <stdlib.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include "game_core.h"

#define VG_TICK 0xF0u
#define VG_TICK_DONE 0xF1u
#define VG_TICK_LEN 7u

typedef struct {
    game_t game;
    uc_seq_track_t track;
    uc_game_in_t in;
    bool have_in;
    uint32_t session, seq;
    uint32_t last_out;
    bool sent_once;
} vgame_t;

static void put_frame(vgame_t *v, uint8_t type, const uint8_t *payload, uint8_t len)
{
    uint8_t buf[UC_MAX_FRAME];
    size_t n = uc_encode_frame(buf, type, v->session, v->seq++, payload, len);
    fwrite(buf, 1, n, stdout);
}

static void on_game_in(vgame_t *v, const uc_frame_t *f)
{
    uc_game_in_t m;
    if (!uc_unpack_game_in(f->payload, f->len, &m)) return;
    /* an old or repeated frame is ignored and never refreshes the pause timer */
    if (uc_seq_accept(&v->track, f->session, f->seq) == UC_SEQ_OLD) return;
    v->in = m;
    v->have_in = true;
}

static void on_tick(vgame_t *v, const uc_frame_t *f)
{
    uint32_t now = uc_get32(f->payload);
    uint8_t buttons = f->payload[4];
    uint16_t knob = uc_get16(&f->payload[5]);
    game_t *g = &v->game;
    if (v->have_in) {
        game_on_game_in(g, &v->in, now);
        v->have_in = false;
    }
    game_buttons(g, (buttons & 1u) != 0, (buttons & 2u) != 0, now);
    game_set_knob(g, knob);
    bool ev = game_tick(g, now);
    if (ev || !v->sent_once || now - v->last_out >= 33u) {
        uc_game_out_t o;
        uint8_t p[UC_GAME_OUT_LEN];
        game_make_out(g, &o);
        put_frame(v, UC_GAME_OUT, p, uc_pack_game_out(p, &o));
        v->last_out = now;
        v->sent_once = true;
    }
    uint8_t px[GAME_STRIPS][GAME_STRIP_LEDS];
    game_render(g, now, px);
    uint8_t d[5 + GAME_STRIPS * GAME_STRIP_LEDS + 2];
    uc_put32(d, now);
    d[4] = game_buzzer_on(g, now) ? 1u : 0u;
    for (unsigned s = 0; s < GAME_STRIPS; s++)
        for (unsigned l = 0; l < GAME_STRIP_LEDS; l++) d[5 + s * GAME_STRIP_LEDS + l] = px[s][l];
    uc_put16(&d[5 + GAME_STRIPS * GAME_STRIP_LEDS], (uint16_t)(g->a.presses + g->b.presses));
    put_frame(v, VG_TICK_DONE, d, (uint8_t)sizeof d);
    fflush(stdout);
}

int main(int argc, char **argv)
{
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    static vgame_t v;
    uint32_t seed = argc > 1 ? (uint32_t)strtoul(argv[1], NULL, 10) : 396u;
    v.session = argc > 2 ? (uint32_t)strtoul(argv[2], NULL, 10) : 0x6A6Eu;
    game_init(&v.game, NULL, seed, 0);
    uc_decoder_t dec;
    uc_decoder_init(&dec);
    uc_frame_t f;
    int c;
    while ((c = getchar()) != EOF) {
        bool got = uc_decoder_feed(&dec, (uint8_t)c, &f);
        while (got) {
            if (f.type == UC_GAME_IN) on_game_in(&v, &f);
            else if (f.type == VG_TICK && f.len == VG_TICK_LEN) on_tick(&v, &f);
            got = uc_decoder_poll(&dec, &f);
        }
    }
    return 0;
}
