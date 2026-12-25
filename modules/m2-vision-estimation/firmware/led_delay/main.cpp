// The LED of the camera delay test: `m2 bench delay` switches it over USB and watches it with the camera.
//
//   GPIO 4 -> 330 ohm -> long leg of the LED, short leg -> GND
//   GPIO 2 is switched too: many boards have a small LED there.
//
// Serial, 115200: '1' = on, '0' = off, both answered with the same character as soon as the pin has
// switched; '?' is answered with 'r'.
#include <Arduino.h>

static const int PINS[] = {4, 2};

void setup() {
    for (int pin : PINS) {
        pinMode(pin, OUTPUT);
        digitalWrite(pin, LOW);
    }
    Serial.begin(115200);
}

void loop() {
    if (!Serial.available())
        return;
    const int c = Serial.read();
    if (c == '0' || c == '1') {
        for (int pin : PINS)
            digitalWrite(pin, c == '1' ? HIGH : LOW);
        Serial.write(c);
    } else if (c == '?') {
        Serial.write('r');
    }
}
