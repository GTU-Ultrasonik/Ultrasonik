/*
 * Game board pins and wiring (ESP32 DevKit, 30 pins). Change only this file when
 * the wiring changes. Pins avoid the boot-strapping pins (0, 2, 5, 12, 15) and the
 * flash pins (6-11). Full wiring table: modules/m5-gateway-dashboard-game/README.md.
 */
#ifndef GAME_CONFIG_H
#define GAME_CONFIG_H

/* Link to the control board (M3): UART2, 115200 8N1, 3.3 V on both sides.
 * RX2 <- control board TX, TX2 -> control board RX, and a common GND. */
#define GAME_PIN_RX 16
#define GAME_PIN_TX 17
#define GAME_BAUD 115200

/* Buttons to GND, internal pull-ups: pressed = LOW. */
#define GAME_PIN_UP 32
#define GAME_PIN_DOWN 33

/* Active buzzer (TMB12A05, 5 V, ~30 mA) through a BC337: GPIO -> 220R -> base,
 * emitter to GND, collector to buzzer (-), buzzer (+) to 5 V. HIGH = sound. */
#define GAME_PIN_BUZZER 25

/* LED display: 7 WS2812 strips of 8, one strip per column, chained.
 * GPIO -> 220R -> DIN of the first strip; 470 uF across 5 V / GND at the first strip. */
#define GAME_PIN_LED 13
#define GAME_LED_FIRST_COL 1   /* the first strip in the chain is column 1 (next to the tube); else 7 */
#define GAME_LED_SERPENTINE 0  /* 1 if every second strip is mounted with DIN at the top */
#define GAME_LED_BRIGHTNESS 40 /* 0-255; keeps the current low (a few LEDs lit at a time) */

/* 10k potentiometer (esp32_knob build): ends to 3.3 V and GND, wiper to an ADC1 pin. */
#define GAME_PIN_KNOB 34

/* Colours (R, G, B) */
#define GAME_RGB_OBSTACLE 255, 0, 0
#define GAME_RGB_BALL 0, 80, 255
#define GAME_RGB_TARGET 0, 160, 0
#define GAME_RGB_DIM 12, 12, 12

#endif
