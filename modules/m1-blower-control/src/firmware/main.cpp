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
 */
#include <Arduino.h>
#include <esp_random.h>
#include <esp_timer.h>

extern "C" {
#include "m1_blower_sim.h"
#include "m1_contract.h"
#include "m1_ctrl.h"
#include "m1_limits.h"
}
#include "m1_pins.h"

#ifdef M1_SIM_BLOWER
#define M3_LINK Serial
#else
#define M3_LINK Serial2
#endif

static m1_ctrl_t g_ctrl;

/* ---- speed pulses: ISR -> ring buffer -> control task ---- */
#define PULSE_RING 64u
static volatile uint32_t g_pulse_t[PULSE_RING];
static volatile uint32_t g_pulse_w, g_pulse_r, g_pulse_lost;

#ifndef M1_SIM_BLOWER
static void IRAM_ATTR tach_isr()
{
    uint32_t w = g_pulse_w;
    if (w - g_pulse_r >= PULSE_RING) {
        g_pulse_lost = g_pulse_lost + 1;
        return;
    }
    g_pulse_t[w % PULSE_RING] = (uint32_t)esp_timer_get_time();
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

static void write_outputs(const m1_outputs_t &o)
{
    const uint32_t full = (1u << PWM_BITS) - 1u;
    ledcWrite(PWM_CH_BOTTOM, o.bottom_enable ? (uint32_t)(o.bottom_pm * full / 1000.0f + 0.5f) : 0u);
    ledcWrite(PWM_CH_TOP, o.top_enable ? (uint32_t)(o.top_pm * full / 1000.0f + 0.5f) : 0u);
    digitalWrite(PIN_BOTTOM_EN, o.bottom_enable ? HIGH : LOW);
    digitalWrite(PIN_TOP_EN, o.top_enable ? HIGH : LOW);
    digitalWrite(PIN_HEARTBEAT, o.heartbeat ? HIGH : LOW);
}

static void control_task(void *)
{
    TickType_t wake = xTaskGetTickCount();
    uint8_t rx[256], frame[CT_MAX_FRAME];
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
        int n = M3_LINK.available();
        while (n > 0) {
            int k = M3_LINK.readBytes(rx, n > (int)sizeof rx ? sizeof rx : (size_t)n);
            if (k <= 0) break;
            m1_ctrl_rx(&g_ctrl, rx, (uint32_t)k, t);
            n -= k;
        }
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
        if (len && M3_LINK.availableForWrite() >= (int)len) M3_LINK.write(frame, len);
    }
}

void setup()
{
    /* outputs off before anything else (the driver board also defaults to off) */
    pinMode(PIN_BOTTOM_EN, OUTPUT);
    pinMode(PIN_TOP_EN, OUTPUT);
    pinMode(PIN_HEARTBEAT, OUTPUT);
    digitalWrite(PIN_BOTTOM_EN, LOW);
    digitalWrite(PIN_TOP_EN, LOW);
    digitalWrite(PIN_HEARTBEAT, LOW);
    ledcSetup(PWM_CH_BOTTOM, PWM_FREQ_HZ, PWM_BITS);
    ledcSetup(PWM_CH_TOP, PWM_FREQ_HZ, PWM_BITS);
    ledcAttachPin(PIN_BOTTOM_PWM, PWM_CH_BOTTOM);
    ledcAttachPin(PIN_TOP_PWM, PWM_CH_TOP);
    ledcWrite(PWM_CH_BOTTOM, 0);
    ledcWrite(PWM_CH_TOP, 0);

#ifdef M1_SIM_BLOWER
    Serial.begin(M3_BAUD);
    m1_sim_init(&g_sim);
#else
    Serial.begin(115200);                                   /* USB: diagnostics only */
    Serial2.begin(M3_BAUD, SERIAL_8N1, PIN_M3_RX, PIN_M3_TX);
    pinMode(PIN_TACH, INPUT);
    pinMode(PIN_ESTOP, INPUT);
    attachInterrupt(digitalPinToInterrupt(PIN_TACH), tach_isr, FALLING);
#endif
    M3_LINK.setTimeout(0);
    uint32_t session = esp_random();
    if (!session) session = 1;
    m1_ctrl_init(&g_ctrl, session, now_us());
    xTaskCreatePinnedToCore(control_task, "m1_ctrl", 8192, NULL, configMAX_PRIORITIES - 2, NULL, 1);
}

void loop()
{
#ifndef M1_SIM_BLOWER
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
