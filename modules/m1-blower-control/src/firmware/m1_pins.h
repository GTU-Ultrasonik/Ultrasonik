/*
 * Blower controller board wiring (ESP32 DevKit). PROVISIONAL until the driver
 * board and wiring documents (hardware/pinouts, hardware/wiring) are final.
 * All logic levels 3.3 V; the driver board holds the blowers off by default
 * (Section 3.2) until the firmware drives the enable pins.
 */
#ifndef M1_PINS_H
#define M1_PINS_H

/* M3 link (UART2): fan_cmd / fan_config in, fan_state out, 115200 8N1.
 * M3's board uses its Serial2 on GPIO16/17 too: cross TX/RX, common ground. */
#define PIN_M3_RX 16
#define PIN_M3_TX 17
#define M3_BAUD 115200

/* Blowers: PWM to the driver board (25 kHz, 10 bit) and enable lines */
#define PIN_BOTTOM_PWM 25
#define PIN_BOTTOM_EN 27
#define PIN_TOP_PWM 26
#define BOTTOM_PWM_INVERTED 1 /* GPIO25 -> 1k -> BC337 -> blower PWM wire: pin high = wire low = slow */
#define PIN_TOP_EN 14
#define PWM_FREQ_HZ 25000
#define PWM_BITS 10
#define PWM_CH_BOTTOM 0
#define PWM_CH_TOP 1

/* Bottom blower speed signal (open collector, 2 pulses per turn): input-only pin,
 * external pull-up to 3.3 V on the driver board (and RC filter against noise). */
#define PIN_TACH 34
#define TACH_MIN_PERIOD_US 1000u /* closer pulses are noise: 6000 rpm is one pulse every 5000 us */

/* E-stop state (the E-stop cuts the supply in hardware; this is only the report).
 * NC contact to GND with external pull-up: pressed = contact open = HIGH. */
#define PIN_ESTOP 35
#define ESTOP_PRESSED_LEVEL HIGH

/* M1_ESC build: signal of the brushless motor's ESC instead of the blower outputs. One step is 0.02 us. */
#define PIN_ESC 18
#define PWM_CH_ESC 2
#define ESC_HZ 50
#define ESC_BITS 20

/* Heartbeat to the hardware watchdog (Section 3, H5): toggled by the control loop */
#define PIN_HEARTBEAT 32

#endif
