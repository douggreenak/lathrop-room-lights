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

// Checkerboard of n blocks along the strips, neighbouring strips swapped.   (original 0xE4E)
// swapMs == 0: draw once and hold until a byte arrives. Otherwise the two colors trade places every swapMs.
static void chase(uint16_t n, uint32_t a, uint32_t b, uint16_t swapMs = 0) {
  bool flip = false;
  while (!incoming()) {
    uint16_t seg = N / n;
    for (uint16_t j = 0; j < n; j++) {
      for (uint16_t i = j * seg; i < j * seg + seg; i++)
        for (uint8_t s = 0; s < NSTRIPS; s++)
          strips[s].setPixelColor(i, (((s + j) & 1) == 0) != flip ? a : b);
    }
    showAll();
    if (!swapMs) continue;
    unsigned long t0 = millis();
    while (millis() - t0 < swapMs && !incoming()) {}      // wait, but react to a new command at once
    flip = !flip;
  }
}

// Short streaks sweeping along all strips: three lit pixels every 20 pixels.
// The pattern repeats every 20 pixels, so the animation phase is just 0..19 and wraps seamlessly. (The
// old version stepped a single streak index over 0..N-1 and only drew streaks entering from one end, so
// every pass the strip emptied out, went blank for a frame, and then refilled: a visible hitch.)
// The phase is kept between runs so a repeated letter (the ESP32 refresh) carries on instead of jumping.
static uint8_t streakPhase = 0;
static void streaks(uint32_t c, bool down, uint16_t pause) {
  while (!incoming()) {
    clearAll();
    int off = down ? 19 - streakPhase : streakPhase;       // 0..19: where the first streak starts
    for (int base = off - 20; base < (int)N; base += 20)   // start one period early so streaks slide off the end
      for (uint8_t d = 0; d < 3; d++) {
        int px = base + d;
        if (px >= 0 && px < (int)N) setAll(px, c);
      }
    showAll();
    streakPhase = (streakPhase + 1) % 20;
    delay(pause);
  }
}

// The rainbow phase is kept between runs: if the same mode is sent again (the ESP32's periodic refresh),
// the rainbow carries on from where it was instead of restarting at phase 0 (which showed as a color jump).
static uint16_t cyclePhase = 0, sweepPhase = 0;

static void rainbowCycle() {            // mode u: the whole rainbow spread along the strip, slowly turning
  while (!incoming()) {
    unsigned long t0 = micros();
    for (uint16_t i = 0; i < N; i++) setAll(i, Wheel((((i * 273) >> 7) + cyclePhase) & 255));
    showAll();
    cyclePhase = (cyclePhase + 1) & 255;
    paceUntil(t0, 50);
  }
}

static void rainbowSweep() {            // mode y: the rainbow shifting along the strip
  while (!incoming()) {
    unsigned long t0 = micros();
    for (uint16_t i = 0; i < N; i++) setAll(i, Wheel((i + sweepPhase) & 255));
    showAll();
    sweepPhase = (sweepPhase + 1) & 255;
    paceUntil(t0, 50);
  }
}

static void lathrop() {                 // mode g: purple and gold stripes, lower half swapped
  while (!incoming()) {
    for (uint16_t i = 0; i < N; i++) for (uint8_t s = 0; s < NSTRIPS; s++) strips[s].setPixelColor(i, (s & 1) ? YELLOW : MAGENTA);
    for (uint16_t i = 0; i < N / 2; i++) for (uint8_t s = 0; s < NSTRIPS; s++) strips[s].setPixelColor(i, (s & 1) ? MAGENTA : YELLOW);
    showAll();
  }
}


