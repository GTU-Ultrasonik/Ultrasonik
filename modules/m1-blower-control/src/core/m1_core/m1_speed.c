#include "m1_speed.h"

#include <string.h>

#include "m1_limits.h"

void m1_speed_init(m1_speed_t *s, uint8_t pulses_per_rev)
{
    memset(s, 0, sizeof(*s));
    s->ppr = pulses_per_rev ? pulses_per_rev : 1u;
}

void m1_speed_reset(m1_speed_t *s)
{
    uint8_t ppr = s->ppr;
    m1_speed_init(s, ppr);
}

static float rpm_from_period(const m1_speed_t *s, float period_us)
{
    return period_us > 0.0f ? 60.0e6f / (period_us * (float)s->ppr) : 0.0f;
}

static float avg_period(const m1_speed_t *s)
{
    if (s->n >= 3) return (float)(uint32_t)(s->t[0] - s->t[2]) * 0.5f;
    if (s->n == 2) return (float)(uint32_t)(s->t[0] - s->t[1]);
    return 0.0f;
}

float m1_speed_on_pulse(m1_speed_t *s, uint32_t t_us)
{
    s->t[2] = s->t[1];
    s->t[1] = s->t[0];
    s->t[0] = t_us;
    if (s->n < 3) s->n++;
    s->pulses++;
    return rpm_from_period(s, avg_period(s));
}

bool m1_speed_seen_pulse(const m1_speed_t *s) { return s->n > 0; }

uint32_t m1_speed_since_pulse_us(const m1_speed_t *s, uint32_t now_us)
{
    if (!s->n) return UINT32_MAX;
    /* A pulse can be stamped a few microseconds AFTER the time the caller read its clock (the
     * tach ISR runs between the clock read and the ring-buffer read): that is "just now", not
     * 4.29e9 us ago. */
    int32_t d = (int32_t)(now_us - s->t[0]);
    return d < 0 ? 0u : (uint32_t)d;
}

float m1_speed_now(const m1_speed_t *s, uint32_t now_us)
{
    if (s->n < 2) return 0.0f;
    uint32_t since = m1_speed_since_pulse_us(s, now_us);
    if (since >= M1_ZERO_RPM_US) return 0.0f;
    float period = avg_period(s);
    /* no pulse for longer than one period: the blower is at most this fast */
    if ((float)since > period) period = (float)since;
    return rpm_from_period(s, period);
}

float m1_speed_period_us(const m1_speed_t *s) { return avg_period(s); }

float m1_speed_last(const m1_speed_t *s) { return rpm_from_period(s, avg_period(s)); }
