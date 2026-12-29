#include "m1_ctrl.h"

#include <string.h>

#include "m1_limits.h"

static const uint16_t TOP_DUTY[M1_TOP_LEVELS] = M1_TOP_DUTY_PM;

static float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

/* signed difference of two wrapping microsecond times */
static int32_t since(uint32_t now, uint32_t then) { return (int32_t)(now - then); }

static void outputs_off(m1_ctrl_t *c)
{
    c->out.bottom_pm = 0.0f;
    c->out.top_pm = 0.0f;
    c->out.bottom_enable = false;
    c->out.top_enable = false;
    c->rpm_sp = 0.0f;
    c->switched_on = false;
    c->have_update = false;
    m1_pi_reset(&c->pi);
}

static void latch(m1_ctrl_t *c, ct_m1_state_t state, m1_fault_t fault)
{
    if (state == M1_FAULT && c->state != M1_FAULT) c->n.faults++;
    c->state = state;
    c->fault = fault;
    outputs_off(c);
}

void m1_ctrl_init(m1_ctrl_t *c, uint32_t session, uint32_t now_us)
{
    memset(c, 0, sizeof(*c));
    ct_decoder_init(&c->dec);
    m1_speed_init(&c->speed, M1_PULSES_PER_REV);
    m1_pi_init(&c->pi, M1_KP_DEFAULT, M1_KI_DEFAULT);
    c->pi.out_max = (float)M1_POWER_MAX_PM;
    c->rate_rpm_s = M1_RATE_DEFAULT_RPM_S;
    c->spinup_us = M1_SPINUP_US;
    c->power_limit_pm = (float)M1_POWER_MAX_PM;
    c->state = M1_OFF;           /* power-up and reset: outputs off */
    c->fault = M1F_POWER_UP;
    c->session = session;
    c->next_state_us = now_us;
    c->hb_last_us = now_us;
    outputs_off(c);
}

void m1_ctrl_set_curve(m1_ctrl_t *c, const m1_curve_t *curve) { c->pi.curve = *curve; }

/* ---- outputs ---- */

static void update(m1_ctrl_t *c, uint32_t now)
{
    float dt = 0.0f;
    if (c->have_update) {
        int32_t d = since(now, c->last_update_us);
        if (d < 0) return;                      /* an older pulse time than the last update */
        dt = (float)d * 1e-6f;
        if (dt > 0.05f) dt = 0.05f;
    }
    c->last_update_us = now;
    c->have_update = true;
    if (c->state != M1_RUN) {
        outputs_off(c);
        return;
    }
    /* top blower: fixed duty per level, open loop */
    c->out.top_pm = (float)TOP_DUTY[c->top_level];
    c->out.top_enable = c->top_level > 0;

    bool on = c->bench ? c->bench_pm > 0.0f : c->rpm_cmd >= M1_RPM_MIN_RUN;
    if (on && !c->switched_on) {
        c->switched_on = true;
        c->on_since_us = now;
        c->speed.pulses = 0;                    /* pulses counted from switching on */
    }
    if (!on) {
        c->switched_on = false;
        c->rpm_sp = 0.0f;
        m1_pi_reset(&c->pi);
    }
    float want = 0.0f;
    if (c->bench) {
        want = c->bench_pm;
    } else if (on && c->esc) {
        want = c->rpm_cmd * 1000.0f / M1_RPM_MAX;   /* the command is a throttle: 6000 = 1000 per mille */
    } else if (on) {
        float step = c->rate_rpm_s * dt;
        if (c->rpm_sp < c->rpm_cmd) c->rpm_sp = c->rpm_sp + step > c->rpm_cmd ? c->rpm_cmd : c->rpm_sp + step;
        else c->rpm_sp = c->rpm_sp - step < c->rpm_cmd ? c->rpm_cmd : c->rpm_sp - step;
        if (c->rpm_sp < M1_RPM_MIN_RUN) c->rpm_sp = M1_RPM_MIN_RUN < c->rpm_cmd ? M1_RPM_MIN_RUN : c->rpm_cmd;
        c->pi.out_max = c->power_limit_pm;
        /* The loop works on the last measured pulse period. If the next pulse is more than
         * twice that period late (at least 5 ms), the reading cannot be trusted (wire cut,
         * stall): hold the curve power plus the integral as it was (open loop) instead of
         * pushing power up on a speed that only looks low, until pulses return or the
         * 300 ms loss fault switches the blower off. Same before the first two pulses after
         * switching on (three, so the averaged period has no pulse from before): the
         * start-up runs on the curve. */
        float period = m1_speed_period_us(&c->speed);
        uint32_t since_pulse = m1_speed_since_pulse_us(&c->speed, now);
        bool trusted = c->speed.pulses >= 3 && period > 0.0f && (float)since_pulse <= 2.0f * period + 5000.0f;
        if (trusted)
            want = m1_pi_step(&c->pi, c->rpm_sp, m1_speed_last(&c->speed), dt);
        else
            want = m1_curve_power(&c->pi.curve, c->rpm_sp) + c->pi.integ;
        if (want < c->pi.out_min) want = c->pi.out_min;     /* a running blower keeps its lowest power */
    }
    /* fixed limits, whatever was asked: absolute maximum and the power rate limit */
    want = clampf(want, 0.0f, c->power_limit_pm);
    float max_step = M1_POWER_SLEW_PM_S * dt;
    c->out.bottom_pm = clampf(want, c->out.bottom_pm - max_step, c->out.bottom_pm + max_step);
    /* the rate limit only slows rises and falls; a lower power limit applies at once */
    c->out.bottom_pm = clampf(c->out.bottom_pm, 0.0f, c->power_limit_pm);
    c->out.bottom_enable = on || c->out.bottom_pm > 0.0f;
}

