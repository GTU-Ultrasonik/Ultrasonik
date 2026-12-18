// Colours of the LED strips as the game board lights them, for the window and the browser twin.
#pragma once

namespace m4 {

constexpr unsigned DIM_LED = 0x3a414b;  // a strip that marks nothing at the moment

// phase: the contract's game_phase (0 waiting, 1 countdown, 2 playing, 3 paused, 4 over);
// -1 without a game
inline unsigned led_colour(int phase, long long zone, bool in_zone, int strip) {
    if (phase < 0)
        return 0x1a1f26;
    if (phase == 1)
        return 0xff7a00;
    if (phase == 4)
        return 0xff2a2a;
    if (phase == 2 && (strip == zone || strip == zone + 1))
        return in_zone ? 0x2f6bff : 0x00d04a;
    return DIM_LED;
}

}  // namespace m4
