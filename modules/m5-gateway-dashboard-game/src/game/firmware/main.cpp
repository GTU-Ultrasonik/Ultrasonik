/*
 * M5 game board firmware (zone game, contract 1.1.0): connects the hardware-free game logic
 * (core/game_core) to the pins. All rules live in the core; this file only reads, writes
 * and draws.
 *
 *   UART2  : game_in from the control board (M3); game_out back with the knob value
 *   GPIO   : two buttons, potentiometer, buzzer, 7 WS2812 strips of 8 (a pin each, or one chain)
 *   USB    : a one-line status every second for the person watching (115200)
 *
 * game_out is sent at once on every event (phase, zone, in-zone, score, knob change) and at
 * least every 33 ms. With GAME_SOLO (build esp32_solo) there is no control board: the board
 * simulates the blower and the ball from the knob and shows the ball beside the strips, so
 * the game can be played on the bench.
 */
#include <Adafruit_NeoPixel.h>
#include <Arduino.h>
#include <esp_system.h>

#include "game_config.h"
#include "game_core.h"
#include "ultrasonik_contract.h"

static HardwareSerial m3_link(2); /* to the control board */

/* ---- LED output: one pin per strip (GAME_LED_PINS_TOP_FIRST) or one chain (GAME_PIN_LED) ---- */
#ifdef GAME_LED_PINS_TOP_FIRST
static const uint8_t led_pins_top_first[GAME_STRIPS] = GAME_LED_PINS_TOP_FIRST;
static Adafruit_NeoPixel *leds[GAME_STRIPS]; /* index = strip, 0 = lowest */

static void led_begin()
{
    for (unsigned s = 0; s < GAME_STRIPS; s++) {
        leds[s] = new Adafruit_NeoPixel(GAME_STRIP_LEDS, led_pins_top_first[GAME_STRIPS - 1 - s], NEO_GRB + NEO_KHZ800);
        leds[s]->begin();
    }
}
static void led_brightness(uint8_t b)
{
    for (unsigned s = 0; s < GAME_STRIPS; s++) leds[s]->setBrightness(b);
}
static void led_set(unsigned s, unsigned l, uint8_t r, uint8_t g, uint8_t b) { leds[s]->setPixelColor(l, r, g, b); }
static void led_clear()
{
    for (unsigned s = 0; s < GAME_STRIPS; s++) leds[s]->clear();
}
static void led_show()
{
    for (unsigned s = 0; s < GAME_STRIPS; s++) leds[s]->show(); /* 8 LEDs: about 0.25 ms each */
}
#else
static Adafruit_NeoPixel strip(GAME_STRIPS * GAME_STRIP_LEDS, GAME_PIN_LED, NEO_GRB + NEO_KHZ800);

static void led_begin() { strip.begin(); }
static void led_brightness(uint8_t b) { strip.setBrightness(b); }
static void led_set(unsigned s, unsigned l, uint8_t r, uint8_t g, uint8_t b)
{
    int i = game_led_index(s, l, GAME_LED_TOP_FIRST != 0, GAME_LED_SERPENTINE != 0);
    if (i >= 0) strip.setPixelColor((uint16_t)i, r, g, b);
}
static void led_clear() { strip.clear(); }
static void led_show() { strip.show(); /* about 1.7 ms; UART bytes wait in the hardware FIFO meanwhile */ }
#endif

static game_t game;
static uc_decoder_t decoder;
static uc_seq_track_t track;   /* control board's session and sequence numbers */
static uint32_t session;       /* this board's random session id, new at every start */
static uint32_t seq;
static uint32_t last_out, last_draw, last_log, last_knob;
static uint32_t frames_in, frames_old, frames_bad_len;
static float knob_f;           /* filtered knob 0..1000 */

static void send_game_out()
{
    uc_game_out_t o;
    uint8_t payload[UC_GAME_OUT_LEN];
    uint8_t frame[UC_MAX_FRAME];
    game_make_out(&game, &o);
    size_t n = uc_encode_frame(frame, UC_GAME_OUT, session, seq++, payload, uc_pack_game_out(payload, &o));
    m3_link.write(frame, n);
}

