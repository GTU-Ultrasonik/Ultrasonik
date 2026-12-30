/*
 * M1 blower controller firmware (ESP32, Arduino). Thin glue around the
 * hardware-free core (src/core/m1_core): every decision is made there and
 * unit-tested natively; this file only moves bytes, pulse times and pin levels.
 *
 *   control task (core 1, 1 kHz): M3 link bytes -> m1_ctrl_rx; speed pulses -> m1_ctrl_on_pulse;
 *                                 E-stop pin; m1_ctrl_tick; outputs to PWM/enable/heartbeat;
 *                                 fan_state frame (100 Hz) to M3
 *   tach ISR: time of every speed pulse into a ring buffer (input capture)
 *
 * Builds (platformio.ini):
 *   esp32            real board: M3 link on UART2 (GPIO16/17), blowers, tach, E-stop, heartbeat
 *   esp32_simblower  -D M1_SIM_BLOWER=1: the simulated blower inside, M3 link on the USB serial,
 *                    test frames (CT_SIM_CTRL) switch the simulated E-stop / no signal / stall /
 *                    firmware hang. For the module demo with only a USB cable.
 *   esp32_usb        -D M1_LINK_USB=1: the real board with the M3 link on the USB serial, for the computer-side
 *                    tools (m1 characterize, m1 manual) without a second USB-UART adapter.
 *   esp32_bench      -D M1_BENCH_CONSOLE=1: the real board without M3. Text commands on the USB serial
 *                    (on, off, rpm 3000, power 60) become fan_cmd frames, so every check still applies.
 *   esp32_esc        -D M1_ESC=1: the rig with a brushless motor behind an ESC instead of the blower. bottom_rpm is then
 *                    a throttle: pulse = 1000 us + value / 20 (1656 = 1082.8 us). No speed signal, so no speed faults.
 */
#include <Arduino.h>
#include <esp_random.h>
#include <esp_timer.h>
#ifdef M1_ESC
#include <soc/ledc_struct.h>
#endif

extern "C" {
#include "m1_blower_sim.h"
#include "m1_contract.h"
#include "m1_ctrl.h"
#include "m1_dither.h"
#include "m1_limits.h"
#include "m1_real_blower.h"
}
#include "m1_pins.h"

#if defined(M1_SIM_BLOWER) || defined(M1_LINK_USB)
#define M3_LINK Serial
#else
#define M3_LINK Serial2
#endif

static m1_ctrl_t g_ctrl;

/* ---- speed pulses: ISR -> ring buffer -> control task ---- */
#define PULSE_RING 64u
static volatile uint32_t g_pulse_t[PULSE_RING];
static volatile uint32_t g_pulse_w, g_pulse_r, g_pulse_lost;

#if !defined(M1_SIM_BLOWER) && !defined(M1_ESC)
static void IRAM_ATTR tach_isr()
{
    static uint32_t last;
    uint32_t t = (uint32_t)esp_timer_get_time();
    if (t - last < TACH_MIN_PERIOD_US) return;
    last = t;
    uint32_t w = g_pulse_w;
    if (w - g_pulse_r >= PULSE_RING) {
        g_pulse_lost = g_pulse_lost + 1;
        return;
    }
    g_pulse_t[w % PULSE_RING] = t;
    g_pulse_w = w + 1;
}
#endif

static inline uint32_t now_us() { return (uint32_t)esp_timer_get_time(); }

#ifdef M1_SIM_BLOWER
static m1_blower_sim_t g_sim;
static bool g_frozen;
static void sim_pulse(void *ctx, uint32_t t_us)
{
    (void)ctx;
    if (!g_frozen) m1_ctrl_on_pulse(&g_ctrl, t_us);
}
#endif

static void write_bottom_pwm(float pm)
{
    const uint32_t full = (1u << PWM_BITS) - 1u;
    uint32_t duty = (uint32_t)(pm * full / 1000.0f + 0.5f);
    ledcWrite(PWM_CH_BOTTOM, BOTTOM_PWM_INVERTED ? full - duty : duty);
}

