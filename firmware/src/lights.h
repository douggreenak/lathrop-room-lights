// Light output. The existing, working Arduino Mega keeps driving the lights; the ESP32 just sends it
// the same single-letter commands the Raspberry Pi used to (9600 baud, 8N1).
//
// Wiring: ESP32 GPIO25 -> Mega pin 0 (RX0), and a shared GND. 3.3 V logic is read as HIGH by the
// Mega's 5 V input, so no level shifter is needed in this direction. Nothing goes back from the Mega.
// Unplug the Mega's USB cable from any computer while the ESP32 is connected to pin 0.
#pragma once
#include <Arduino.h>

static const int MEGA_TX_PIN = 25;
static const int MEGA_RX_PIN = 26;                       // unused, but the UART needs a pin
static const uint32_t MEGA_REFRESH_MS = 10UL * 60000UL;  // re-send occasionally in case the Mega was power-cycled

inline void lightsBegin() { Serial2.begin(9600, SERIAL_8N1, MEGA_RX_PIN, MEGA_TX_PIN); }

// Only sends when the letter changes (every byte makes the Mega blink its control pins for 10 ms),
// plus a rare refresh.
inline void lightsShow(char letter) {
  static char last = 0;
  static uint32_t lastSend = 0;
  // Rainbow modes restart their animation when the letter is received again, so never refresh those.
  bool animated = (letter == 'u' || letter == 'y');
  if (letter != last || (!animated && millis() - lastSend >= MEGA_REFRESH_MS)) {
    Serial2.write((uint8_t)letter);
    last = letter;
    lastSend = millis();
  }
}

// Per-light frame for the per-light Mega sketch (mega/lathrop_lights). Never sent unless the web page
// turned per-light output on, because the original Mega program would read these bytes as mode letters.
inline void lightsSendFrame(const char* frame, int len) { Serial2.write((const uint8_t*)frame, len); }
