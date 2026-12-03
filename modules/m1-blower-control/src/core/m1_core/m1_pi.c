#include "m1_pi.h"

#include <string.h>

/* Default curve: the nominal blower model (m1_blower_sim.c) inverted. The
 * characterization dataset (speed_curve.csv) replaces it on the rig. */
void m1_curve_default(m1_curve_t *c)
{
    static const float rpm[M1_CURVE_POINTS] = {0, 800, 1500, 2250, 3000, 3750, 4500, 5250, 6000};
    static const float pm[M1_CURVE_POINTS] = {100, 164, 241, 334, 436, 544, 658, 776, 899};
    memcpy(c->rpm, rpm, sizeof(rpm));
    memcpy(c->pm, pm, sizeof(pm));
}

float m1_curve_power(const m1_curve_t *c, float rpm)
{
    if (rpm <= 0.0f) return 0.0f;
    if (rpm <= c->rpm[0]) return c->pm[0];
    for (unsigned i = 1; i < M1_CURVE_POINTS; i++) {
        if (rpm <= c->rpm[i]) {
            float f = (rpm - c->rpm[i - 1]) / (c->rpm[i] - c->rpm[i - 1]);
            return c->pm[i - 1] + f * (c->pm[i] - c->pm[i - 1]);
        }
    }
    return c->pm[M1_CURVE_POINTS - 1];
}

void m1_pi_init(m1_pi_t *p, float kp, float ki)
{
    memset(p, 0, sizeof(*p));
    p->kp = kp;
    p->ki = ki;
    p->out_min = 0.0f;
    p->out_max = 1000.0f;
    p->i_band_rpm = 300.0f;
    m1_curve_default(&p->curve);
}

void m1_pi_reset(m1_pi_t *p) { p->integ = 0.0f; }

float m1_pi_step(m1_pi_t *p, float sp_rpm, float meas_rpm, float dt_s)
{
    float ff = m1_curve_power(&p->curve, sp_rpm);
    float e = sp_rpm - meas_rpm;
    float unsat = ff + p->kp * e + p->integ;
    /* anti-windup: integrate only if that does not push further into saturation */
    bool high = unsat >= p->out_max && e > 0.0f;
    bool low = unsat <= p->out_min && e < 0.0f;
    bool near = e < p->i_band_rpm && e > -p->i_band_rpm;
    if (p->ki > 0.0f && dt_s > 0.0f && near && !high && !low) p->integ += p->ki * e * dt_s;
    if (p->ki <= 0.0f) p->integ = 0.0f;
    float out = ff + p->kp * e + p->integ;
    if (out > p->out_max) out = p->out_max;
    if (out < p->out_min) out = p->out_min;
    return out;
}
