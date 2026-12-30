#include "m3_sine.h"

#include <math.h>
#include <string.h>

#define TWO_PI_F 6.2831853f
static const float LEARN[2] = {0.5f, 0.35f};
static const float LEARN_W_MAX = 11.0f; /* rad/s: above this the delays are not known well enough */

float m3_sine_need(float amp, float period, float ball_s, float ball_u)
{
    const float w = TWO_PI_F / period;
    return amp * w * sqrtf(1.0f + w * w * ball_s * ball_s) * ball_u;
}

void m3_sine_start(m3_sine_t *s, float mid, float amp, float period, float ball_s, float ball_u)
{
    memset(s, 0, sizeof *s);
    s->mid = mid;
    s->amp = amp;
    s->w = TWO_PI_F / period;
    s->ball_s = ball_s;
    s->ball_u = ball_u;
    s->grow = 3.0f;
    s->ref = mid;
}

/* calculated throttle of the first harmonic: amp * u * (jw - w^2 ball_s) * exp(jw ahead), as sine and cosine part */
static void plain(const m3_sine_t *s, float w, float *a, float *b)
{
    const float x = -w * w * s->ball_s, p = w * M3_SINE_AHEAD, g = s->amp * s->ball_u;
    *a = g * (x * cosf(p) - w * sinf(p));
    *b = g * (x * sinf(p) + w * cosf(p));
}

void m3_sine_period(m3_sine_t *s, float period)
{
    const float w = TWO_PI_F / period;
    float a, b, c, d;
    plain(s, s->w, &a, &b);
    plain(s, w, &c, &d);
    /* the calculation was wrong by a factor (size and phase): the same factor is expected at the new speed */
    const float m = a * a + b * b, fr = (s->fix[0][0] * a + s->fix[0][1] * b) / m, fi = (s->fix[0][1] * a - s->fix[0][0] * b) / m;
    s->fix[0][0] = fr * c - fi * d;
    s->fix[0][1] = fr * d + fi * c;
    const float q = (w / s->w) * (w / s->w);
    s->fix[1][0] *= q;
    s->fix[1][1] *= q;
    s->w = w;
    s->turns = 0;
}

static void learn(m3_sine_t *s, float kp, float ki, float kd)
{
    float most;
    {
        float a, b;
        plain(s, s->w, &a, &b);
        most = sqrtf(a * a + b * b);
    }
    const float scale = 2.0f / s->err_k; /* err_k: sum of k, so the growing turns count with their size */
    for (int h = 0; h < 2; h++) {
        const float w = s->w * (float)(h + 1);
        if (w > LEARN_W_MAX) break;
        const float es = scale * s->err[h][0], ec = scale * s->err[h][1];
        /* 1 / ball = u (jw - w^2 tb) exp(jw ahead); controller = (kp + ki / jw) exp(-jw picture) + kd jw exp(-jw (picture + 0.1)) */
        const float p1 = w * M3_SINE_AHEAD, p2 = -w * M3_SINE_PICTURE, p3 = p2 - 0.1f * w, x = -w * w * s->ball_s, u = s->ball_u;
        const float re = u * (x * cosf(p1) - w * sinf(p1)) + kp * cosf(p2) + ki / w * sinf(p2) - kd * w * sinf(p3);
        const float im = u * (x * sinf(p1) + w * cosf(p1)) + kp * sinf(p2) - ki / w * cosf(p2) + kd * w * cosf(p3);
        float *f = s->fix[h];
        f[0] += LEARN[h] * (re * es - im * ec);
        f[1] += LEARN[h] * (im * es + re * ec);
        /* a wrong picture must not teach it nonsense */
        const float now = sqrtf(f[0] * f[0] + f[1] * f[1]), cap = most * (h ? 0.3f : 0.6f);
        if (now > cap) f[0] *= cap / now, f[1] *= cap / now;
    }
}

int m3_sine_step(m3_sine_t *s, float dt, float error, float kp, float ki, float kd)
{
    int done = 0;
    s->th += s->w * dt;
    const float q = s->th - s->w * M3_SINE_PICTURE;
    for (int h = 0; h < 2; h++) {
        s->err[h][0] += error * sinf((float)(h + 1) * q);
        s->err[h][1] += error * cosf((float)(h + 1) * q);
    }
    s->err_k += s->k;
    s->n++;
    float dk = 0.0f;
    if (s->k < 1.0f) {
        dk = s->w / (TWO_PI_F * s->grow);
        s->k += dk * dt;
        if (s->k >= 1.0f) s->k = 1.0f, dk = 0.0f;
    }
    if (s->th >= TWO_PI_F) {
        s->th -= TWO_PI_F;
        s->turns++;
        done = 1;
        if (s->k > 0.6f && s->n > 200) learn(s, kp, ki, kd);
        memset(s->err, 0, sizeof s->err);
        s->err_k = 0.0f;
        s->n = 0;
    }
    const float a = s->th + s->w * M3_SINE_AHEAD, b = s->th - s->w * M3_SINE_PICTURE, w = s->w;
    const float v = s->k * w * cosf(a) + dk * sinf(a), acc = 2.0f * dk * w * cosf(a) - s->k * w * w * sinf(a);
    s->ff = s->amp * s->ball_u * (v + s->ball_s * acc);
    for (int h = 0; h < 2; h++)
        s->ff += s->k * (s->fix[h][0] * sinf((float)(h + 1) * s->th) + s->fix[h][1] * cosf((float)(h + 1) * s->th));
    s->ref = s->mid + s->amp * s->k * sinf(b);
    s->ref_vel = s->amp * (s->k * w * cosf(b) + dk * sinf(b));
    return done;
}