#ifdef M1_ESC
/* One new width per pulse, written in the last 2 ms before the pulse starts, so that it carries the newest command
 * (a new width, also "off", takes effect with the next pulse in any case).
 * ledcWrite() must not be called while the last change is pending: newer Arduino cores (seen with 4.0.0) then wait with
 * interrupts off until it took effect, up to 20 ms at 50 Hz. Called every 1 ms, that slowed the control task down to
 * 25 fan_state/s, two bad frames in a row looked like a lost M1, and commands reached the motor late. */
static void write_esc(float pm)
{
    static uint32_t pulse;
    const auto &ch = LEDC.channel_group[0].channel[PWM_CH_ESC];      /* channels 0..7: the high-speed group */
    if (ch.conf1.duty_start) return;                                 /* written for this pulse already */
    const uint32_t late = (1UL << ESC_BITS) / 10 * 9;
    if (LEDC.timer_group[0].timer[ch.conf0.timer_sel].value.timer_cnt < late) return;
    float us = 1000.0f + pm * 0.3f;                 /* 0..1000 per mille = 1000..1300 us; 1000 us = off */
    /* top_level 3 asks for a steady pulse: the rig has no top blower */
    if (pm > 0.0f && g_ctrl.top_level != 3) us += m1_dither_us(pulse);
    ledcWrite(PWM_CH_ESC, (uint32_t)(us * (float)(1UL << ESC_BITS) * (float)ESC_HZ / 1e6f + 0.5f));
    pulse++;
}
#endif

#ifdef M1_BENCH_CONSOLE
/* ---- bench console: plays M3 inside the board, one fan_cmd every 10 ms ---- */
#define WISH_POWER 0x10000u
static volatile uint32_t g_wish;            /* rpm, or WISH_POWER + power in per mille (one word: no torn reads) */
static volatile bool g_wish_on, g_wish_rearm;

static void console_send(uint32_t t)
{
    static uint32_t seq, last;
    if (seq && t - last < 10000u) return;
    last = t;
    ct_fan_cmd_t m = {};
    if (g_wish_rearm) {
        g_wish_rearm = false;
        m.flags = CT_FCMD_REARM;
    } else if (g_wish_on) {
        uint32_t wish = g_wish;
        m.bottom_rpm = (uint16_t)wish;
        m.flags = (uint8_t)(CT_FCMD_ENABLE | ((wish & WISH_POWER) ? CT_FCMD_BENCH : 0));
    }
    uint8_t payload[CT_FAN_CMD_LEN], frame[CT_MAX_FRAME];
    uint8_t n = ct_pack_fan_cmd(payload, &m);
    uint32_t len = (uint32_t)ct_encode_frame(frame, CT_FAN_CMD, 1u, ++seq, payload, n);
    m1_ctrl_rx(&g_ctrl, frame, len, t);
}

static void console_status()
{
    static const char *const STATE[] = {"off", "armed", "run", "FAULT", "E-STOP"};
    static const char *const FAULT[] = {"", "link lost", "no speed signal at start", "speed signal lost",
                                        "E-stop open: is GPIO35 wired to GND?", "type 'on'", "self-check", "new session"};
    const bool power = (g_wish & WISH_POWER) != 0;
    const unsigned value = (uint16_t)g_wish;
    int s = (int)g_ctrl.state, f = (int)g_ctrl.fault;
    Serial.printf("%-6s  target %4u %s   measured %4.0f rpm   power %3.0f %%   %s\n", s <= 4 ? STATE[s] : "?",
                  power ? value / 10u : value, power ? "%  " : "rpm", g_ctrl.rpm_meas,
                  g_ctrl.out.bottom_pm / 10.0f, f <= 7 ? FAULT[f] : "?");
}

static bool console_command(String s)
{
    s.trim();
    s.toLowerCase();
    if (s == "on") {
        if (!g_wish) {
            Serial.println("first give a speed, e.g. rpm 2000");
            return false;
        }
        if (g_ctrl.state != M1_RUN) g_wish_rearm = true;
        g_wish_on = true;
    } else if (s == "off") {
        g_wish_on = false;
    } else if (s.startsWith("rpm ")) {
        int v = s.substring(4).toInt();
        if (v < (int)M1_RPM_MIN_RUN || v > (int)M1_RPM_MAX) {
            Serial.printf("rpm %d..%d, or off\n", (int)M1_RPM_MIN_RUN, (int)M1_RPM_MAX);
            return false;
        }
        g_wish = (uint32_t)v;
    } else if (s.startsWith("power ")) {
        int v = s.substring(6).toInt();
        if (v < 20 || v * 10 > (int)M1_POWER_MAX_PM) {
            Serial.printf("power 20..%d, or off\n", (int)M1_POWER_MAX_PM / 10);
            return false;
        }
        g_wish = WISH_POWER + (uint32_t)v * 10u;
    } else if (s != "status") {
        Serial.println("commands: rpm 3000, on, off, power 60, status");
        return false;
    }
    return true;
}
#endif

