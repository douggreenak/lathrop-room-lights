// Lathrop Room Lights: Arduino UNO version of mega/lathrop_lights/lathrop_lights.ino.
//
// Same serial commands, colors, patterns and strip pins as the Mega program. What had to change:
//
//  * RAM. The Mega kept a pixel buffer per strip (7 x 120 x 3 = 2520 bytes). The Uno has 2048 bytes in total.
//    So there is ONE 120-pixel buffer (360 bytes) shared by all strips. Each frame is computed from a small
//    "scene" description (colorAt() below), loaded into the buffer, and sent to one strip at a time.
//    NeoPixel strips keep what they were last sent, so showing them one after another looks the same.
//    (The Mega's showAll() was also one strip after another.)
//  * Per-light lines (L<pin> <first> <count> <RRGGBB>) are kept as a short list of "overrides" (up to OV_MAX)
//    that are drawn on top of the current scene. When the list is full the oldest one is dropped.
//  * Pins. The Uno has D0..D13 and A0..A5 only. All 7 strip pins (2, 4, 6, 8, 9, 11, 13) exist, so the strip
//    wiring does not change. The Mega-only pins 22, 26, 27, 32, 33, 38, 39, 44, 45, 50, 51 (outputs of unknown
//    purpose) do not exist here and are left out. If something is wired to those outputs it will NOT work on an Uno.
//    Moved pins (rewire these): Mega A6 -> Uno A0, Mega A8 -> Uno A1, Mega A10 -> Uno A2 (sound inputs, modes
//    k, l, m, not rebuilt, so they are only set as inputs), and the buzzer, Mega D24 -> Uno D7 (beeps on each mode change).
//  * Serial is still pin 0 (RX) at 9600: unplug the USB cable while the ESP32 TX wire is on pin 0.
//
#include <Adafruit_NeoPixel.h>

const uint8_t  NSTRIPS = 7;
const uint8_t  PINS[NSTRIPS]   = {2, 4, 6, 8, 9, 11, 13};
const uint8_t  COUNTS[NSTRIPS] = {120, 120, 120, 120, 120, 119, 120};
const uint8_t  N = 120;               // pixels per strip (the 119-pixel strip simply ignores the 120th)

Adafruit_NeoPixel px(N, PINS[0], NEO_GRB + NEO_KHZ800);   // the one shared buffer
static uint8_t activePin = PINS[0];

const uint8_t SOUND_PINS[3] = {A0, A1, A2};   // were Mega A6, A8, A10
const uint8_t BUZZER_PIN = 7;                 // was Mega D24: beeps when the mode changes

const uint32_t RED = 0xFF0000, GREEN = 0x00FF00, BLUE = 0x0000FF, WHITE = 0xFFFFFF;
const uint32_t PURPLE = 0xFF00B4, AMBER = 0xFFB400;
const uint32_t MAGENTA = 0xFF00FF, YELLOW = 0xFFFF00, GOLD = 0xFFBE00;

// ---- what is on the strips ----
enum Kind : uint8_t { SOLID, BAND, CHECK, LATHROP, CYCLE, SWEEP, STREAK_DOWN, STREAK_UP, FX, SND };
struct Scene { Kind kind; uint8_t n; uint8_t phase; uint32_t a, b; };   // FX: n = mode letter 'A'..'J'
static Scene cur = {SOLID, 0, 0, 0, 0};                    // last picture sent (strips power up dark)

// ---- per-light overrides from L lines ----
struct Ov { uint8_t s, first, count, r, g, b; };
const uint8_t OV_MAX = 40;
static Ov ovs[OV_MAX];
static uint8_t ovCount = 0;
static uint8_t dirty = 0;               // strips (bit per strip) whose per-light settings still need to be sent

static bool incoming() { return Serial.available() > 0; }

