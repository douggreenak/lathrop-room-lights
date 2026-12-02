// Lathrop Room Lights: Arduino Mega 2560 program.
//
// Rebuilt from the program that was on the Mega (read out with avrdude, then disassembled: see
// recovered/FINDINGS.md). The behavior of each mode letter below was read from that machine code, so the
// colors, patterns and timings match the original. Things that are NOT reconstructed are marked TODO.
//
// Hardware (all read from the original program):
//   7 NeoPixel strips (GRB, 800 kHz) on Mega pins 2, 4, 6, 8, 9, 11, 13. 120 pixels each (119 on pin 11).
//   Serial at 9600 baud on pin 0 (RX0): single-letter commands from the ESP32 (it replaced the Raspberry Pi).
//   Pins 22, 26, 27, 32, 33, 38, 39, 44, 45, 50, 51 are outputs the original drove (see updateOutputs()).
//   Pins A6, A8, A10 (60, 62, 64) are inputs; the original only used them in the sound-reactive modes k, l, m.
//
// NEW compared with the original: the per-light line   L<dataPin> <firstPixel> <count> <RRGGBB>\n
//   e.g.  L2 12 5 FF8800  -> on the strip whose data pin is 2, pixels 12..16 turn orange.
//   The Room tab of the web page sends these. Plain letters work exactly as before.
#include <Adafruit_NeoPixel.h>

const uint8_t  NSTRIPS = 7;
const uint8_t  PINS[NSTRIPS]   = {2, 4, 6, 8, 9, 11, 13};
const uint16_t COUNTS[NSTRIPS] = {120, 120, 120, 120, 120, 119, 120};
const uint16_t N = 120;               // length the original used for every effect

Adafruit_NeoPixel strips[NSTRIPS] = {
  Adafruit_NeoPixel(120, 2,  NEO_GRB + NEO_KHZ800),
  Adafruit_NeoPixel(120, 4,  NEO_GRB + NEO_KHZ800),
  Adafruit_NeoPixel(120, 6,  NEO_GRB + NEO_KHZ800),
  Adafruit_NeoPixel(120, 8,  NEO_GRB + NEO_KHZ800),
  Adafruit_NeoPixel(120, 9,  NEO_GRB + NEO_KHZ800),
  Adafruit_NeoPixel(119, 11, NEO_GRB + NEO_KHZ800),
  Adafruit_NeoPixel(120, 13, NEO_GRB + NEO_KHZ800),
};

const uint32_t RED = 0xFF0000, GREEN = 0x00FF00, BLUE = 0x0000FF, WHITE = 0xFFFFFF;
const uint32_t PURPLE = 0xFF00B4;     // the school purple the original used
const uint32_t AMBER  = 0xFFB400;     // yellow warning
const uint32_t MAGENTA = 0xFF00FF, YELLOW = 0xFFFF00, GOLD = 0xFFBE00;

// ---- helpers (names in comments are the original's functions) ----
static bool incoming() { return Serial.available() > 0; }

static void showAll() { for (uint8_t s = 0; s < NSTRIPS; s++) strips[s].show(); }

// Set pixel i on every strip.
static void setAll(uint16_t i, uint32_t c) { for (uint8_t s = 0; s < NSTRIPS; s++) strips[s].setPixelColor(i, c); }

static void clearAll() { for (uint16_t i = 0; i < N; i++) setAll(i, 0); }

// Classic color wheel: 0..255 around the rainbow.
static uint32_t Wheel(uint8_t pos) {
  pos = 255 - pos;
  if (pos < 85)  return Adafruit_NeoPixel::Color(255 - pos * 3, 0, pos * 3);
  if (pos < 170) { pos -= 85;  return Adafruit_NeoPixel::Color(0, pos * 3, 255 - pos * 3); }
  pos -= 170;    return Adafruit_NeoPixel::Color(pos * 3, 255 - pos * 3, 0);
}

