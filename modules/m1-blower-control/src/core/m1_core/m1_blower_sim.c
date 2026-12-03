#include "m1_blower_sim.h"

#include <math.h>
#include <string.h>

void m1_sim_init(m1_blower_sim_t *b)
{
    memset(b, 0, sizeof(*b));
    b->p0_pm = 100.0f;
    b->rpm_full = 6600.0f;
    b->tau_up_s = 0.12f;
    b->tau_down_s = 0.35f;
    b->gain = 1.0f;
    b->ppr = 2;
    b->rng = 0x12345678u;
}

float m1_sim_rpm_ss(const m1_blower_sim_t *b, float power_pm)
{
    if (b->stalled || power_pm <= b->p0_pm) return 0.0f;
    float x = (power_pm - b->p0_pm) / (1000.0f - b->p0_pm);
    if (x > 1.0f) x = 1.0f;
    return b->gain * b->rpm_full * powf(x, 0.8f);
}

static float uniform(m1_blower_sim_t *b)
{
    b->rng = b->rng * 1664525u + 1013904223u;
    return (float)(b->rng >> 8) / 16777216.0f;
}

int m1_sim_step(m1_blower_sim_t *b, float power_pm, uint32_t t_us, uint32_t dt_us,
                void (*on_pulse)(void *ctx, uint32_t t_us), void *ctx)
{
    float dt = (float)dt_us * 1e-6f;
    float target = m1_sim_rpm_ss(b, power_pm);
    float tau = target > b->rpm ? b->tau_up_s : b->tau_down_s;
    float rpm0 = b->rpm;
    b->rpm += (target - b->rpm) * (1.0f - expf(-dt / tau));
    if (b->stalled) b->rpm = 0.0f;
    if (target <= 0.0f && b->rpm < 1.0f) b->rpm = 0.0f;     /* coasted to a stop */
    /* pulses: integrate the pulse rate over the step (mean speed of the step) */
    float rate = 0.5f * (rpm0 + b->rpm) * (float)b->ppr / 60.0f;     /* pulses per second */
    float adv = rate * dt;
    int n = 0;
    float start = b->phase;
    b->phase += adv;
    while (b->phase >= 1.0f) {
        b->phase -= 1.0f;
        if (b->no_signal || adv <= 0.0f) continue;
        /* when inside the step the pulse fell */
        float frac = (1.0f - start) / adv;
        start -= 1.0f;
        if (frac < 0.0f) frac = 0.0f;
        if (frac > 1.0f) frac = 1.0f;
        float jitter = 0.0f;
        if (b->noise_rpm > 0.0f && rate > 0.0f) {
            /* timing jitter equivalent to noise_rpm on one period */
            float period_us = 1e6f / rate;
            jitter = (uniform(b) - 0.5f) * 3.46f * period_us * (b->noise_rpm / (b->rpm > 1.0f ? b->rpm : 1.0f));
        }
        uint32_t tp = t_us + (uint32_t)(frac * (float)dt_us + jitter + 0.5f);
        if (on_pulse) on_pulse(ctx, tp);
        n++;
    }
    return n;
}
