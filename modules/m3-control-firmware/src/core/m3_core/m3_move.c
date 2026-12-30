#include "m3_move.h"

#include <math.h>
#include <string.h>

static const float MS = 0.001f;

/* The speeds are a middle choice from simulated flights with the ball measured on 30 December 2026 (tube with the cap):
 * 600 mm/s with 2000 mm/s^2 is 0.6 s faster over 60 cm, but reaches the lowest throttle and leaves less margin for a
 * ball that answers differently. */
void m3_move_default(m3_move_cfg_t *c)
{
    c->v_max = 400.0f;
    c->a_max = 1000.0f;
    c->near_k = 6.0f;
    c->ball_s = 0.34f;
    c->ball_u = 20.0f / 27.8f;
}

void m3_move_start(m3_move_t *s, const m3_move_cfg_t *cfg, float ref, float vel)
{
    memset(s, 0, sizeof *s);
    s->cfg = *cfg;
    if (vel > cfg->v_max) vel = cfg->v_max;
    if (vel < -cfg->v_max) vel = -cfg->v_max;
    for (int i = 0; i < M3_MOVE_DELAY_MS; i++) {
        s->past[i] = ref + vel * MS * (float)i;
        s->past_vel[i] = vel;
    }
    s->pos = ref + vel * MS * (float)M3_MOVE_DELAY_MS;
    s->vel = vel;
    s->ref = ref;
    s->ref_vel = vel;
    s->ff = cfg->ball_u * vel;
}

void m3_move_step(m3_move_t *s, float goal, float dt)
{
    const m3_move_cfg_t *c = &s->cfg;
    s->left += dt;
    /* after a long pause the plan does not run ahead of the controller */
    if (!(s->left < 0.05f)) s->left = 0.05f;
    while (s->left >= MS) {
        s->left -= MS;
        const float way = goal - s->pos, dist = fabsf(way), near = c->a_max / (c->near_k * c->near_k);
        /* the speed from which it can still stop at the goal */
        float want = dist < near ? c->near_k * dist : sqrtf(2.0f * c->a_max * (dist - 0.5f * near));
        if (want > c->v_max) want = c->v_max;
        if (way < 0.0f) want = -want;
        float dv = want - s->vel;
        const float most = c->a_max * MS;
        if (dv > most) dv = most;
        if (dv < -most) dv = -most;
        s->vel += dv;
        s->pos += s->vel * MS;
        s->ff = c->ball_u * (s->vel + c->ball_s * dv / MS);
        s->ref = s->past[s->at];
        s->ref_vel = s->past_vel[s->at];
        s->past[s->at] = s->pos;
        s->past_vel[s->at] = s->vel;
        s->at = (s->at + 1) % M3_MOVE_DELAY_MS;
    }
}
