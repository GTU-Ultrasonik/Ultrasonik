/* Virtual game board; see vgame.h. */
#include "vgame.h"

#include <string.h>

void vgame_init(vgame_t *v, uint32_t seed, uint32_t session)
{
    memset(v, 0, sizeof *v);
    v->session = session;
    game_init(&v->game, NULL, seed, 0);
    uc_decoder_init(&v->dec);
}

void vgame_input(vgame_t *v, const uint8_t *bytes, size_t n)
{
    uc_frame_t f;
    for (size_t i = 0; i < n; i++) {
        int got = uc_decoder_feed(&v->dec, bytes[i], &f);
        while (got) {
            uc_game_in_t m;
            if (f.type == UC_GAME_IN && uc_unpack_game_in(f.payload, f.len, &m)) {
                /* an old or repeated frame is ignored and never refreshes the pause timer */
                if (uc_seq_accept(&v->track, f.session, f.seq) == UC_SEQ_OLD) v->old_in++;
                else {
                    v->in = m;
                    v->have_in = 1;
                }
            }
            got = uc_decoder_poll(&v->dec, &f);
        }
    }
}

size_t vgame_tick(vgame_t *v, uint32_t now, unsigned buttons, uint16_t knob_pm, uint8_t *out, size_t cap,
                  vgame_view *view)
{
    game_t *g = &v->game;
    size_t n = 0;
    if (v->have_in) {
        game_on_game_in(g, &v->in, now);
        v->have_in = 0;
    }
    game_buttons(g, (buttons & 1u) != 0, (buttons & 2u) != 0, now);
    game_set_knob(g, knob_pm);
    bool ev = game_tick(g, now);
    if (ev || !v->sent_once || now - v->last_out >= 33u) {
        uc_game_out_t o;
        uint8_t p[UC_GAME_OUT_LEN];
        game_make_out(g, &o);
        if (cap >= UC_MAX_FRAME) n = uc_encode_frame(out, UC_GAME_OUT, v->session, v->seq++, p, uc_pack_game_out(p, &o));
        v->last_out = now;
        v->sent_once = 1;
    }
    if (view) {
        game_render(g, now, view->leds);
        view->buzzer = game_buzzer_on(g, now);
        view->presses = g->a.presses + g->b.presses;
    }
    return n;
}