static void read_knob(uint32_t now)
{
    if (now - last_knob < 10u) return;
    last_knob = now;
    int32_t raw = 0;
    for (int i = 0; i < 4; i++) raw += analogRead(GAME_PIN_KNOB);
    raw /= 4;
    float pm = (float)(raw - GAME_KNOB_RAW_LO) * 1000.0f / (float)(GAME_KNOB_RAW_HI - GAME_KNOB_RAW_LO);
    if (pm < 0.0f) pm = 0.0f;
    if (pm > 1000.0f) pm = 1000.0f;
    knob_f += (pm - knob_f) * GAME_KNOB_SMOOTH;
    game_set_knob(&game, (uint16_t)(knob_f + 0.5f));
}

#if defined(GAME_SOLO) && GAME_SOLO
/* Bench stand-in for M3 and the rig: the knob drives a simulated blower and ball
 * (same model as standins/control_board_script.py). */
static float sim_blower, sim_h = 20.0f, sim_v;
static uint32_t sim_last, sim_last_in;

static void simulate(uint32_t now)
{
    float dt = (float)(now - sim_last) / 1000.0f;
    sim_last = now;
    if (dt <= 0.0f || dt > 0.1f) dt = 0.001f;
    uc_game_out_t o;
    game_make_out(&game, &o);
    sim_blower += ((float)o.knob_pm - sim_blower) * (dt / 0.15f > 1.0f ? 1.0f : dt / 0.15f);
    float r = sim_blower / 500.0f;
    sim_v += (9810.0f * (r * r - 1.0f) * 0.08f - 3.0f * sim_v) * dt;
    sim_h += sim_v * dt;
    if (sim_h < 20.0f) { sim_h = 20.0f; if (sim_v < 0.0f) sim_v = 0.0f; }
    if (sim_h > 950.0f) { sim_h = 950.0f; if (sim_v > 0.0f) sim_v = 0.0f; }
    if (now - sim_last_in >= 33u) {
        sim_last_in = now;
        uc_game_in_t m;
        m.ball_mm = (int16_t)sim_h;
        m.range_lo_mm = 100;
        m.range_hi_mm = 700;
        m.game_enabled = 1;
        m.obstacle_speed = 3;
        game_on_game_in(&game, &m, now);
    }
}
#else
static void read_link(uint32_t now)
{
    uc_frame_t f;
    while (m3_link.available() > 0) {
        bool got = uc_decoder_feed(&decoder, (uint8_t)m3_link.read(), &f);
        while (got) {
            if (f.type == UC_GAME_IN) {
                uc_game_in_t m;
                if (!uc_unpack_game_in(f.payload, f.len, &m)) {
                    frames_bad_len++;
                } else if (uc_seq_accept(&track, f.session, f.seq) == UC_SEQ_OLD) {
                    frames_old++; /* repeated or old: never refreshes the pause timer */
                } else {
                    frames_in++;
                    game_on_game_in(&game, &m, now);
                }
            }
            got = uc_decoder_poll(&decoder, &f);
        }
    }
}
#endif

static uint32_t colour(uint8_t px)
{
    switch (px) {
    case GAME_PX_TARGET: return Adafruit_NeoPixel::Color(GAME_RGB_TARGET);
    case GAME_PX_HELD: return Adafruit_NeoPixel::Color(GAME_RGB_HELD);
    case GAME_PX_DIM: return Adafruit_NeoPixel::Color(GAME_RGB_DIM);
    case GAME_PX_COUNT: return Adafruit_NeoPixel::Color(GAME_RGB_COUNT);
    case GAME_PX_OVER: return Adafruit_NeoPixel::Color(GAME_RGB_OVER);
    default: return 0;
    }
}

