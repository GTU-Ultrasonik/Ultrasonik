/*
 * Bottom-blower speed loop: PI with feed-forward from the speed curve and anti-windup.
 *
 *   power = ff(set-point) + kp * e + I,      e = set-point - measured  (rpm)
 *   I    += ki * e * dt   only near the set-point (|e| < i_band) and while the output is
 *                          not saturated in that direction (anti-windup)
 *
 * The feed-forward is the measured speed curve (power that gives each speed),
 * a piecewise-linear table that the characterization dataset replaces. With
 * kp = ki = 0 the blower runs on the curve alone (open loop).
 */
#ifndef M1_PI_H
#define M1_PI_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define M1_CURVE_POINTS 9u

typedef struct {
    float rpm[M1_CURVE_POINTS];   /* increasing */
    float pm[M1_CURVE_POINTS];    /* power that holds that speed */
} m1_curve_t;

typedef struct {
    float kp, ki;
    float integ;
    float i_band_rpm;     /* integrate only this close to the set-point: no wind-up during big steps */
    float out_min, out_max;
    m1_curve_t curve;
} m1_pi_t;

void m1_curve_default(m1_curve_t *c);
float m1_curve_power(const m1_curve_t *c, float rpm);

void m1_pi_init(m1_pi_t *p, float kp, float ki);
void m1_pi_reset(m1_pi_t *p);
/* One update; returns the wanted power (per mille), clamped to [out_min, out_max]. */
float m1_pi_step(m1_pi_t *p, float sp_rpm, float meas_rpm, float dt_s);

#ifdef __cplusplus
}
#endif
#endif
