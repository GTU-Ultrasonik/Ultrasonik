/*
 * Textbook plant model (Section 6.3, "Simulated ball and simulator").
 * Used by the built-in simulated ball (esp32_simball) and the native
 * closed-loop tests, and by the HIL simulator (standins/hil).
 *
 *   blower:  d(rpm)/dt = (clamp(cmd, rpm_min_run, rpm_max) - rpm) / tau      (0 below rpm_min_run)
 *   air:     v_air = k_air * rpm                                            (m/s)
 *   force:   F = c_drag * (v_air - v_ball) * |v_air - v_ball|               (N)
 *   ball:    a = F / m - g ; stops on the bottom grille (0 mm) and top grille
 *
 * Two sets of coefficients: the textbook ball the gains were tuned on (6 m/s air at hover), and
 * M4's model, which M4's feed-forward is computed for. A ball that needs faster air than M4
 * assumes gets too much feed-forward and overshoots, up to the top grille.
 */
#ifndef M3_PLANT_H
#define M3_PLANT_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float mass_kg;      /* 2.7 g */
    float g;
    float k_air;        /* (m/s) per rpm */
    float c_drag;       /* N/(m/s)^2 */
    float tau_s;        /* blower speed lag */
    float rpm_min_run;  /* lowest steady speed */
    float rpm_max;
    float top_mm;       /* highest centre position */
} m3_plant_params_t;

typedef struct {
    m3_plant_params_t p;
    float rpm;
    float h_mm;
    float v_mm_s;
} m3_plant_t;

void m3_plant_default_params(m3_plant_params_t *p);
/* The same ball in M4's terms (its model file): hover_rpm, terminal_velocity_mm_s, tau_bottom_s.
 * Mass, gravity and limits stay as they are in p. */
void m3_plant_set_m4_model(m3_plant_params_t *p, float hover_rpm, float terminal_mm_s, float tau_s);
/* M4's demo model (modules/m4-motion-model-twin/demo/model_parameters.json, a fit of synthetic
 * data, not of the rig): the ball inside esp32_simball, so M4 and M3 fly the same one. */
void m3_plant_m4_demo_params(m3_plant_params_t *p);
void m3_plant_init(m3_plant_t *s, const m3_plant_params_t *p);
void m3_plant_step(m3_plant_t *s, float rpm_cmd, float dt_s);
/* Speed that holds the ball still (for the default model). */
float m3_plant_hover_rpm(const m3_plant_params_t *p);

#ifdef __cplusplus
}
#endif
#endif