// Color wipe: fills pixel by pixel on every strip, showing after each pixel.   (original 0xFDE)
static void wipe(uint32_t c) {
  if (incoming()) return;
  for (uint16_t i = 0; i < N; i++) { setAll(i, c); showAll(); }
}

// Whole strip in color `a`, with a 20-pixel band in the middle in color `b`.   (original 0xDA0)
static void band(uint32_t a, uint32_t b) {
  if (incoming()) return;
  uint16_t lo = N / 2 - 10, hi = N / 2 + 10;
  for (uint16_t i = 0; i < lo; i++) setAll(i, a);
  for (uint16_t i = lo; i < hi; i++) setAll(i, b);
  for (uint16_t i = hi; i < N; i++) setAll(i, a);
  showAll();
}

// Checkerboard of n blocks along the strips, neighbouring strips swapped; holds until a byte arrives.   (original 0xE4E)
static void chase(uint16_t n, uint32_t a, uint32_t b) {
  while (!incoming()) {
    uint16_t seg = N / n;
    for (uint16_t j = 0; j < n; j++) {
      for (uint16_t i = j * seg; i < j * seg + seg; i++)
        for (uint8_t s = 0; s < NSTRIPS; s++)
          strips[s].setPixelColor(i, ((s + j) & 1) == 0 ? a : b);
    }
    showAll();
  }
}

// Short streaks sweeping along all strips: three lit pixels every 20 pixels.
static void streaks(uint32_t c, bool down, uint16_t pause) {
  while (!incoming()) {
    for (uint16_t i = 0; i < N; i++) {
      clearAll();
      for (uint16_t k = 0; k < N / 20; k++) {
        int base = down ? (int)N - (int)i + 20 * k : (int)i + 20 * k;
        for (uint8_t d = 0; d < 3; d++) setAll(base + d, c);
      }
      showAll();
      delay(pause);
    }
  }
}

// The rainbow phase is kept between runs: if the same mode is sent again (the ESP32's periodic refresh),
// the rainbow carries on from where it was instead of restarting at phase 0 (which showed as a color jump).
static uint16_t cyclePhase = 0, sweepPhase = 0;

static void rainbowCycle() {            // mode u: the whole rainbow spread along the strip, slowly turning
  while (!incoming()) {
    for (uint16_t i = 0; i < N; i++) setAll(i, Wheel(((i * 256 / N) + cyclePhase) & 255));
    showAll();
    cyclePhase = (cyclePhase + 1) & 255;
    delay(20);
  }
}

static void rainbowSweep() {            // mode y: the rainbow shifting along the strip
  while (!incoming()) {
    for (uint16_t i = 0; i < N; i++) setAll(i, Wheel((i + sweepPhase) & 255));
    showAll();
    sweepPhase = (sweepPhase + 1) & 255;
    delay(20);
  }
}

static void lathrop() {                 // mode g: purple and gold stripes, lower half swapped
  while (!incoming()) {
    for (uint16_t i = 0; i < N; i++) for (uint8_t s = 0; s < NSTRIPS; s++) strips[s].setPixelColor(i, (s & 1) ? YELLOW : MAGENTA);
    for (uint16_t i = 0; i < N / 2; i++) for (uint8_t s = 0; s < NSTRIPS; s++) strips[s].setPixelColor(i, (s & 1) ? MAGENTA : YELLOW);
    showAll();
  }
}

// ---- the original's output pins (it wrote these around every command; purpose unknown) ----
static void updateOutputs() {
  digitalWrite(27, LOW);  digitalWrite(26, HIGH);
  digitalWrite(33, LOW);  digitalWrite(32, HIGH);
  digitalWrite(38, LOW);  digitalWrite(39, HIGH);
  digitalWrite(44, LOW);  digitalWrite(45, HIGH);
  digitalWrite(51, LOW);  digitalWrite(50, HIGH);
}
static void commandPulse() {
  digitalWrite(22, HIGH);
  digitalWrite(26, HIGH); digitalWrite(27, LOW);
  digitalWrite(33, HIGH); digitalWrite(32, LOW);
  digitalWrite(39, HIGH); digitalWrite(38, LOW);
  digitalWrite(44, HIGH); digitalWrite(45, LOW);
  digitalWrite(50, HIGH); digitalWrite(51, LOW);
  digitalWrite(22, LOW);
  digitalWrite(27, LOW); digitalWrite(26, LOW); digitalWrite(32, LOW); digitalWrite(33, LOW);
  digitalWrite(38, LOW); digitalWrite(39, LOW); digitalWrite(45, LOW); digitalWrite(44, LOW);
  digitalWrite(51, LOW); digitalWrite(50, LOW);
}

