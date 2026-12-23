/*
 * Settings of the real bottom blower (Delta DATB0825B2S, 12 V), measured on 23 December 2026
 * on the bench: free outlet, no tube, breadboard driver, speed read once per second.
 * Measure again when the chamber, honeycomb and tube are mounted and replace the table
 * in m1_real_blower.c; nothing else depends on it.
 */
#ifndef M1_REAL_BLOWER_H
#define M1_REAL_BLOWER_H

#include "m1_ctrl.h"

#ifdef __cplusplus
extern "C" {
#endif

#define M1_REAL_SPINUP_US 3000000u  /* it starts slowly: no pulse was seen in the first reading after `on` */
#define M1_REAL_POWER_MIN_PM 200.0f /* 480 rpm; at 4 % it stopped giving a speed signal */
#define M1_REAL_KP 0.10f            /* per mille per rpm */
#define M1_REAL_KI 0.20f            /* per mille per rpm-second: the blower follows at only 350..700 rpm/s */

void m1_real_blower_curve(m1_curve_t *c);
/* Call after m1_ctrl_init: speed curve, gains and start-up time of the real blower. */
void m1_real_blower_apply(m1_ctrl_t *c);

#ifdef __cplusplus
}
#endif
#endif
