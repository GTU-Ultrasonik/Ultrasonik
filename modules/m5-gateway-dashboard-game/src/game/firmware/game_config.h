/*
 * Game board pins and wiring (ESP32 DevKit, 30 pins) for the zone game. Change only this
 * file when the wiring changes. Pins avoid the boot-strapping pins (0, 2, 5, 12, 15) and the
 * flash pins (6-11). Full wiring table: modules/m5-gateway-dashboard-game/README.md.
 */
#ifndef GAME_CONFIG_H
#define GAME_CONFIG_H

/* Link to the control board (M3): UART2, 115200 8N1, 3.3 V on both sides.
 * RX2 <- control board TX, TX2 -> control board RX, and a common GND. */
#define GAME_PIN_RX 16
#define GAME_PIN_TX 17
#define GAME_BAUD 115200

/* Two buttons to GND, internal pull-ups: pressed = LOW. Either one starts a game.
 * (B was GPIO33 before the strips got a pin each; GPIO33 is now the lowest strip.) */
#define GAME_PIN_A 32
#define GAME_PIN_B 18

/* Potentiometer 10k: ends to 3.3 V and GND, wiper to an ADC1 pin. It sets the bottom blower. */
#define GAME_PIN_KNOB 34
#define GAME_KNOB_RAW_LO 100  /* ADC counts treated as 0 (the ADC is not linear near the rails) */
#define GAME_KNOB_RAW_HI 4000 /* ADC counts treated as 1000 */
#define GAME_KNOB_SMOOTH 0.2f /* 0..1, share of a new reading in the filtered value */

/* Active buzzer (TMB12A05, 5 V, ~30 mA) through a BC337: GPIO -> 220R -> base,
 * emitter to GND, collector to buzzer (-), buzzer (+) to 5 V. HIGH = sound. */
#define GAME_PIN_BUZZER 19 /* was GPIO25, now a strip */

/* Power (CR-M1-04): the game board and its LEDs run from the laptop's USB, like M3's board;
 * the blower supply's 5 V converter is not used. USB gives 500 mA: about 150 mA for the
 * ESP32 and at most 300 mA for the LEDs (GAME_LED_BUDGET_MA).
 * 7 WS2812 strips of 8 beside the tube, one strip per boundary.
 *
 * As built: every strip has its own data pin (GPIO -> DIN of the strip), listed from the top
 * strip down. The strips are not chained, so the direction inside a strip does not matter.
 * GPIO12 is a boot-strapping pin: if the board does not start or cannot be flashed with the
 * strips connected, move that strip to GPIO23 and change it here.
 * Remove GAME_LED_PINS_TOP_FIRST to use one chain on GAME_PIN_LED instead. */
#define GAME_LED_PINS_TOP_FIRST {13, 12, 14, 27, 26, 25, 33}
#define GAME_PIN_LED 13        /* chain only: GPIO -> 220R -> DIN of the first strip */
#define GAME_LED_TOP_FIRST 0   /* chain only: 1 if the chain starts at the top strip */
#define GAME_LED_SERPENTINE 0  /* chain only: 1 if every second strip in the chain runs the other way */
#define GAME_LED_BRIGHTNESS 64 /* 0-255: about 25 % (CR-M1-04, the board runs from the laptop's USB) */
#define GAME_LED_BUDGET_MA 300 /* LED current limit: brightness drops when more LEDs are lit (countdown, end) */

/* Strip heights. 0: the usable range in game_in is split into 6 equal zones.
 * 1: the measured heights of the strips (ball centre, mm, lowest first) below. */
#define GAME_FIXED_STRIPS 0
#define GAME_STRIP_MM {100, 200, 300, 400, 500, 600, 700}

/* Colours (R, G, B) */
#define GAME_RGB_TARGET 0, 170, 0  /* the two strips around the target zone */
#define GAME_RGB_HELD 0, 60, 255   /* hold time filling up */
#define GAME_RGB_DIM 10, 10, 10    /* waiting */
#define GAME_RGB_COUNT 255, 120, 0 /* countdown */
#define GAME_RGB_OVER 255, 0, 0    /* game over */
#define GAME_RGB_BALL 90, 90, 90   /* esp32_solo only: where the simulated ball is */

#endif