// ---- new modes A..K: one pure function gives the color of pixel i on strip s at animation phase ph ----
// (shared design with the Mega sketch). All spatial/phase math is integer and wraps mod 256 (or the stated
// period), so every loop is seamless. No divisions in here: on an 8-bit AVR a divide costs ~200 cycles, and this
// runs for every pixel of every strip on every frame (the old /255 versions made the lights choppy).
static inline uint8_t tri8(uint8_t x) { return x < 128 ? x * 2 : (255 - x) * 2; }          // triangle wave 0..254
static inline uint8_t hash8(uint8_t a, uint8_t b) { uint16_t h = a * 157 + b * 71 + 13; h ^= h >> 5; h *= 33; return (uint8_t)(h ^ (h >> 8)); }
static inline uint32_t rgbOf(uint8_t r, uint8_t g, uint8_t b) { return ((uint32_t)r << 16) | ((uint32_t)g << 8) | b; }
static inline uint8_t m8(uint8_t a, uint8_t b) { return ((uint16_t)a * ((uint16_t)b + 1)) >> 8; }   // a*b/255
static inline uint8_t lerp8(uint8_t a, uint8_t b, uint8_t t) { return a + ((((int16_t)b - (int16_t)a) * (int16_t)(t >> 1)) >> 7); }
static uint32_t scaleC(uint32_t c, uint8_t v) { return rgbOf(m8(c >> 16, v), m8(c >> 8, v), m8(c, v)); }   // brightness 0..255
static uint32_t mixC(uint32_t a, uint32_t b, uint8_t t) {                                // t=0 -> a, 255 -> b
  return rgbOf(lerp8(a >> 16, b >> 16, t), lerp8(a >> 8, b >> 8, t), lerp8(a, b, t));
}
const uint8_t FX_FIRST = 'A', FX_LAST = 'K';
// Per-mode: animation period (frames, 0 = 256), target time per frame (ms) and phase step per frame.
// The frame time is a target: the strips themselves need ~25 ms to be sent (7 strips x 3.6 ms), so nothing can be faster.
static uint8_t fxPeriod(char m) { return m == 'D' ? 12 : m == 'E' ? 16 : m == 'J' ? 175 : 0; }
static uint8_t fxFrameMs(char m) {      // slower = calmer. Cycle time = 256 / step * ms
  switch (m) { case 'A': return 60; case 'B': return 50; case 'C': return 40; case 'D': return 70; case 'E': return 60;
               case 'F': return 60; case 'G': return 25; case 'H': return 30; case 'I': return 50; case 'J': return 60;
               default: return 40; }              // K
}
static uint8_t fxStep(char m) {
  switch (m) { case 'C': return 2; case 'H': return 2; default: return 1; }
}
static bool fxUniform(char m) { return m == 'G' || m == 'K'; }          // same picture on every strip: computed once
static uint32_t fxColor(char m, uint8_t s, uint8_t i, uint8_t ph) {
  switch (m) {
    case 'A': {                                                    // Aurora: green <-> purple curtains
      uint8_t t = tri8(i * 2 + s * 37 - ph);
      uint8_t v = 60 + (((uint16_t)tri8(i * 3 + ph * 2 + s * 50) * 195) >> 8);
      return scaleC(mixC(0x00FF50, 0x8C00FF, t), v);
    }
    case 'B': {                                                    // Ocean waves with pale crests
      uint8_t t = tri8(i * 4 + ph * 2 + s * 30);
      uint8_t t2 = ((uint16_t)t * t) >> 8;
      return mixC(0x0028C8, t2 > 215 ? 0xC8FFFF : 0x00C8FF, t2);
    }
    case 'C': {                                                    // Twinkle: random warm-white sparkles on a dim glow
      uint8_t h = hash8(i, s);
      if ((h & 7) == 0) { uint8_t t = ph + hash8(s, i); if (t < 128) return scaleC(0xFFF0C8, tri8(t * 2)); }
      return 0x140C00;
    }
    case 'D': {                                                    // Candy cane (period 12)
      uint8_t o = 12 + s * 2 - ph;                                 // 1..24
      if (o >= 12) o -= 12;
      if (o >= 12) o -= 12;
      uint8_t x = i + o;                                           // 0..130
      return (((x * 43) >> 8) & 1) == 0 ? 0xFF0000 : 0xFFFFFF;    // (x*43)>>8 == x/6 for x <= 130
    }
    case 'E': {                                                    // Police: red and blue flash, sides swap (period 16)
      bool left = (i < N / 2) != (s & 1);
      bool redPhase = ph < 8;
      if (ph & 1) return 0;
      return (redPhase == left) ? (redPhase ? 0xFF0000 : 0x0000FF) : 0;
    }
    case 'F': {                                                    // Ember: slow orange lava
      uint8_t v = ((uint16_t)tri8(i * 6 + ph * 3 + s * 70) + tri8(i * 11 - ph * 2 + s * 20)) >> 1;
      v = ((uint16_t)v * v) >> 8;
      return rgbOf(30 + (((uint16_t)v * 225) >> 8), v >> 3, 0);
    }
    case 'G': { uint8_t t = tri8(ph); uint8_t v = 12 + (((((uint16_t)t * t) >> 8) * 243) >> 8); return scaleC(0xA52BF2, v); }   // Breathe
    case 'H': {                                                    // Scanner: gold comet bouncing over dim purple
      uint8_t pos = ((uint16_t)tri8(ph + s * 18) * (N - 1)) >> 8;
      uint8_t d = i > pos ? i - pos : pos - i;
      return d >= 7 ? 0x14000A : mixC(0x14000A, 0xFFBE00, 255 - d * 36);
    }
    case 'I': return mixC(0xA52BF2, 0xFFBE00, tri8(i * 3 + ph - s * 25));                   // Lathrop wave: purple <-> gold
    case 'J': {                                                    // Matrix: green drops with tails (period 175: the tail has left before it wraps)
      static uint8_t cs = 255, cph = 255; static int hd[2];       // drop heads, worked out once per strip, not per pixel
      if (s != cs || ph != cph) { cs = s; cph = ph; for (uint8_t k = 0; k < 2; k++) hd[k] = 174 - ((ph + s * 23 + k * 87) % 175); }
      uint8_t v = 0;
      for (uint8_t k = 0; k < 2; k++) {
        int d = (int)i - hd[k];
        if (d >= 0 && d < 25) { uint8_t b = 255 - d * 10; if (b > v) v = b; if (d == 0) return 0xC8FFC8; }
      }
      return rgbOf(0, v, v >> 3);
    }
    case 'K': {                                                    // Breathe Rainbow: slow hue cycle, two breaths per turn
      uint8_t t = tri8(ph * 2);
      uint8_t v = 12 + (((((uint16_t)t * t) >> 8) * 243) >> 8);
      return scaleC(Wheel(ph), v);
    }
  }
  return 0;
}

