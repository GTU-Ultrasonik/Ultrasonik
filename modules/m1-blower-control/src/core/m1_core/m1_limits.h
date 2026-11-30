/*
 * Fixed limits and timing of the blower controller (Sections 2.4, 4.3, 11).
 *
 * Nothing in a message can change these: fan_config can only LOWER the power
 * limit and the ramp rate. Values marked (provisional) are reviewed in the
 * first rig week (Section 11); the safety timeouts are fixed.
 */
#ifndef M1_LIMITS_H
#define M1_LIMITS_H

/* power, per mille of full PWM */
#define M1_POWER_MAX_PM 900u          /* absolute maximum blower power, 90 % (provisional) */
#define M1_POWER_SLEW_PM_S 4000.0f    /* fixed rate limit on applied bottom power: 0 -> 90 % in 225 ms */

/* speed */
#define M1_RPM_MAX 6000.0f            /* highest speed that can be commanded */
#define M1_RPM_MIN_RUN 800.0f         /* below this the blower counts as switched off */
#define M1_RATE_MAX_RPM_S 30000.0f    /* fastest set-point ramp fan_config may ask for */
#define M1_PULSES_PER_REV 2u          /* speed signal: two pulses per turn */

/* timing, microseconds (camera-independent safety paths) */
#define M1_LINK_TIMEOUT_US 98000u     /* no new valid fan_cmd -> outputs off; 98 ms so that with a
                                         * 1 ms control loop they are off within 100 ms (R1.4) */
#define M1_ZERO_RPM_US 200000u        /* no pulse for 200 ms -> 0 rpm */
#define M1_SPINUP_US 500000u          /* start-up time before speed pulses are expected (provisional) */
#define M1_SIGNAL_LOSS_US 300000u     /* speed signal gone while running -> fault (provisional) */
#define M1_STATE_PERIOD_US 10000u     /* fan_state at 100 Hz */
#define M1_HEARTBEAT_HALF_US 5000u    /* heartbeat toggles every 5 ms while healthy (watchdog ~200 ms) */
#define M1_OPEN_LOOP_UPDATE_US 10000u /* without pulses, the output is still updated every 10 ms */

/* default speed-loop settings (fan_config replaces them) */
#define M1_KP_DEFAULT 0.30f           /* per mille per rpm (tuned on the simulated blower) */
#define M1_KI_DEFAULT 4.0f            /* per mille per rpm-second */
#define M1_KP_MAX 1.0f
#define M1_KI_MAX 20.0f
#define M1_RATE_DEFAULT_RPM_S 20000.0f

/* top blower assist levels 0..3 (off, low, medium, high): fixed duty (provisional, Section 11) */
#define M1_TOP_LEVELS 4u
#define M1_TOP_DUTY_PM {0u, 400u, 700u, 1000u}

#endif
