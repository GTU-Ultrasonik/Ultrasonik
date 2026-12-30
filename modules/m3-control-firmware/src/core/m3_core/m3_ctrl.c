#include "m3_ctrl.h"
#include "m3_time.h"

#include <string.h>

void m3_ctrl_default_cfg(m3_ctrl_cfg_t *cfg)
{
    /* Starting values for the textbook plant (m3_plant.h); tuned in simulation. */
    /* standins/tuning/tune_gains.c: R3.9 worst case over +-30 % models (noise 5 mm, 5 % drops) and the
     * T3.8 step. A middle choice (team decision 25.11): kd 0.7 gave the best result on
     * M2's filtered height, but swings up to 120 mm on raw heights only; kd 0.5 halves that. */
    cfg->pid.kp = 1.8f;
    cfg->pid.ki = 0.8f;
    cfg->pid.kd = 0.5f;
    cfg->pid.i_max = 2500.0f; /* >= n_max - hover, so a stuck ball can drive the output to the limit */
    cfg->pid.n_min = (float)M3_BLOWER_ON_MIN_RPM; /* CR-M1-03: never 1-799 rpm while running */
    cfg->pid.n_max = 5800.0f; /* below abs max 6000; covers a hover speed up to +70 % of the model */
    cfg->pid.rate_rpm_s = 8000.0f;
    cfg->hover_rpm = 3000.0f;
    cfg->launch_rpm = cfg->hover_rpm * M3_LAUNCH_FACTOR;
    cfg->launch_ramp_rpm_s = 2000.0f;
    cfg->launch_fast_from = cfg->launch_fast_rpm_s = 0.0f;
    cfg->target_rate_mm_s = 250.0f; /* a step command becomes a ramp; M4 waves (<= 190 mm/s) pass */
    cfg->fast_fan = false;
    cfg->range_lo_mm = 100.0f; /* provisional, until the rig is measured */
    cfg->range_hi_mm = 850.0f;
}

void m3_ctrl_init(m3_ctrl_t *c, const m3_ctrl_cfg_t *cfg, uint32_t session, uint32_t now_ms)
{
    memset(c, 0, sizeof(*c));
    c->cfg = *cfg;
    m3_pid_init(&c->pid, &cfg->pid);
    m3_pid_reset(&c->pid, 0.0f);
    m3_ff_default(&c->ff.cfg);
    m3_hgate_init(&c->hgate);
    m3_fsm_init(&c->fsm, now_ms);
    m3_tbuf_init(&c->tbuf);
    m3_stuck_init(&c->stuck);
    m3_fcfg_init(&c->fan_config);
    c->session = session;
}

m3_cond_t m3_ctrl_conditions(const m3_ctrl_t *c, uint32_t now)
{
    m3_cond_t k;
    k.height_fresh = !m3_hgate_timed_out(&c->hgate, now);
    k.fan_state_fresh = c->have_fs && m3_elapsed_ms(now, c->fs_rx_ms) < M3_FAN_STATE_TIMEOUT_MS;
    k.m1_armed = c->have_fs && (c->fs.state == M1_ARMED || c->fs.state == M1_RUN);
    k.m1_fault = c->have_fs && c->fs.state == M1_FAULT;
    k.estop = c->have_fs && c->fs.state == M1_ESTOP;
    k.target_valid = m3_tbuf_valid(&c->tbuf);
    k.game_mode = c->game_mode;
    k.ball_mm = c->h_used_mm - c->h_rest_mm;
    return k;
}

/* Applies FSM side effects to the PID after any FSM call. */
static void sync_fsm(m3_ctrl_t *c)
{
    if (c->fsm.clear_integral) {
        c->fsm.clear_integral = false;
        m3_fsm_out_t o = m3_fsm_output(&c->fsm);
        float n_now = o.enable ? c->n_wanted : 0.0f;
        m3_pid_reset(&c->pid, n_now);
        if (!o.enable) c->n_wanted = 0.0f;
    }
    m3_pid_freeze_integral(&c->pid, m3_fsm_output(&c->fsm).freeze_integral);
}

