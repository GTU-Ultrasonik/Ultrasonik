/*
 * Height controller for the brushless motor. It answers within about 0.1 s, so no prediction is needed:
 * PID on the height, with the speed from a tracking filter and no kick when the target moves.
 * The output is the throttle in contract units (0.05 us of ESC pulse each).
 */
#ifndef M3_FAST_FAN_H
#define M3_FAST_FAN_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float kp, ki, kd; /* units per mm, per mm-second, per mm/s */
    float kff;        /* units per mm/s of target speed: the throttle that carries the ball along with a moving target */
    float i_max;      /* the hover throttle may move this far from the launch value */
} m3_ff_cfg_t;

typedef struct {
    m3_ff_cfg_t cfg;
    int have;
    float h, v, integ, r_prev, ref_vel;
    /* a target that is known in advance (fast sine): its speed now and the throttle it needs, instead of ref_vel and kff */
    int ahead;
    float ahead_vel, ahead_ff;
} m3_ff_t;

void m3_ff_default(m3_ff_cfg_t *cfg); /* open tube */
void m3_ff_capped(m3_ff_cfg_t *cfg);  /* tube with the perforated cap on top */
void m3_ff_reset(m3_ff_t *s);
float m3_ff_step(m3_ff_t *s, float target, float h, float dt, float hover, float n_min, float n_max);

#ifdef __cplusplus
}
#endif
#endif