// Wait out the rest of a frame (target ms from t0) but stop at once if a new command arrives.
static void paceUntil(unsigned long t0, uint8_t ms) {
  while (micros() - t0 < (unsigned long)ms * 1000UL) { if (Serial.available() > 0) return; }
}

static uint8_t fxPhase = 0;                // kept between runs so a repeated letter does not jump
static void fxMode(char m) {
  uint8_t per = fxPeriod(m), ms = fxFrameMs(m), step = fxStep(m);
  if (per && fxPhase >= per) fxPhase = 0;
  while (!incoming()) {
    unsigned long t0 = micros();
    for (uint8_t st = 0; st < NSTRIPS; st++)
      for (uint8_t px = 0; px < N; px++) strips[st].setPixelColor(px, fxColor(m, st, px, fxPhase));
    showAll();
    fxPhase += step;
    if (per && fxPhase >= per) fxPhase = 0;
    paceUntil(t0, ms);
  }
}

// ---- sound modes k, l, m ----
// The original program (disassembled from the Mega) read the microphone module's analog output with the ADC on
// A8 (Uno A1) in modes k, l, m. It used the raw reading with a fixed threshold, so any sensor whose resting level
// or noise is above that threshold looked "always triggered". These versions measure the swing (peak to peak) of
// the signal, so the DC level of the module does not matter, and they learn the room's noise floor on their own:
// nothing lights until the sound is clearly above that floor. Tune with the three numbers below.
const uint8_t  SOUND_PIN        = A8;    // the pin the original k mode read
const uint8_t  SOUND_MARGIN     = 20;    // counts (0..1023) above the learned noise floor before anything reacts. Raise = less sensitive
const uint8_t  SOUND_MIN_RANGE  = 90;    // counts above the gate that count as "full loudness". Raise = less sensitive
const uint8_t  SOUND_GATE_LEVEL = 40;    // of 255: anything quieter than this is treated as silence

static uint16_t sndFloor = 0, sndCeil = SOUND_MIN_RANGE;
static uint8_t  sndTick = 0, sndLvl = 0, sndHue = 0, sndFlash = 0, sndPeak = 0, sndHold = 0;
static uint8_t  sndHist[7];                      // level history: strip s shows the level from s frames ago

static void sndReset() {
  uint16_t mn = 1023, mx = 0;
  for (uint8_t i = 0; i < 40; i++) { uint16_t v = analogRead(SOUND_PIN); if (v < mn) mn = v; if (v > mx) mx = v; }
  sndFloor = mx - mn; sndCeil = SOUND_MIN_RANGE; sndTick = 0; sndLvl = 0; sndFlash = 0; sndPeak = 0; sndHold = 0;
  for (uint8_t s = 0; s < 7; s++) sndHist[s] = 0;
}