static uint32_t Wheel(uint8_t pos) {
  pos = 255 - pos;
  if (pos < 85)  return Adafruit_NeoPixel::Color(255 - pos * 3, 0, pos * 3);
  if (pos < 170) { pos -= 85;  return Adafruit_NeoPixel::Color(0, pos * 3, 255 - pos * 3); }
  pos -= 170;    return Adafruit_NeoPixel::Color(pos * 3, 255 - pos * 3, 0);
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

// ---- sound modes k, l, m ----
// The original program (disassembled from the Mega) read the microphone module's analog output with the ADC on
// A8 (Uno A1) in modes k, l, m. It used the raw reading with a fixed threshold, so any sensor whose resting level
// or noise is above that threshold looked "always triggered". These versions measure the swing (peak to peak) of
// the signal, so the DC level of the module does not matter, and they learn the room's noise floor on their own:
// nothing lights until the sound is clearly above that floor. Tune with the three numbers below.
const uint8_t  SOUND_PIN        = A1;    // Uno A1 = Mega A8 (the pin the original k mode read)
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

// Color of pixel i on strip s in scene sc (without overrides).
static uint32_t colorAt(const Scene &sc, uint8_t s, uint8_t i) {
  switch (sc.kind) {
    case SOLID:  return sc.a;
    case BAND:   return (i >= N / 2 - 10 && i < N / 2 + 10) ? sc.b : sc.a;
    case CHECK:  { uint8_t j = i / (N / sc.n); return ((s + j) & 1) == 0 ? sc.a : sc.b; }
    case LATHROP: { bool odd = s & 1; if (i < N / 2) odd = !odd; return odd ? YELLOW : MAGENTA; }
    case CYCLE:  return Wheel(((((uint16_t)i * 273) >> 7) + sc.phase) & 255);   // i*256/N without the divide
    case SWEEP:  return Wheel((i + sc.phase) & 255);
    case FX:     return fxColor((char)sc.n, s, i, sc.phase);
    case SND:    return sndColor((char)sc.n, s, i);
    case STREAK_DOWN:
    case STREAK_UP: {
      // three lit pixels every 20. sc.phase is 0..19 and the pattern wraps, so the loop is seamless
      // (the old version only drew streaks entering from one end and went blank at each wrap).
      int off = (sc.kind == STREAK_DOWN) ? 19 - (int)sc.phase : (int)sc.phase;
      return (((int)i + 20 - off) % 20) < 3 ? sc.a : 0;
    }
  }
  return 0;
}

static bool sameForAllStrips(const Scene &sc) {   // same picture on every strip: computed once, then sent to each
  switch (sc.kind) {
    case CHECK: case LATHROP: return false;
    case FX:    return fxUniform((char)sc.n);
    case SND:   return sc.n != 'm';
    default:    return true;
  }
}

static void applyOverrides(uint8_t s) {
  for (uint8_t k = 0; k < ovCount; k++) {
    if (ovs[k].s != s) continue;
    uint32_t c = Adafruit_NeoPixel::Color(ovs[k].r, ovs[k].g, ovs[k].b);
    uint8_t end = ovs[k].first + ovs[k].count;
    for (uint8_t i = ovs[k].first; i < end && i < N; i++) px.setPixelColor(i, c);
  }
}

static void fillStrip(const Scene &sc, uint8_t s) {
  for (uint8_t i = 0; i < N; i++) px.setPixelColor(i, colorAt(sc, s, i));
}

// Send the buffer to strip s. Switch the library's pin, keeping the old data line driven low (not floating).
static void sendToStrip(uint8_t s) {
  uint8_t old = activePin;
  if (PINS[s] != old) {
    activePin = PINS[s];
    px.setPin(activePin);
    pinMode(old, OUTPUT); digitalWrite(old, LOW);
  }
  px.show();
}

// Show a whole picture on all strips (overrides are replaced by it, as on the Mega).
static void showScene(const Scene &sc) {
  ovCount = 0; dirty = 0;
  bool same = sameForAllStrips(sc);
  for (uint8_t s = 0; s < NSTRIPS; s++) {
    if (!same || s == 0) fillStrip(sc, s);
    sendToStrip(s);
  }
  cur = sc;
}

// ---- effects ----
const uint8_t WIPE_STEP = 4;             // pixels added per step (the Mega did 1; this keeps wipes under ~1.5 s)
static void wipe(uint32_t c) {           // fills along every strip
  if (incoming()) return;
  Scene prev = cur;
  for (uint8_t e = WIPE_STEP; ; e += WIPE_STEP) {
    if (e > N) e = N;
    for (uint8_t s = 0; s < NSTRIPS; s++) {
      fillStrip(prev, s);
      applyOverrides(s);
      for (uint8_t j = 0; j < e; j++) px.setPixelColor(j, c);
      sendToStrip(s);
    }
    if (e == N) break;
    if (incoming()) { cur = (Scene){SOLID, 0, 0, c, 0}; return; }   // a new command arrived: stop here
  }
  cur = (Scene){SOLID, 0, 0, c, 0};
  ovCount = 0; dirty = 0;
}

static void band(uint32_t a, uint32_t b) {   // strip in a, 20-pixel band in the middle in b
  if (incoming()) return;
  showScene((Scene){BAND, 0, 0, a, b});
}

// swapMs == 0: holds until a byte arrives. Otherwise the two colors trade places every swapMs.
static void chase(uint8_t n, uint32_t a, uint32_t b, uint16_t swapMs = 0) {
  bool flip = false;
  while (!incoming()) {
    showScene((Scene){CHECK, n, 0, flip ? b : a, flip ? a : b});
    if (!swapMs) continue;
    unsigned long t0 = millis();
    while (millis() - t0 < swapMs && !incoming()) {}
    flip = !flip;
  }
}

static uint8_t streakPhase = 0;            // kept between runs so a repeated letter does not jump
static void streaks(uint32_t c, bool down, uint16_t pause) {
  while (!incoming()) {
    showScene((Scene){down ? STREAK_DOWN : STREAK_UP, 0, streakPhase, c, 0});
    streakPhase = (streakPhase + 1) % 20;
    delay(pause);
  }
}

static void soundMode(char m) {
  sndReset();
  while (!incoming()) {
    sndStep(m, readSound());
    showScene((Scene){SND, (uint8_t)m, 0, 0, 0});
  }
}

static uint8_t fxPhase = 0;                        // kept between runs so a repeated letter does not jump
static void fxMode(char m) {
  uint8_t per = fxPeriod(m), ms = fxFrameMs(m), step = fxStep(m);
  if (per && fxPhase >= per) fxPhase = 0;
  while (!incoming()) {
    unsigned long t0 = micros();
    showScene((Scene){FX, (uint8_t)m, fxPhase, 0, 0});
    fxPhase += step;
    if (per && fxPhase >= per) fxPhase = 0;
    paceUntil(t0, ms);
  }
}

static uint8_t cyclePhase = 0, sweepPhase = 0;     // kept between runs so a repeated mode does not jump
static void rainbowCycle() {
  while (!incoming()) {
    unsigned long t0 = micros();
    showScene((Scene){CYCLE, 0, cyclePhase, 0, 0});
    cyclePhase++;
    paceUntil(t0, 50);
  }
}
static void rainbowSweep() {
  while (!incoming()) {
    unsigned long t0 = micros();
    showScene((Scene){SWEEP, 0, sweepPhase, 0, 0});
    sweepPhase++;
    paceUntil(t0, 50);
  }
}

static void lathrop() {
  while (!incoming()) showScene((Scene){LATHROP, 0, 0, 0, 0});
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
    first = max(0, first);
    if (end <= first) return;
    if (ovCount == OV_MAX) { dirty |= 1 << ovs[0].s; memmove(ovs, ovs + 1, sizeof(Ov) * (OV_MAX - 1)); ovCount--; }
    ovs[ovCount++] = (Ov){s, (uint8_t)first, (uint8_t)(end - first),
                          (uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb};
    dirty |= 1 << s;                   // sent later, once the serial line is quiet (see flushDirty)
    return;
  }
}

// Sending a strip blocks serial for ~3.6 ms (about 3 bytes at 9600 baud). So per-light lines are only
// collected while bytes keep coming, and the strips are updated together when the line goes quiet.
static void flushDirty() {
  for (uint8_t s = 0; s < NSTRIPS && dirty; s++) {
    if (!(dirty & (1 << s))) continue;
    fillStrip(cur, s);
    applyOverrides(s);
    sendToStrip(s);
    dirty &= ~(1 << s);
    if (Serial.available()) return;
  }
}

static void runMode(char m) {
  switch (m) {
    case 'q': wipe(0); break;                          // off
    case 'a': wipe(RED); break;
    case 's': wipe(GREEN); break;
    case 'p': wipe(BLUE); break;
    case 'd': case 'o': wipe(WHITE); break;
    case 'i': wipe(PURPLE); break;
    case 'w': band(PURPLE, GREEN); break;              // normal
    case 'e': band(PURPLE, RED); break;                // no pass
    case 'r': band(AMBER, RED); break;                 // yellow warning
    case 't': band(RED, RED); break;                   // red warning
    case 'f': chase(4, MAGENTA, YELLOW); break;
    case 'g': lathrop(); break;
    case 'h': chase(2, GOLD, MAGENTA, 2000); break;
    case 'j': chase(3, RED, GREEN, 1000); break;
    case 'u': rainbowCycle(); break;
    case 'y': rainbowSweep(); break;
    case 'b': streaks(BLUE, true, 1); break;           // rain
    case 'x': streaks(WHITE, true, 30); break;         // snow
    case 'v': streaks(0xFF3200, false, 5); break;      // fire
    case 'A': case 'B': case 'C': case 'D': case 'E': case 'F': case 'G': case 'H': case 'I': case 'J': case 'K': fxMode(m); break;
    case 'k': case 'l': case 'm': soundMode(m); break;
    default: break;                                    // c, n: ignored
  }
}

void setup() {
  Serial.begin(9600);
  for (uint8_t s = 0; s < NSTRIPS; s++) { pinMode(PINS[s], OUTPUT); digitalWrite(PINS[s], LOW); }
  for (uint8_t i = 0; i < 3; i++) pinMode(SOUND_PINS[i], INPUT);   // A0, A1, A2 (A1 is the one the sound modes read)
  pinMode(BUZZER_PIN, OUTPUT); digitalWrite(BUZZER_PIN, LOW);
  px.begin();
  px.clear();
  for (uint8_t s = 0; s < NSTRIPS; s++) sendToStrip(s);   // all dark
}

void loop() {
  if (!Serial.available()) { flushDirty(); return; }
  char m = Serial.peek();
  if (m == 'L') { Serial.read(); handleLightLine(); return; }
  static char lastMode = 0;
  if (m != lastMode && m != '\r' && m != '\n') {   // beep only when the mode actually changes, not when it is re-sent
    tone(BUZZER_PIN, 2000, 15);          // 15 ms beep (non-blocking; works with active or passive buzzers)
    lastMode = m;
  }
  Serial.println(F("Next Mode Activated"));
  m = Serial.read();
  Serial.print(F("Received: "));
  Serial.println((int)(unsigned char)m, DEC);
  runMode(m);
}
