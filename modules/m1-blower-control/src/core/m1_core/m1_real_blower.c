#include "m1_real_blower.h"

#include <string.h>

void m1_real_blower_curve(m1_curve_t *c)
{
    static const float pm[M1_CURVE_POINTS] = {200, 300, 400, 500, 600, 700, 800, 900, 1000};
    static const float rpm[M1_CURVE_POINTS] = {480, 1170, 1800, 2460, 3030, 3630, 4170, 4770, 5760};
    memcpy(c->pm, pm, sizeof(pm));
    memcpy(c->rpm, rpm, sizeof(rpm));
}

void m1_real_blower_apply(m1_ctrl_t *c)
{
    m1_curve_t curve;
    m1_real_blower_curve(&curve);
    m1_ctrl_set_curve(c, &curve);
    c->pi.kp = M1_REAL_KP;
    c->pi.ki = M1_REAL_KI;
    c->pi.out_min = M1_REAL_POWER_MIN_PM;
    c->spinup_us = M1_REAL_SPINUP_US;
}
