/*
 * Fast sine: the target is known in advance, so the throttle for it is calculated and sent ahead, and what repeats in
 * the error of every turn (first and second harmonic) corrects the next turns.
 */
#ifndef M3_SINE_H
#define M3_SINE_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float mid, amp;       /* mm */
    float w;              /* rad/s; changes only at the end of a turn */
    float ball_s, ball_u; /* the ball follows the throttle within ball_s; throttle units per mm/s */
    float th;             /* phase now, 0..2 pi */
    float k, grow;        /* size 0..1; it grows during the first `grow` turns */
    int turns;            /* finished turns since the start or the last change of speed */
    float fix[2][2];      /* learned throttle: harmonic 1 and 2, sine and cosine */
    float err[2][2], err_k;
    int n;
    /* for the controller */
    float ref, ref_vel, ff;
} m3_sine_t;

#define M3_SINE_AHEAD 0.116f   /* s from the command to the ball (flights of 30 December 2026) */
#define M3_SINE_PICTURE 0.045f /* s: age of the height */

void m3_sine_start(m3_sine_t *s, float mid, float amp, float period, float ball_s, float ball_u);
/* New period, for the moment a turn ends. What was learned is carried over. */
void m3_sine_period(m3_sine_t *s, float period);
/* error: target minus height, as the controller saw them last. at_limit: the throttle was cut off.
 * Returns 1 when a turn is finished. kp, ki, kd: the controller's gains. */
int m3_sine_step(m3_sine_t *s, float dt, float error, float kp, float ki, float kd);
/* Throttle swing (units, one side) that the ball needs for this movement. */
float m3_sine_need(float amp, float period, float ball_s, float ball_u);

#ifdef __cplusplus
}
#endif
#endif
