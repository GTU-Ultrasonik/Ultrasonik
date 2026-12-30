/*
 * The blower controller (Section 4.3, Figure 7). No hardware calls: bytes,
 * pulse times, the E-stop level and the clock come in; outputs are fields.
 *
 *   fan_cmd   -> frame check (CRC, sequence, session) -> fixed limits -> state machine
 *   pulse     -> speed measurement -> PI + feed-forward (one update per new speed)
 *   tick      -> link timeout (100 ms), speed faults (500 ms start-up, 300 ms loss),
 *                E-stop, open-loop updates without pulses, heartbeat, fan_state 100 Hz
 *
 * States: off, armed, run, fault, E-stop. Power-up and reset start off. A fault, a
 * lost link or the E-stop is latched: outputs stay off even if valid commands
 * return, until M3 sends the re-arm flag and M1's own cause has cleared (then
 * armed, waiting for an enabling command). The heartbeat for the hardware
 * watchdog toggles only while new valid commands arrive and the self-checks pass.
 */
#ifndef M1_CTRL_H
#define M1_CTRL_H

#include <stdbool.h>
#include <stdint.h>

#include "m1_contract.h"
#include "m1_pi.h"
#include "m1_speed.h"

#ifdef __cplusplus
extern "C" {
#endif

/* fan_state.fault_code, the numbers of contract 1.2.0 (shared/contract/protocol.md): why M1 last
 * switched off. Cleared by a re-arm. */
typedef enum {
    M1F_NONE = 0,
    M1F_LINK_LOST = 1,          /* no new valid fan_cmd for 100 ms (state off) */
    M1F_NO_SPEED_AT_START = 2,  /* no pulses 500 ms after switching on */
    M1F_SPEED_LOST = 3,         /* pulses stopped for 300 ms while running */
    M1F_ESTOP = 4,
    M1F_POWER_UP = 5,           /* power-up or reset, not re-armed yet (state off) */
    M1F_INTERNAL = 6,           /* self-check: an output broke an invariant, forced off */
    M1F_NEW_SESSION = 7         /* M3 restarted while M1 was armed or running (state off) */
} m1_fault_t;

typedef struct {
    float bottom_pm;        /* applied bottom power, per mille */
    float top_pm;           /* applied top power, per mille */
    bool bottom_enable;
    bool top_enable;
    bool heartbeat;         /* level of the heartbeat pin */
} m1_outputs_t;

typedef struct {
    uint32_t frames_ok, crc_errors, old_frames, bad_frames, cmds, configs;
    uint32_t link_losses, faults, state_frames, rearms, sessions;
} m1_counters_t;

typedef struct {
    /* link */
    ct_decoder_t dec;
    ct_seq_track_t seq;
    bool have_cmd;
    uint32_t last_cmd_us;
    uint32_t echo_seq;
    /* command after the fixed limits */
    float rpm_cmd;
    float rpm_sp;           /* ramped set-point */
    uint8_t top_level;
    bool enable_cmd;
    bool bench;             /* M1-local bench mode: direct power */
    float bench_pm;
    /* settings (fan_config, clamped) */
    float rate_rpm_s;
    uint32_t spinup_us;             /* start-up time before the speed faults are judged */
    float power_limit_pm;
    /* state */
    ct_m1_state_t state;
    m1_fault_t fault;
    bool estop_in;
    bool switched_on;
    uint32_t on_since_us;
    uint32_t last_update_us;
    bool have_update;
    m1_speed_t speed;
    float rpm_meas;
    m1_pi_t pi;
    m1_outputs_t out;
    /* heartbeat and fan_state */
    uint32_t hb_last_us;
    bool esc;               /* brushless motor behind an ESC: open loop, there is no speed signal (M1_ESC build) */
    uint32_t session;
    uint32_t tx_seq;
    uint32_t next_state_us;
    m1_counters_t n;
    /* M1-local test frame (simulated-blower firmware only; the real firmware ignores it) */
    uint8_t sim_flags;
    bool sim_flags_new;
} m1_ctrl_t;

void m1_ctrl_init(m1_ctrl_t *c, uint32_t session, uint32_t now_us);
void m1_ctrl_rx(m1_ctrl_t *c, const uint8_t *bytes, uint32_t len, uint32_t now_us);
void m1_ctrl_on_pulse(m1_ctrl_t *c, uint32_t t_us);
void m1_ctrl_set_estop(m1_ctrl_t *c, bool pressed, uint32_t now_us);
void m1_ctrl_tick(m1_ctrl_t *c, uint32_t now_us);
/* Writes one fan_state frame into out (>= CT_MAX_FRAME) when it is due; returns its length or 0. */
uint32_t m1_ctrl_fan_state(m1_ctrl_t *c, uint8_t *out, uint32_t now_us);
/* Replaces the feed-forward speed curve (from the characterization dataset). */
void m1_ctrl_set_curve(m1_ctrl_t *c, const m1_curve_t *curve);

#ifdef __cplusplus
}
#endif
#endif
