/*
 * Elapsed time between two local monotonic ms timestamps.
 *
 * On the board, heights and fan_state come from two rx tasks into one queue; each
 * takes its receive time just before posting, so the control task can process a
 * message whose time is a few ms AFTER the "now" of the next one. A plain
 * (uint32_t)(now - then) then wraps to about 4e9 ms, which looks like an expired
 * timeout and puts the board in Fault. Found on the first real-board HIL run;
 * the single-threaded simulations never reorder.
 *
 * m3_elapsed_ms() treats "then" slightly in the future as 0 ms, and still handles
 * the 32-bit wrap of the clock (49.7 days).
 */
#ifndef M3_TIME_H
#define M3_TIME_H

#include <stdint.h>

static inline uint32_t m3_elapsed_ms(uint32_t now, uint32_t then)
{
    int32_t d = (int32_t)(now - then);
    return d > 0 ? (uint32_t)d : 0u;
}

#endif