// ---- per-light line from the ESP32:  L<dataPin> <first> <count> <RRGGBB> ----
static void handleLightLine() {
  char line[40]; uint8_t n = 0;
  unsigned long t0 = millis();
  while (millis() - t0 < 200) {
    if (!Serial.available()) continue;
    char c = Serial.read();
    if (c == '\n') break;
    if (n < sizeof(line) - 1) line[n++] = c;
  }
  line[n] = 0;
  int pin, first, count; unsigned long rgb;
  if (sscanf(line, "%d %d %d %lx", &pin, &first, &count, &rgb) != 4) return;
  for (uint8_t s = 0; s < NSTRIPS; s++) {
    if (PINS[s] != pin) continue;
    int end = min((int)COUNTS[s], first + count);
    for (int i = max(0, first); i < end; i++) strips[s].setPixelColor(i, rgb);
    strips[s].show();
    return;
  }
}

static void runMode(char m) {
  switch (m) {
    case 'q': wipe(0); break;                          // off
    case 'a': wipe(RED); break;
    case 's': wipe(GREEN); break;
    case 'p': wipe(BLUE); break;
    case 'd': case 'o': wipe(WHITE); break;            // "Yellow" in the old app, but it was always white
    case 'i': wipe(PURPLE); break;
    case 'w': band(PURPLE, GREEN); break;              // normal: purple with a green band
    case 'e': band(PURPLE, RED); break;                // no pass: purple with a red band
    case 'r': band(AMBER, RED); break;                 // yellow warning
    case 't': band(RED, RED); break;                   // red warning
    case 'f': chase(4, MAGENTA, YELLOW); break;
    case 'g': lathrop(); break;
    case 'h': chase(2, GOLD, MAGENTA); delay(2000); chase(2, MAGENTA, GOLD); delay(2000); break;
    case 'j': chase(3, RED, GREEN); delay(1000); chase(3, GREEN, RED); delay(1000); break;   // Christmas
    case 'u': rainbowCycle(); break;
    case 'y': rainbowSweep(); break;
    case 'b': streaks(BLUE, true, 1); break;           // rain
    case 'x': streaks(WHITE, true, 30); break;         // snow
    case 'v': streaks(0xFF3200, false, 5); break;      // fire
    case 'k': case 'l': case 'm':
      // TODO: the original's sound-reactive modes (they read A6/A8/A10 and use floating-point smoothing).
      // Not reconstructed yet; the Mega ignores these letters for now.
      break;
    default: break;                                    // c, n and anything else: ignored, as before
  }
}

void setup() {
  Serial.begin(9600);
  pinMode(22, OUTPUT);
  pinMode(64, INPUT); pinMode(62, INPUT); pinMode(60, INPUT);
  const uint8_t outs[] = {26, 27, 33, 32, 39, 38, 44, 45, 50, 51};
  for (uint8_t i = 0; i < sizeof(outs); i++) pinMode(outs[i], OUTPUT);
  for (uint8_t s = 0; s < NSTRIPS; s++) strips[s].begin();
  showAll();
}

void loop() {
  updateOutputs();
  if (!Serial.available()) return;
  char m = Serial.peek();
  if (m == 'L') { Serial.read(); handleLightLine(); return; }
  Serial.println("Next Mode Activated");
  commandPulse();
  m = Serial.read();
  Serial.print("Received: ");
  Serial.println((int)(unsigned char)m, DEC);
  runMode(m);
}