float m3_game_knob_rpm(const m3_ctrl_t *c, uint16_t knob_pm)
{
    if (knob_pm == 0u) return 0.0f;
    if (knob_pm > CT_GAME_KNOB_MAX) knob_pm = CT_GAME_KNOB_MAX;
    float lo = (float)M3_BLOWER_ON_MIN_RPM, hi = c->pid.cfg.n_max;
    float n = lo + (float)knob_pm * (hi - lo) / (float)CT_GAME_KNOB_MAX;
    if (n < c->pid.cfg.n_min) n = c->pid.cfg.n_min;
    if (n > hi) n = hi;
    return n;
}

/* One step of the knob drive: the knob instead of the height controller, through the
 * usual rate limit. Off is at once (cutting power is always safe); from off the blower
 * starts at n_min, never 1-799 rpm (CR-M1-03). Only while playing, with a fresh game_out. */
static float game_drive(m3_ctrl_t *c, uint32_t now)
{
    bool fresh = c->have_game && m3_elapsed_ms(now, c->game_rx_ms) < M3_GAME_OUT_TIMEOUT_MS;
    uint16_t knob = fresh && c->game_phase == CT_GAME_PHASE_PLAYING ? c->game_knob_pm : 0u;
    float goal = m3_game_knob_rpm(c, knob);
    float n = c->n_wanted;
    if (goal <= 0.0f) {
        n = 0.0f;
    } else if (n < c->pid.cfg.n_min) {
        n = c->pid.cfg.n_min; /* from off: the lowest on speed first, then the ramp */
    } else {
        float dt = c->game_ramp_valid ? (float)m3_elapsed_ms(now, c->game_ramp_ms) * 1e-3f : 0.0f;
        float max_step = c->pid.cfg.rate_rpm_s * dt;
        float d = goal - n;
        if (d > max_step) d = max_step;
        if (d < -max_step) d = -max_step;
        n += d;
    }
    c->game_ramp_valid = true;
    c->game_ramp_ms = now;
    return n;
}

static void build_cmd(m3_ctrl_t *c, uint32_t now, ct_fan_cmd_t *cmd, uint32_t *seq)
{
    m3_fsm_out_t o = m3_fsm_output(&c->fsm);
    float n = o.enable ? c->n_wanted : 0.0f;
    if (n < 0.0f) n = 0.0f;
    if (n > 65535.0f) n = 65535.0f;
    uint16_t rpm = (uint16_t)(n + 0.5f);
    /* Last guard (CR-M1-03): a running blower never gets 1-799 rpm, which M1 treats as off. */
    if (rpm > 0u && rpm < M3_BLOWER_ON_MIN_RPM) rpm = M3_BLOWER_ON_MIN_RPM;
    cmd->bottom_rpm = rpm;
    cmd->top_level = !o.enable ? 0 : c->no_dither ? 3 : c->top_level;
    cmd->flags = (uint8_t)((o.enable ? CT_FCMD_ENABLE : 0) | (o.rearm ? CT_FCMD_REARM : 0));
    *seq = c->out_seq++;
    c->have_sent = true;
    c->last_send_ms = now;
}