/* ---- messages ---- */

static void on_fan_cmd(m1_ctrl_t *c, const ct_fan_cmd_t *m, uint32_t seq, uint32_t now)
{
    c->n.cmds++;
    c->have_cmd = true;
    c->last_cmd_us = now;
    c->echo_seq = seq;
    bool enable = (m->flags & CT_FCMD_ENABLE) != 0;
    bool rearm = (m->flags & CT_FCMD_REARM) != 0;
    c->bench = (m->flags & CT_FCMD_BENCH) != 0;
    c->bench_pm = c->bench ? clampf((float)m->bottom_rpm, 0.0f, c->power_limit_pm) : 0.0f;
    c->rpm_cmd = c->bench ? 0.0f : clampf((float)m->bottom_rpm, 0.0f, M1_RPM_MAX);
    c->top_level = m->top_level < M1_TOP_LEVELS ? m->top_level : (uint8_t)(M1_TOP_LEVELS - 1u);
    c->enable_cmd = enable;

    switch (c->state) {
    case M1_ESTOP:
        return;                                     /* released first, then re-armed */
    case M1_OFF:
    case M1_FAULT:
        if (rearm && !c->estop_in) {
            c->state = M1_ARMED;                    /* waits for a later enabling command */
            c->fault = M1F_NONE;
            c->n.rearms++;
        }
        return;
    case M1_ARMED:
        if (enable) {
            c->state = M1_RUN;
            c->have_update = false;
        }
        break;
    case M1_RUN:
        if (!enable) {
            c->state = M1_ARMED;
            outputs_off(c);
            return;
        }
        break;
    }
    if (c->state == M1_RUN) update(c, now);         /* new level applied within this command period */
}

static void on_fan_config(m1_ctrl_t *c, const ct_fan_config_t *m)
{
    c->n.configs++;
    c->pi.kp = clampf((float)m->kp_x1000 / 1000.0f, 0.0f, M1_KP_MAX);
    c->pi.ki = clampf((float)m->ki_x1000 / 1000.0f, 0.0f, M1_KI_MAX);
    c->rate_rpm_s = clampf((float)m->rate_rpm_s, 1.0f, M1_RATE_MAX_RPM_S);
    c->power_limit_pm = clampf((float)m->power_limit_pm, 0.0f, (float)M1_POWER_MAX_PM);
    if (c->out.bottom_pm > c->power_limit_pm) c->out.bottom_pm = c->power_limit_pm;
}

static void on_frame(m1_ctrl_t *c, const ct_frame_t *f, uint32_t now)
{
    ct_seq_result_t r = ct_seq_accept(&c->seq, f->session, f->seq);
    if (r == CT_SEQ_OLD) {
        c->n.old_frames++;                          /* repeated or stuck: never a valid command */
        return;
    }
    if (r == CT_SEQ_NEW_SESSION) {
        c->n.sessions++;
        /* M3 restarted: accept its numbers, but never keep the blowers running across it */
        if (c->n.sessions > 1 && (c->state == M1_ARMED || c->state == M1_RUN)) latch(c, M1_OFF, M1F_NEW_SESSION);
    }
    if (f->type == CT_FAN_CMD) {
        ct_fan_cmd_t m;
        if (ct_unpack_fan_cmd(f->payload, f->len, &m)) on_fan_cmd(c, &m, f->seq, now);
        else c->n.bad_frames++;
    } else if (f->type == CT_FAN_CONFIG) {
        ct_fan_config_t m;
        if (ct_unpack_fan_config(f->payload, f->len, &m)) on_fan_config(c, &m);
        else c->n.bad_frames++;
    } else if (f->type == CT_SIM_CTRL) {
        ct_sim_ctrl_t m;
        if (ct_unpack_sim_ctrl(f->payload, f->len, &m)) {
            c->sim_flags = m.flags;                 /* applied only by the esp32_simblower build */
            c->sim_flags_new = true;
        } else {
            c->n.bad_frames++;
        }
    } else {
        c->n.bad_frames++;
    }
}

