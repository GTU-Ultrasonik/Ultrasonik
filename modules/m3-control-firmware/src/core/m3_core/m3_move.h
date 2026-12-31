/*
 * Fast move to a new height: the target speeds up and slows down smoothly instead of running at one speed, so the
 * throttle for it is known in advance and is sent ahead, as in m3_sine. The height may change at any time.
 */
#ifndef M3_MOVE_H
#define M3_MOVE_H

#ifdef __cplusplus
extern "C" {
#endif

#define M3_MOVE_DELAY_MS 161 /* a command reaches the ball after 116 ms, its height is known 45 ms later (see m3_sine.h) */

typedef struct {
    float v_max, a_max;   /* mm/s, mm/s^2 */
    float near_k;         /* 1/s: close to the goal the speed is near_k times the distance */
    float ball_s, ball_u; /* the ball follows the throttle within ball_s; throttle units per mm/s */
} m3_move_cfg_t;

typedef struct {
    m3_move_cfg_t cfg;
    float pos, vel;       /* the plan: where the ball is one delay from now */
    float past[M3_MOVE_DELAY_MS], past_vel[M3_MOVE_DELAY_MS];
    int at;
    float left;           /* s, not yet calculated: less than 1 ms */
    /* for the controller */
    float ref, ref_vel, ff;
} m3_move_t;

void m3_move_default(m3_move_cfg_t *cfg);
/* Takes over a target that is at ref now and moves at vel. */
void m3_move_start(m3_move_t *s, const m3_move_cfg_t *cfg, float ref, float vel);
void m3_move_step(m3_move_t *s, float goal, float dt);

#ifdef __cplusplus
}
#endif
#endif
