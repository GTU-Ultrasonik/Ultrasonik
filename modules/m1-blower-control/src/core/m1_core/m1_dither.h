/*
 * The ESC reads its pulse only in steps of about 3.3 us (found in the flights of 29 December 2026), but the ball needs
 * steps of about 0.1 us. The pulse is moved up and down by one step in a fixed order, so the ESC changes between two
 * neighbouring steps and the motor feels their average. It works wherever the edges of the steps are.
 */
#ifndef M1_DITHER_H
#define M1_DITHER_H

#include <stdint.h>

#define M1_ESC_STEP_US 3.28f

/* pulse: number of the ESC pulse. The order spreads the high and low values, so no slow swing remains. */
static inline float m1_dither_us(uint32_t pulse)
{
    static const float ORDER[8] = {0, 4, 2, 6, 1, 5, 3, 7};
    return ((ORDER[pulse & 7u] - 3.5f) / 8.0f) * M1_ESC_STEP_US;
}

#endif
