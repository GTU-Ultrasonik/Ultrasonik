/*
 * Simulated blower (Section 4.3): a first-order speed model with a static
 * speed curve, and the speed signal it would produce (two pulses per turn).
 *
 *   rpm_ss(power) = 0                                     power <= p0
 *                 = rpm_full * ((power - p0) / (1000 - p0))^0.8
 *   d(rpm)/dt     = (rpm_ss - rpm) / tau   (tau_up when speeding up, tau_down when coasting)
 *
 * `gain` scales rpm_ss (model error, e.g. 0.8 or 1.2); `no_signal` cuts the speed
 * wire (the blower still turns, no pulses); `stalled` blocks the rotor.
 * Used by the native tests, the virtual board and the simulated-blower firmware.
 */
#ifndef M1_BLOWER_SIM_H
#define M1_BLOWER_SIM_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float p0_pm;        /* power below which the blower does not turn */
    float rpm_full;     /* speed at full power */
    float tau_up_s;
    float tau_down_s;
    float gain;         /* model error factor on the static curve */
    uint8_t ppr;
    /* state */
    float rpm;
    float phase;        /* fraction of the next pulse interval */
    bool no_signal;
    bool stalled;
    float noise_rpm;    /* jitter on the pulse timing, as rpm-equivalent std (0 = none) */
    uint32_t rng;
} m1_blower_sim_t;

void m1_sim_init(m1_blower_sim_t *b);
float m1_sim_rpm_ss(const m1_blower_sim_t *b, float power_pm);
/* Advance by dt_us with `power_pm` applied; calls on_pulse(ctx, t_us) for every pulse
 * inside (t_us .. t_us + dt_us]. Returns the number of pulses. */
int m1_sim_step(m1_blower_sim_t *b, float power_pm, uint32_t t_us, uint32_t dt_us,
                void (*on_pulse)(void *ctx, uint32_t t_us), void *ctx);

#ifdef __cplusplus
}
#endif
#endif
