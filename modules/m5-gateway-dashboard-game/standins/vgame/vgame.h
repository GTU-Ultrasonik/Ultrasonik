/*
 * Virtual game board: the real zone-game logic (src/game/core) driven in-process, so the
 * control-board program and the tests play a full game without the board. Lock-step and
 * deterministic: time comes from the caller.
 *
 * Input:  contract frames (game_in, 0x20), exactly the bytes M3 would send on the UART.
 * Output: contract frames (game_out, 0x21), sent on events and every 33 ms, exactly the
 *         bytes the board would send; plus the picture of the strips, the buzzer and the
 *         button count, which a real board shows on its LEDs.
 * A game_in is applied at the next tick, with that tick's time.
 */
#ifndef VGAME_H
#define VGAME_H

#include <stddef.h>
#include <stdint.h>

#include "game_core.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    game_t game;
    uc_decoder_t dec;
    uc_seq_track_t track;
    uc_game_in_t in;
    int have_in;
    uint32_t session, seq;
    uint32_t last_out;
    int sent_once;
    long old_in; /* game_in frames ignored as old or repeated */
} vgame_t;

typedef struct {
    int buzzer;
    uint8_t leds[GAME_STRIPS][GAME_STRIP_LEDS]; /* GAME_PX_*, strip 0 lowest */
    uint32_t presses;
} vgame_view;

void vgame_init(vgame_t *v, uint32_t seed, uint32_t session);
void vgame_input(vgame_t *v, const uint8_t *bytes, size_t n);
/* Advances the board to now; game_out frames are written to out (returns their bytes). */
size_t vgame_tick(vgame_t *v, uint32_t now, unsigned buttons, uint16_t knob_pm, uint8_t *out, size_t cap,
                  vgame_view *view);

#ifdef __cplusplus
}
#endif
#endif
