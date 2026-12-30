// Colours that the window and the web twin share.
#pragma once

namespace m4 {

// A black and white photograph; only what is wanted, what is computed, what a hand shows and what
// is wrong has a colour. The hand's is violet, as in the window of M2.
constexpr unsigned CHALK = 0xf3f2ef, GREY = 0x9c9b98, ORANGE_BALL = 0xff9326, SKY = 0x7fc4ff,
                   LILAC = 0xc79bff, ALARM = 0xff6157;

constexpr unsigned UNLIT_LED = 0x8c8a80;  // the pale cover of an LED
constexpr unsigned DIM_LED = 0x3a414b;    // a strip that marks nothing at the moment

// The LED strips as the game board lights them.
// phase: the contract's game_phase (0 waiting, 1 countdown, 2 playing, 3 paused, 4 over);
// -1 without a game
inline unsigned led_colour(int phase, long long zone, bool in_zone, int strip) {
    if (phase < 0)
        return UNLIT_LED;
    if (phase == 1)
        return 0xff7a00;
    if (phase == 4)
        return 0xff2a2a;
    if (phase == 2 && (strip == zone || strip == zone + 1))
        return in_zone ? 0x2f6bff : 0x00d04a;
    return DIM_LED;
}

}  // namespace m4