bool m3_ctrl_on_height(m3_ctrl_t *c, uint32_t session, const ct_height_t *m, uint32_t now,
                       ct_fan_cmd_t *cmd, uint32_t *seq)
{
    m3_hg_out_t g = m3_hgate_on_height(&c->hgate, session, m, now);
    if (!g.accepted) return false;

    c->game_height_valid = (g.src != HG_SRC_NONE);

    if (g.src != HG_SRC_NONE)
        c->h_used_mm = g.h_mm;

    m3_cond_t k = m3_ctrl_conditions(c, now);
    m3_fsm_tick(&c->fsm, &k, now);
    sync_fsm(c);

    m3_fsm_out_t o = m3_fsm_output(&c->fsm);
    if (o.enable && c->game_mode) {
        /* Game mode: the player's knob sets the blower, no target, no stuck warning. */
        c->n_wanted = game_drive(c, now);
        c->top_level = 0;
        m3_stuck_init(&c->stuck);
    } else if (g.src != HG_SRC_NONE && o.enable) {
        m3_target_t t = m3_tbuf_get(&c->tbuf, now);
        float rate = c->cfg.target_rate_mm_s;
        if (rate > 0.0f && c->fsm.state == ST_RUN) {
            /* First Run step after the launch: the ramp starts at the ball, so the ball
             * rises to its target at the limited rate instead of shooting past it. */
            if (!c->have_ref) c->target_mm = g.h_mm;
            float max_step = c->have_ref ? rate * (float)m3_elapsed_ms(now, c->ref_ms) * 1e-3f : 0.0f;
            float goal = t.target_mm, ref = c->target_mm;
            /* The ball is already past the ramp on its way to the target (it is still
             * rising from the launch): the ramp catches up with the ball instead of
             * pulling it back down to the ramp. */
            if (!c->cfg.fast_fan && goal > ref && g.h_mm > ref) ref = g.h_mm < goal ? g.h_mm : goal;
            if (!c->cfg.fast_fan && goal < ref && g.h_mm < ref) ref = g.h_mm > goal ? g.h_mm : goal;
            float d = goal - ref;
            if (d > max_step) d = max_step;
            if (d < -max_step) d = -max_step;
            t.target_mm = ref + d;
            c->have_ref = true;
        } else {
            c->have_ref = false; /* Launch (and no ramp): the target is used as it is */
        }
        c->target_mm = t.target_mm;
        c->ref_ms = now;
        if (g.src_switched) m3_pid_restart_derivative(&c->pid);
        float n_pid = m3_pid_step(&c->pid, t.target_mm, g.h_mm, g.dt_s, c->cfg.hover_rpm, t.ff_rpm);
        if (o.launch_push) {
            float push = c->cfg.launch_rpm +
                         c->cfg.launch_ramp_rpm_s * (float)m3_elapsed_ms(now, c->fsm.launch_start_ms) * 1e-3f;
            const float from = c->cfg.launch_fast_from;
            if (from > 0.0f && push > from)
                push = from + (push - from) * c->cfg.launch_fast_rpm_s / c->cfg.launch_ramp_rpm_s;
            c->n_wanted = push < c->pid.cfg.n_max ? push : c->pid.cfg.n_max;
            m3_ff_reset(&c->ff);
        } else if (c->cfg.fast_fan) {
            c->n_wanted = m3_ff_step(&c->ff, t.target_mm, g.h_mm, g.dt_s, c->cfg.hover_rpm,
                                     c->pid.cfg.n_min, c->pid.cfg.n_max);
        } else {
            c->n_wanted = n_pid;
        }
        if (o.launch_push) c->pid.n_out = c->n_wanted; /* rate limiter continues from the push */
        c->top_level = t.top_level;
        m3_stuck_update(&c->stuck, c->fsm.state == ST_RUN, t.target_mm, g.h_mm, c->n_wanted,
                        c->pid.cfg.n_max, now);
    } else if (!o.enable) {
        m3_stuck_init(&c->stuck);
        c->have_ref = false;
        c->game_ramp_valid = false;
    }
    build_cmd(c, now, cmd, seq);
    return true;
}

void m3_ctrl_on_fan_state(m3_ctrl_t *c, uint32_t session, uint32_t seq, const ct_fan_state_t *m,
                          uint32_t now)
{
    if (ct_seq_accept(&c->fs_seq, session, seq) == CT_SEQ_OLD) return;
    c->fs = *m;
    c->have_fs = true;
    c->fs_rx_ms = now;
}

