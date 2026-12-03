/*
 * Bottom-blower speed from the speed signal (Section 4.3).
 *
 * Input capture gives the time of every pulse. The speed is the time between
 * pulses, averaged over the last two pulse periods. At low speed the time since
 * the last pulse is used when it is longer than the last period (the blower is
 * slowing down and no pulse has come yet), and no pulse for 200 ms means 0 rpm.
 * Times are microseconds on a free-running 32-bit counter (wraps after 71 min).
 */
#ifndef M1_SPEED_H
#define M1_SPEED_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t t[3];          /* last three pulse times, t[0] newest */
    uint8_t n;              /* pulses seen (saturates at 3) */
    uint8_t ppr;            /* pulses per revolution */
    uint32_t pulses;        /* total, for diagnostics */
} m1_speed_t;

void m1_speed_init(m1_speed_t *s, uint8_t pulses_per_rev);
void m1_speed_reset(m1_speed_t *s);
/* One pulse at t_us; returns the new speed in rpm (0 until two pulses are known). */
float m1_speed_on_pulse(m1_speed_t *s, uint32_t t_us);
/* Speed from the last measured pulse periods only (what the speed loop uses). */
float m1_speed_last(const m1_speed_t *s);
/* Last measured pulse period (mean of the last two), us; 0 until two pulses are known. */
float m1_speed_period_us(const m1_speed_t *s);
/* Speed at now_us, including the time-since-last-pulse rule and the 200 ms zero rule (reported). */
float m1_speed_now(const m1_speed_t *s, uint32_t now_us);
bool m1_speed_seen_pulse(const m1_speed_t *s);
uint32_t m1_speed_since_pulse_us(const m1_speed_t *s, uint32_t now_us);

#ifdef __cplusplus
}
#endif
#endif