void m1_ctrl_rx(m1_ctrl_t *c, const uint8_t *bytes, uint32_t len, uint32_t now_us)
{
    ct_frame_t f;
    for (uint32_t i = 0; i < len; i++) {
        if (ct_decoder_feed(&c->dec, bytes[i], &f)) {
            c->n.frames_ok++;
            on_frame(c, &f, now_us);
        }
    }
    c->n.crc_errors = c->dec.crc_errors;
}

/* ---- speed, E-stop, time ---- */

void m1_ctrl_on_pulse(m1_ctrl_t *c, uint32_t t_us)
{
    c->rpm_meas = m1_speed_on_pulse(&c->speed, t_us);
    if (c->state == M1_RUN) update(c, t_us);       /* one loop run per new speed measurement */
}

void m1_ctrl_set_estop(m1_ctrl_t *c, bool pressed, uint32_t now_us)
{
    (void)now_us;
    c->estop_in = pressed;
    if (pressed && c->state != M1_ESTOP) latch(c, M1_ESTOP, M1F_ESTOP);
    else if (!pressed && c->state == M1_ESTOP) c->state = M1_OFF;   /* still off until re-armed */
}

void m1_ctrl_tick(m1_ctrl_t *c, uint32_t now)
{
    if (c->estop_in && c->state != M1_ESTOP) latch(c, M1_ESTOP, M1F_ESTOP);

    bool link_fresh = c->have_cmd && since(now, c->last_cmd_us) < (int32_t)M1_LINK_TIMEOUT_US;
    if ((c->state == M1_ARMED || c->state == M1_RUN) && !link_fresh) {
        c->n.link_losses++;
        latch(c, M1_OFF, M1F_LINK_LOST);
    }

    /* ESC: no speed signal exists; fan_state carries the applied throttle in the units of the command */
    c->rpm_meas = c->esc ? c->out.bottom_pm * M1_RPM_MAX / 1000.0f : m1_speed_now(&c->speed, now);

    if (!c->esc && c->state == M1_RUN && c->switched_on) {
        int32_t on_for_s = since(now, c->on_since_us);      /* on_since_us may be a pulse time just after now */
        uint32_t on_for = on_for_s < 0 ? 0u : (uint32_t)on_for_s;
        if (c->speed.pulses == 0) {
            if (on_for >= c->spinup_us) latch(c, M1_FAULT, M1F_NO_SPEED_AT_START);
        } else if (on_for >= c->spinup_us && m1_speed_since_pulse_us(&c->speed, now) >= M1_SIGNAL_LOSS_US) {
            /* during the start-up time the first turns may be further apart than this */
            latch(c, M1_FAULT, M1F_SPEED_LOST);
        }
    }

    if (c->state == M1_RUN) {
        if (!c->have_update || since(now, c->last_update_us) >= (int32_t)M1_OPEN_LOOP_UPDATE_US) update(c, now);
    } else if (c->out.bottom_enable || c->out.top_enable || c->out.bottom_pm > 0.0f || c->out.top_pm > 0.0f) {
        outputs_off(c);
    }

    /* self-check: the outputs never break the fixed limits */
    bool bad = c->out.bottom_pm > (float)M1_POWER_MAX_PM || c->out.bottom_pm > c->power_limit_pm + 0.5f ||
               c->out.bottom_pm < 0.0f || (c->state != M1_RUN && (c->out.bottom_enable || c->out.top_enable));
    if (bad) latch(c, M1_FAULT, M1F_INTERNAL);

    /* heartbeat: edges only while new valid commands arrive and the checks pass */
    bool healthy = link_fresh && c->fault != M1F_INTERNAL;
    if (healthy && since(now, c->hb_last_us) >= (int32_t)M1_HEARTBEAT_HALF_US) {
        c->out.heartbeat = !c->out.heartbeat;
        c->hb_last_us = now;
    }
}

uint32_t m1_ctrl_fan_state(m1_ctrl_t *c, uint8_t *out, uint32_t now_us)
{
    if (since(now_us, c->next_state_us) < 0) return 0;
    c->next_state_us += M1_STATE_PERIOD_US;
    if (since(now_us, c->next_state_us) >= 0) c->next_state_us = now_us + M1_STATE_PERIOD_US;  /* late: resync */
    ct_fan_state_t m;
    float rpm = c->rpm_meas < 0.0f ? 0.0f : (c->rpm_meas > 65535.0f ? 65535.0f : c->rpm_meas);
    m.bottom_rpm = (uint16_t)(rpm + 0.5f);
    m.bottom_power_pm = (uint16_t)(c->out.bottom_pm + 0.5f);
    m.top_power_pm = (uint16_t)(c->out.top_pm + 0.5f);
    m.state = (uint8_t)c->state;
    m.fault_code = (uint8_t)c->fault;
    m.echo_seq = c->echo_seq;
    uint8_t payload[CT_FAN_STATE_LEN];
    uint8_t n = ct_pack_fan_state(payload, &m);
    c->n.state_frames++;
    return (uint32_t)ct_encode_frame(out, CT_FAN_STATE, c->session, ++c->tx_seq, payload, n);
}