static void draw(uint32_t now)
{
    uint8_t px[GAME_STRIPS][GAME_STRIP_LEDS];
    game_render(&game, now, px);
#if defined(GAME_SOLO) && GAME_SOLO
    /* no tube on the bench: the last LED of the two strips around the ball shows where it is */
    if (game.ball_mm != UC_BALL_INVALID)
        for (unsigned z = 0; z < GAME_ZONES; z++)
            if (game_inside(&game, z, game.ball_mm, false)) {
                px[z][GAME_STRIP_LEDS - 1] = 0xFF;
                px[z + 1][GAME_STRIP_LEDS - 1] = 0xFF;
            }
#endif
    /* colours of every LED, then the brightness that keeps the LEDs within the USB budget
     * (CR-M1-04: the game board runs from the laptop's USB) */
    static uint8_t rgb[GAME_STRIPS * GAME_STRIP_LEDS][3];
    for (unsigned s = 0; s < GAME_STRIPS; s++)
        for (unsigned l = 0; l < GAME_STRIP_LEDS; l++) {
            uint32_t c = px[s][l] == 0xFF ? Adafruit_NeoPixel::Color(GAME_RGB_BALL) : colour(px[s][l]);
            uint8_t *p = rgb[s * GAME_STRIP_LEDS + l];
            p[0] = (uint8_t)(c >> 16);
            p[1] = (uint8_t)(c >> 8);
            p[2] = (uint8_t)c;
        }
    /* setBrightness before setting the pixels: every pixel is written again each frame */
    led_brightness(game_led_brightness((const uint8_t(*)[3])rgb, GAME_STRIPS * GAME_STRIP_LEDS,
                                       GAME_LED_BRIGHTNESS, GAME_LED_BUDGET_MA));
    for (unsigned s = 0; s < GAME_STRIPS; s++)
        for (unsigned l = 0; l < GAME_STRIP_LEDS; l++) {
            const uint8_t *p = rgb[s * GAME_STRIP_LEDS + l];
            led_set(s, l, p[0], p[1], p[2]);
        }
    led_show();
}

/* Wiring check at power-up: the strips light one by one from the bottom to the top. */
static void self_test()
{
    for (unsigned s = 0; s < GAME_STRIPS; s++) {
        led_clear();
        for (unsigned l = 0; l < GAME_STRIP_LEDS; l++) led_set(s, l, 0, 0, (uint8_t)(20 + 30 * s));
        led_show();
        delay(150);
    }
    led_clear();
    led_show();
}

void setup()
{
    pinMode(GAME_PIN_BUZZER, OUTPUT);
    digitalWrite(GAME_PIN_BUZZER, LOW);
    pinMode(GAME_PIN_A, INPUT_PULLUP);
    pinMode(GAME_PIN_B, INPUT_PULLUP);
    analogReadResolution(12);
    Serial.begin(115200);
    m3_link.begin(GAME_BAUD, SERIAL_8N1, GAME_PIN_RX, GAME_PIN_TX);
    led_begin();
    led_brightness(GAME_LED_BRIGHTNESS);
    self_test();
    session = esp_random();
    seq = 0;
    uc_decoder_init(&decoder);
    track.have = false;
    game_cfg_t cfg;
    game_cfg_default(&cfg);
#if GAME_FIXED_STRIPS
    const int16_t mm[GAME_STRIPS] = GAME_STRIP_MM;
    cfg.fixed_strips = true;
    for (unsigned i = 0; i < GAME_STRIPS; i++) cfg.strip_mm[i] = mm[i];
#endif
    game_init(&game, &cfg, esp_random(), millis());
    Serial.printf("game board (zone game): session %08lx%s\n", (unsigned long)session,
#if defined(GAME_SOLO) && GAME_SOLO
                  ", solo: simulated ball, no control board"
#else
                  ""
#endif
    );
}

void loop()
{
    uint32_t now = millis();
#if defined(GAME_SOLO) && GAME_SOLO
    simulate(now);
#else
    read_link(now);
#endif
    read_knob(now);
    game_buttons(&game, digitalRead(GAME_PIN_A) == LOW, digitalRead(GAME_PIN_B) == LOW, now);
    if (game_tick(&game, now) || now - last_out >= 33u) {
        send_game_out();
        last_out = now;
    }
    digitalWrite(GAME_PIN_BUZZER, game_buzzer_on(&game, now) ? HIGH : LOW);
    if (now - last_draw >= 20u) {
        last_draw = now;
        draw(now);
    }
    if (now - last_log >= 1000u) {
        last_log = now;
        static const char *phases[] = {"waiting", "countdown", "playing", "paused", "over"};
        Serial.printf("phase=%s score=%u zone=%u in_zone=%d left=%lus knob=%u ball=%d mm in=%lu old=%lu crc_err=%lu\n",
                      game.phase < 5 ? phases[game.phase] : "?", game.score, game.zone + 1, game.in_zone ? 1 : 0,
                      (unsigned long)(game.left_ms / 1000u), game.knob_pm, (int)game.ball_mm,
                      (unsigned long)frames_in, (unsigned long)frames_old, (unsigned long)decoder.crc_errors);
    }
}