bool m3_ctrl_on_tick(m3_ctrl_t *c, uint32_t now, ct_fan_cmd_t *cmd, uint32_t *seq)
{
    m3_cond_t k = m3_ctrl_conditions(c, now);
    m3_state_t before = c->fsm.state;
    m3_fsm_tick(&c->fsm, &k, now);
    sync_fsm(c);
    bool changed = c->fsm.state != before;
    if (changed || !c->have_sent || m3_elapsed_ms(now, c->last_send_ms) >= M3_FAN_CMD_PERIOD_MS) {
        build_cmd(c, now, cmd, seq);
        return true;
    }
    return false;
}

uint32_t m3_ctrl_next_wait_ms(const m3_ctrl_t *c, uint32_t now)
{
    uint32_t wait = M3_FAN_CMD_PERIOD_MS;
    if (c->have_sent) {
        uint32_t since = m3_elapsed_ms(now, c->last_send_ms);
        wait = since >= M3_FAN_CMD_PERIOD_MS ? 0 : M3_FAN_CMD_PERIOD_MS - since;
    }
    /* wake exactly at the 200 ms height deadline and the 100 ms fan_state deadline */
    if (c->hgate.ever_real) {
        uint32_t since = m3_elapsed_ms(now, c->hgate.last_real_ms);
        uint32_t left = since >= M3_HG_TIMEOUT_MS ? 0 : M3_HG_TIMEOUT_MS - since;
        if (left < wait) wait = left;
    }
    if (c->have_fs) {
        uint32_t since = m3_elapsed_ms(now, c->fs_rx_ms);
        uint32_t left = since >= M3_FAN_STATE_TIMEOUT_MS ? 0 : M3_FAN_STATE_TIMEOUT_MS - since;
        if (left < wait) wait = left;
    }
    return wait;
}

m3_result_t m3_ctrl_event(m3_ctrl_t *c, m3_event_t ev, uint32_t now)
{
    m3_cond_t k = m3_ctrl_conditions(c, now);
    m3_result_t r = m3_fsm_event(&c->fsm, ev, &k, now);
    sync_fsm(c);
    return r;
}

void m3_ctrl_set_hold_target(m3_ctrl_t *c, float mm) { m3_tbuf_set_hold(&c->tbuf, mm); }

m3_tbuf_result_t m3_ctrl_on_target_points(m3_ctrl_t *c, uint32_t session, int64_t msg_t_ms,
                                          const m3_tpoint_t *pts, uint8_t n, uint32_t now_ms)
{
    if (c->game_mode) return TB_IGNORED;
    return m3_tbuf_push(&c->tbuf, session, msg_t_ms, pts, n, now_ms);
}
m3_fcfg_result_t m3_ctrl_stage_fan_config(
    m3_ctrl_t *c,
    const ct_fan_config_t *value,
    const m3_fcfg_limits_t *limits
)
{
    return m3_fcfg_stage(
        &c->fan_config,
        value,
        limits,
        c->fsm.state == ST_IDLE
    );
}

bool m3_ctrl_peek_fan_config(
    const m3_ctrl_t *c,
    ct_fan_config_t *out
)
{
    if (c->fsm.state != ST_IDLE)
        return false;

    return m3_fcfg_peek(
        &c->fan_config,
        out
    );
}

void m3_ctrl_fan_config_sent(m3_ctrl_t *c)
{
    m3_fcfg_mark_sent(&c->fan_config);
}

size_t m3_ctrl_build_fan_config_frame(
    const m3_ctrl_t *c,
    uint32_t now,
    uint8_t last_fan_flags,
    uint8_t *frame
)
{
    ct_fan_config_t config;

    if (!m3_ctrl_peek_fan_config(c, &config))
        return 0;

    m3_cond_t conditions = m3_ctrl_conditions(c, now);

    if (!conditions.fan_state_fresh ||
        c->fs.state != M1_ARMED)
        return 0;

    if (last_fan_flags & (CT_FCMD_ENABLE | CT_FCMD_REARM))
        return 0;

    uint8_t payload[CT_FAN_CONFIG_LEN];

    uint8_t n = ct_pack_fan_config(payload, &config);

    return ct_encode_frame(
        frame,
        CT_FAN_CONFIG,
        c->session,
        c->out_seq,
        payload,
        n
    );
}