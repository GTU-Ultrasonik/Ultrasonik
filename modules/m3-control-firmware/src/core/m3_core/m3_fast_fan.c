#include "m3_fast_fan.h"

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

/* Flown on 29 December 2026: 1.8 cm mean error at rest, 2.3 cm on the sine. A command reaches the ball after about
 * 0.16 s, so much stronger gains swing. */
void m3_ff_default(m3_ff_cfg_t *c)
{
    c->kp = 1.0f;
    c->ki = 0.30f;
    c->kd = 0.50f;
    c->kff = 0.60f;
    c->i_max = 200.0f; /* 10 us */
}

/* With the cap the ball answers a throttle step about half as much (33 instead of 70 mm/s per us, 0.4 s), measured in the
 * flights of 30 December at 80 cm: kp 2.2 ki 2.0 kd 0.85 gave 0.79 cm mean error, 70 % of it 0.76 cm, 140 % swung (1.94 cm).
 * These values lie in between and keep a margin when the cap or the air changes: 0.26 cm once M1 wrote every pulse in
 * time. On an open tube they swing. */
void m3_ff_capped(m3_ff_cfg_t *c)
{
    c->kp = 1.7f;
    c->ki = 1.0f;
    c->kd = 0.80f;
    c->kff = 0.70f;
    c->i_max = 500.0f; /* 25 us */
}

void m3_ff_reset(m3_ff_t *s)
{
    s->have = 0;
    s->v = s->integ = s->ref_vel = 0.0f;
}

float m3_ff_step(m3_ff_t *s, float target, float h, float dt, float hover, float n_min, float n_max)
{
    if (!s->have) {
        s->have = 1;
        s->h = h;
        s->r_prev = target;
    }
    const int ok = dt > 0.0f && dt < 0.2f;
    if (ok) {
        /* critically damped tracking filter, 20 rad/s; small steps keep it stable after a missed picture */
        const int parts = 1 + (int)(dt / 0.02f);
        const float d = dt / (float)parts;
        for (int i = 0; i < parts; i++) {
            const float miss = h - s->h;
            s->v += 400.0f * miss * d;
            s->h += (s->v + 40.0f * miss) * d;
        }
        s->ref_vel += dt / (0.15f + dt) * ((target - s->r_prev) / dt - s->ref_vel);
    }
    s->r_prev = target;
    const float e = target - h;
    const float pd = hover + s->cfg.kp * e + (s->ahead ? s->cfg.kd * (s->ahead_vel - s->v) + s->ahead_ff
                                                      : s->cfg.kd * (s->ref_vel - s->v) + s->cfg.kff * s->ref_vel);
    if (ok) {
        const float next = clampf(s->integ + s->cfg.ki * e * dt, -s->cfg.i_max, s->cfg.i_max);
        const float n = pd + next;
        /* no wind-up while the output is at a limit */
        if ((n < n_max || e < 0.0f) && (n > n_min || e > 0.0f)) s->integ = next;
    }
    return clampf(pd + s->integ, n_min, n_max);
}