// Reads the sensor for ~5 ms and returns loudness 0..255 (0 = silence).
static uint8_t readSound() {
  uint16_t mn = 1023, mx = 0;
  for (uint8_t i = 0; i < 40; i++) { uint16_t v = analogRead(SOUND_PIN); if (v < mn) mn = v; if (v > mx) mx = v; }
  uint16_t amp = mx - mn;
  sndTick++;
  if (amp < sndFloor) sndFloor = amp;                          // noise floor: drops at once...
  else if ((sndTick & 31) == 0 && sndFloor < amp) sndFloor++;  // ...and creeps up slowly, so a loud room is not the new "quiet"
  uint16_t gate = sndFloor + SOUND_MARGIN + (sndFloor >> 2);
  uint16_t above = amp > gate ? amp - gate : 0;
  if (above > sndCeil) sndCeil = above;                        // auto gain: loudest recent sound = full scale...
  else if ((sndTick & 7) == 0 && sndCeil > SOUND_MIN_RANGE) sndCeil--;   // ...forgotten slowly
  uint16_t lv = (uint32_t)above * 255 / sndCeil;
  if (lv > 255) lv = 255;
  return lv < SOUND_GATE_LEVEL ? 0 : (uint8_t)lv;
}

static uint8_t  sndTop = 0, sndPkPix = 0, sndHalf[7];  // per-frame results, so colorAt does no maths per pixel

// Advance the animation state by one frame with the new loudness.
static void sndStep(char m, uint8_t lv) {
  uint8_t prev = sndLvl;
  sndLvl = lv > prev ? lv : prev - (prev >> 3) - (prev ? 1 : 0);   // instant attack, smooth fall
  for (uint8_t s = 6; s > 0; s--) sndHist[s] = sndHist[s - 1];
  sndHist[0] = sndLvl;
  if (sndHold) sndHold--; else if (sndPeak) sndPeak--;
  if (sndLvl > sndPeak) { sndPeak = sndLvl; sndHold = 12; }
  if (lv > prev + 50 && lv > 90) { sndHue += 37; sndFlash = 255; } // a sudden jump = a beat
  else sndFlash -= sndFlash >> 2;
  if (m == 'm' && (sndTick & 3) == 0) sndHue++;
  sndTop = ((uint16_t)sndLvl * N) >> 8;
  sndPkPix = ((uint16_t)sndPeak * (N - 1)) >> 8;
  for (uint8_t s = 0; s < 7; s++) sndHalf[s] = ((uint16_t)sndHist[s] * (N / 2)) >> 8;
}

static uint32_t sndColor(char m, uint8_t s, uint8_t i) {
  switch (m) {
    case 'k':                                                       // level meter: green, yellow, red bar from pixel 0, white peak dot
      if (sndPeak > 10 && i == sndPkPix) return 0xFFFFFF;
      if (i >= sndTop) return 0;
      return i < 72 ? 0x00FF00 : i < 102 ? 0xFFC800 : 0xFF0000;
    case 'l':                                                       // beat flash: the room flashes a new color on each beat
      return scaleC(Wheel(sndHue), 6 + (((uint16_t)sndFlash * 249) >> 8));
    case 'm': {                                                     // burst from the middle, ripples across the strips
      uint8_t d = i >= N / 2 ? i - N / 2 : N / 2 - 1 - i;
      if (d >= sndHalf[s]) return 0;
      return scaleC(Wheel(sndHue + d * 2 + s * 12), 255 - ((d * 37) >> 4));
    }
  }
  return 0;
}

static void soundMode(char m) {
  sndReset();
  while (!incoming()) {
    sndStep(m, readSound());
    for (uint8_t st = 0; st < NSTRIPS; st++)
      for (uint8_t px = 0; px < N; px++) strips[st].setPixelColor(px, sndColor(m, st, px));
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
    case 'h': chase(2, GOLD, MAGENTA, 2000); break;
    case 'j': chase(3, RED, GREEN, 1000); break;       // Christmas: red and green swap every second
    case 'u': rainbowCycle(); break;
    case 'y': rainbowSweep(); break;
    case 'b': streaks(BLUE, true, 1); break;           // rain
    case 'x': streaks(WHITE, true, 30); break;         // snow
    case 'v': streaks(0xFF3200, false, 5); break;      // fire
    case 'A': case 'B': case 'C': case 'D': case 'E': case 'F': case 'G': case 'H': case 'I': case 'J': case 'K': fxMode(m); break;
    case 'k': case 'l': case 'm': soundMode(m); break;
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
  static char lastMode = 0;
  if (m != lastMode && m != '\r' && m != '\n') {   // pulse (the audible/signal part) only when the mode changes, not when it is re-sent
    commandPulse();
    lastMode = m;
  }
  m = Serial.read();
  Serial.print("Received: ");
  Serial.println((int)(unsigned char)m, DEC);
  runMode(m);
}
