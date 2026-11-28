// Per-light receiver for the Arduino Mega (TEMPLATE, not tested on hardware).
//
// The ESP32 sends one text line per light:   L<dataPin> <firstPixel> <count> <RRGGBB>\n
//   e.g.  L26 12 5 FF8800   -> on the strip whose data pin is 26, pixels 12..16 become orange.
// The "Room" tab in web/index.html builds these from the light-to-pin mapping you set there.
//
// IMPORTANT: this is NOT a replacement for the program that is on the Mega today. The original source
// was not recovered (see recovered/FINDINGS.md), so its animations and the bell-schedule colors cannot be
// copied in. This file only shows the receiving side. To use it, paste the parts marked "PER-LIGHT" into
// a sketch that also contains the modes you need, or run it on its own for testing with solid colors only
// (letters a s p o q below).
//
// UNCONFIRMED: the strips are assumed to be data+clock pixels (APA102 / "DotStar"), because the old program
// uses pin pairs (26/27, 32/33, 38/39, 44/45, 50/51). If they are 1-wire WS2812 strips, switch to
// Adafruit_NeoPixel and ignore the clock pin. Edit OUTS to match the real wiring and strip lengths.
#include <Adafruit_DotStar.h>

struct Out { uint8_t data, clock; uint16_t pixels; Adafruit_DotStar* strip; };
Out OUTS[] = {            // data pin, clock pin, number of pixels on that strip
  {26, 27, 60, nullptr},
  {32, 33, 60, nullptr},
  {38, 39, 60, nullptr},
  {44, 45, 60, nullptr},
  {50, 51, 60, nullptr},
};
const uint8_t N_OUTS = sizeof(OUTS) / sizeof(OUTS[0]);

void fillAll(uint32_t rgb) {
  for (uint8_t o = 0; o < N_OUTS; o++) {
    for (uint16_t i = 0; i < OUTS[o].pixels; i++) OUTS[o].strip->setPixelColor(i, rgb);
    OUTS[o].strip->show();
  }
}

// ---- PER-LIGHT: handle one "L<dataPin> <start> <count> <RRGGBB>" line ----
void handleLightLine(const char* line) {
  int pin, start, count; unsigned rgb;
  if (sscanf(line, "L%d %d %d %6x", &pin, &start, &count, &rgb) != 4) return;
  for (uint8_t o = 0; o < N_OUTS; o++) {
    if (OUTS[o].data != pin) continue;
    int end = min((int)OUTS[o].pixels, start + count);
    for (int i = max(0, start); i < end; i++) OUTS[o].strip->setPixelColor(i, rgb);
    OUTS[o].strip->show();
    return;
  }
}

void setup() {
  Serial.begin(9600);   // pin 0 (RX0) is wired to the ESP32
  for (uint8_t o = 0; o < N_OUTS; o++) {
    OUTS[o].strip = new Adafruit_DotStar(OUTS[o].pixels, OUTS[o].data, OUTS[o].clock, DOTSTAR_BGR);
    OUTS[o].strip->begin();
  }
  fillAll(0);
}

void loop() {
  static char line[40]; static uint8_t n = 0; static bool inLine = false;
  while (Serial.available()) {
    char c = Serial.read();
    if (!inLine) {
      if (c == 'L') { inLine = true; n = 0; line[n++] = c; continue; }
      // Single-letter modes (solid colors only in this template)
      if (c == 'q') fillAll(0);
      else if (c == 'a') fillAll(0xFF0000);
      else if (c == 's') fillAll(0x00FF00);
      else if (c == 'p') fillAll(0x0000FF);
      else if (c == 'o') fillAll(0xFFFFFF);
    } else if (c == '\n') {
      line[n] = 0; inLine = false; handleLightLine(line);
    } else if (n < sizeof(line) - 1) {
      line[n++] = c;
    } else {
      inLine = false;   // overlong line: drop it
    }
  }
}