static void write_outputs(const m1_outputs_t &o)
{
#ifdef M1_ESC
    write_esc(o.bottom_enable ? o.bottom_pm : 0.0f);
    digitalWrite(PIN_HEARTBEAT, o.heartbeat ? HIGH : LOW);
    return;
#endif
    const uint32_t full = (1u << PWM_BITS) - 1u;
    write_bottom_pwm(o.bottom_enable ? o.bottom_pm : 0.0f);
    ledcWrite(PWM_CH_TOP, o.top_enable ? (uint32_t)(o.top_pm * full / 1000.0f + 0.5f) : 0u);
    digitalWrite(PIN_BOTTOM_EN, o.bottom_enable ? HIGH : LOW);
    digitalWrite(PIN_TOP_EN, o.top_enable ? HIGH : LOW);
    digitalWrite(PIN_HEARTBEAT, o.heartbeat ? HIGH : LOW);
}

static void control_task(void *)
{
    TickType_t wake = xTaskGetTickCount();
    uint8_t frame[CT_MAX_FRAME];
#ifndef M1_BENCH_CONSOLE
    uint8_t rx[256];
#endif
    bool estop = false;
#ifndef M1_SIM_BLOWER
    uint8_t estop_count = 0;
#endif
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(1));
#ifdef M1_SIM_BLOWER
        if (g_frozen) {                 /* simulated hang (T1.5): nothing runs, heartbeat stops */
            int n = M3_LINK.available();
            while (n-- > 0) M3_LINK.read();
            continue;
        }
#endif
        uint32_t t = now_us();
#ifdef M1_BENCH_CONSOLE
        console_send(t);
#else
        int n = M3_LINK.available();
        while (n > 0) {
            int k = M3_LINK.readBytes(rx, n > (int)sizeof rx ? sizeof rx : (size_t)n);
            if (k <= 0) break;
            m1_ctrl_rx(&g_ctrl, rx, (uint32_t)k, t);
            n -= k;
        }
#endif
#ifdef M1_SIM_BLOWER
        if (g_ctrl.sim_flags_new) {
            g_ctrl.sim_flags_new = false;
            estop = (g_ctrl.sim_flags & CT_SIM_ESTOP) != 0;
            g_sim.no_signal = (g_ctrl.sim_flags & CT_SIM_NO_SIGNAL) != 0;
            g_sim.stalled = (g_ctrl.sim_flags & CT_SIM_STALL) != 0;
            g_frozen = (g_ctrl.sim_flags & CT_SIM_FREEZE) != 0;
        }
        float power = g_ctrl.out.bottom_enable ? g_ctrl.out.bottom_pm : 0.0f;
        for (int i = 0; i < 10; i++) m1_sim_step(&g_sim, power, t - 1000u + 100u * (uint32_t)i, 100u, sim_pulse, NULL);
        m1_ctrl_set_estop(&g_ctrl, estop, t);
#else
        while (g_pulse_r != g_pulse_w) {
            m1_ctrl_on_pulse(&g_ctrl, g_pulse_t[g_pulse_r % PULSE_RING]);
            g_pulse_r = g_pulse_r + 1;
        }
        /* E-stop input, two equal readings in a row (1 ms apart) */
        bool level = digitalRead(PIN_ESTOP) == ESTOP_PRESSED_LEVEL;
        estop_count = level == estop ? 0 : (uint8_t)(estop_count + 1);
        if (estop_count >= 2) {
            estop = level;
            estop_count = 0;
        }
        m1_ctrl_set_estop(&g_ctrl, estop, t);
#endif
        m1_ctrl_tick(&g_ctrl, t);
        write_outputs(g_ctrl.out);
        uint32_t len = m1_ctrl_fan_state(&g_ctrl, frame, t);
#ifdef M1_BENCH_CONSOLE
        (void)len;
