/*
 * M5 game board firmware: connects the hardware-free game logic (core/game_core) to
 * the pins. All rules live in the core; this file only reads, writes and draws.
 *
 *   UART2  : game_in from the control board (M3), game_out back (contract frames)
 *   GPIO   : two buttons, buzzer, 7 x 8 WS2812 display
 *   USB    : a one-line status every second for the person watching (115200)
 *
 * game_out is sent at once on every event (press, hit, phase or score change) and at
 * least every 33 ms. With GAME_KNOB the potentiometer replaces the control board.
 */
#include <Adafruit_NeoPixel.h>
#include <Arduino.h>
#include <esp_system.h>

#include "game_config.h"
#include "game_core.h"
#include "ultrasonik_contract.h"

static HardwareSerial m3_link(2); /* to the control board */
static Adafruit_NeoPixel strip(GAME_COLS * GAME_LEVELS, GAME_PIN_LED, NEO_GRB + NEO_KHZ800);

static game_t game;
static uc_decoder_t decoder;
static uc_seq_track_t track;   /* control board's session and sequence numbers */
static uint32_t session;       /* this board's random session id, new at every start */
static uint32_t seq;
static uint32_t last_out, last_draw, last_log, last_knob;
static uint32_t frames_in, frames_old, frames_bad_len;

static void send_game_out()
{
    uc_game_out_t o;
    uint8_t payload[UC_GAME_OUT_LEN];
    uint8_t frame[UC_MAX_FRAME];
    game_make_out(&game, &o);
    size_t n = uc_encode_frame(frame, UC_GAME_OUT, session, seq++, payload, uc_pack_game_out(payload, &o));
    m3_link.write(frame, n);
}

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

#if defined(GAME_KNOB) && GAME_KNOB
/* Stand-in for the control board: the knob is the ball height, 100..900 mm. */
static void knob(uint32_t now)
{
    if (now - last_knob < 33u) return;
    last_knob = now;
    uc_game_in_t m;
    m.ball_mm = (int16_t)(100 + (int32_t)analogRead(GAME_PIN_KNOB) * 800 / 4095);
    m.range_lo_mm = 100;
    m.range_hi_mm = 900;
    m.game_enabled = 1;
    m.obstacle_speed = 3;
    game_on_game_in(&game, &m, now);
}
#endif

static uint32_t colour(uint8_t px)
{
    switch (px) {
    case GAME_PX_OBSTACLE: return Adafruit_NeoPixel::Color(GAME_RGB_OBSTACLE);
    case GAME_PX_BALL: return Adafruit_NeoPixel::Color(GAME_RGB_BALL);
    case GAME_PX_TARGET: return Adafruit_NeoPixel::Color(GAME_RGB_TARGET);
    case GAME_PX_DIM: return Adafruit_NeoPixel::Color(GAME_RGB_DIM);
    default: return 0;
    }
}

static void draw()
{
    uint8_t grid[GAME_LEVELS][GAME_COLS];
    game_render(&game, grid);
    for (unsigned lv = 0; lv < GAME_LEVELS; lv++)
        for (unsigned col = 1; col <= GAME_COLS; col++) {
            int i = game_led_index(col, lv, GAME_LED_FIRST_COL, GAME_LED_SERPENTINE != 0);
            if (i >= 0) strip.setPixelColor((uint16_t)i, colour(grid[lv][col - 1]));
        }
    strip.show(); /* about 1.7 ms; UART bytes wait in the hardware FIFO meanwhile */
}

/* Wiring check at power-up: each column lights bottom to top, in order 1..7. */
static void self_test()
{
    for (unsigned col = 1; col <= GAME_COLS; col++) {
        strip.clear();
        for (unsigned lv = 0; lv < GAME_LEVELS; lv++) {
            int i = game_led_index(col, lv, GAME_LED_FIRST_COL, GAME_LED_SERPENTINE != 0);
            strip.setPixelColor((uint16_t)i, Adafruit_NeoPixel::Color(0, 0, (uint8_t)(30 * (lv + 1))));
        }
        strip.show();
        delay(120);
    }
    strip.clear();
    strip.show();
}

void setup()
{
    pinMode(GAME_PIN_BUZZER, OUTPUT);
    digitalWrite(GAME_PIN_BUZZER, LOW);
    pinMode(GAME_PIN_UP, INPUT_PULLUP);
    pinMode(GAME_PIN_DOWN, INPUT_PULLUP);
    Serial.begin(115200);
    m3_link.begin(GAME_BAUD, SERIAL_8N1, GAME_PIN_RX, GAME_PIN_TX);
    strip.begin();
    strip.setBrightness(GAME_LED_BRIGHTNESS);
    self_test();
    session = esp_random();
    seq = 0;
    uc_decoder_init(&decoder);
    track.have = false;
    game_init(&game, NULL, esp_random(), millis());
    Serial.printf("game board: session %08lx%s\n", (unsigned long)session,
#if defined(GAME_KNOB) && GAME_KNOB
                  ", knob mode (no control board)"
#else
                  ""
#endif
    );
}

void loop()
{
    uint32_t now = millis();
#if defined(GAME_KNOB) && GAME_KNOB
    knob(now);
#else
    read_link(now);
#endif
    game_buttons(&game, digitalRead(GAME_PIN_UP) == LOW, digitalRead(GAME_PIN_DOWN) == LOW, now);
    if (game_tick(&game, now) || now - last_out >= 33u) {
        send_game_out();
        last_out = now;
    }
    digitalWrite(GAME_PIN_BUZZER, game_buzzer_on(&game, now) ? HIGH : LOW);
    if (now - last_draw >= 20u) {
        last_draw = now;
        draw();
    }
    if (now - last_log >= 1000u) {
        last_log = now;
        static const char *phases[] = {"waiting", "countdown", "playing", "paused", "over"};
        Serial.printf("phase=%s score=%u target=%u ball_level=%d in=%lu old=%lu crc_err=%lu presses=%lu/%lu\n",
                      game.phase < 5 ? phases[game.phase] : "?", game.score, game.target_level + 1,
                      game.ball_level + 1, (unsigned long)frames_in, (unsigned long)frames_old,
                      (unsigned long)decoder.crc_errors, (unsigned long)game.up.presses,
                      (unsigned long)game.down.presses);
    }
}