#else
        if (len && M3_LINK.availableForWrite() >= (int)len) M3_LINK.write(frame, len);
#endif
    }
}

void setup()
{
#ifdef M1_ESC
    ledcSetup(PWM_CH_ESC, ESC_HZ, ESC_BITS);                /* the ESC sees "off" before anything else */
    write_esc(0.0f);
    ledcAttachPin(PIN_ESC, PWM_CH_ESC);
#endif
    /* outputs off before anything else (the driver board also defaults to off) */
    pinMode(PIN_BOTTOM_EN, OUTPUT);
    pinMode(PIN_TOP_EN, OUTPUT);
    pinMode(PIN_HEARTBEAT, OUTPUT);
    digitalWrite(PIN_BOTTOM_EN, LOW);
    digitalWrite(PIN_TOP_EN, LOW);
    digitalWrite(PIN_HEARTBEAT, LOW);
    ledcSetup(PWM_CH_BOTTOM, PWM_FREQ_HZ, PWM_BITS);
    ledcSetup(PWM_CH_TOP, PWM_FREQ_HZ, PWM_BITS);
    write_bottom_pwm(0.0f);
    ledcAttachPin(PIN_BOTTOM_PWM, PWM_CH_BOTTOM);
    ledcAttachPin(PIN_TOP_PWM, PWM_CH_TOP);
    ledcWrite(PWM_CH_TOP, 0);

#ifdef M1_SIM_BLOWER
    Serial.begin(M3_BAUD);
    m1_sim_init(&g_sim);
#else
    Serial.begin(115200);                                   /* USB: diagnostics, or the link in esp32_usb */
    Serial2.begin(M3_BAUD, SERIAL_8N1, PIN_M3_RX, PIN_M3_TX);
    pinMode(PIN_TACH, INPUT);
    pinMode(PIN_ESTOP, INPUT);
#ifndef M1_ESC
    attachInterrupt(digitalPinToInterrupt(PIN_TACH), tach_isr, FALLING);
#endif
#endif
    M3_LINK.setTimeout(0);
    uint32_t session = esp_random();
    if (!session) session = 1;
    m1_ctrl_init(&g_ctrl, session, now_us());
#if defined(M1_ESC)
    g_ctrl.esc = true;
#elif !defined(M1_SIM_BLOWER)
    m1_real_blower_apply(&g_ctrl);
#endif
#ifdef M1_BENCH_CONSOLE
    Serial.println("\nM1 bench console. Commands: rpm 3000, on, off, power 60, status");
#endif
    xTaskCreatePinnedToCore(control_task, "m1_ctrl", 8192, NULL, configMAX_PRIORITIES - 2, NULL, 1);
}

void loop()
{
#ifdef M1_BENCH_CONSOLE
    /* a status line per second for 15 s after a command, then quiet; always when the state changes */
    static String line;
    static uint32_t last = 0;
    static int lines = 0, state = M1_OFF;
    while (Serial.available()) {
        char ch = (char)Serial.read();
        if (ch != '\n' && ch != '\r') {
            if (line.length() < 40) line += ch;
        } else if (line.length()) {
            if (console_command(line)) lines = 15;
            line = "";
            last = millis();
        }
    }
    bool changed = state != (int)g_ctrl.state;
    if (changed || (lines > 0 && line.length() == 0 && millis() - last >= 1000)) {
        state = (int)g_ctrl.state;
        if (!changed) {
            last = millis();
            lines--;
        }
        console_status();
    }
#elif !defined(M1_SIM_BLOWER) && !defined(M1_LINK_USB)
    static uint32_t last = 0;
    if (millis() - last >= 1000) {                          /* one status line per second on USB */
        last = millis();
        Serial.printf("m1 state %d fault %d rpm %.0f power %.0f top %.0f cmds %lu crc %lu old %lu lost-pulses %lu\n",
                      (int)g_ctrl.state, (int)g_ctrl.fault, g_ctrl.rpm_meas, g_ctrl.out.bottom_pm, g_ctrl.out.top_pm,
                      (unsigned long)g_ctrl.n.cmds, (unsigned long)g_ctrl.n.crc_errors,
                      (unsigned long)g_ctrl.n.old_frames, (unsigned long)g_pulse_lost);
    }
#endif
    delay(10);
}
