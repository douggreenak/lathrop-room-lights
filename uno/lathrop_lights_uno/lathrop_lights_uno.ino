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
enum Kind : uint8_t { SOLID, BAND, CHECK, LATHROP, CYCLE, SWEEP, STREAK_DOWN, STREAK_UP };
struct Scene { Kind kind; uint8_t n; uint8_t phase; uint32_t a, b; };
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

// Color of pixel i on strip s in scene sc (without overrides).
static uint32_t colorAt(const Scene &sc, uint8_t s, uint8_t i) {
  switch (sc.kind) {
    case SOLID:  return sc.a;
    case BAND:   return (i >= N / 2 - 10 && i < N / 2 + 10) ? sc.b : sc.a;
    case CHECK:  { uint8_t j = i / (N / sc.n); return ((s + j) & 1) == 0 ? sc.a : sc.b; }
    case LATHROP: { bool odd = s & 1; if (i < N / 2) odd = !odd; return odd ? YELLOW : MAGENTA; }
    case CYCLE:  return Wheel((((uint16_t)i * 256 / N) + sc.phase) & 255);
    case SWEEP:  return Wheel((i + sc.phase) & 255);
    case STREAK_DOWN:
    case STREAK_UP: {
      // three lit pixels every 20, starting at base0 (frame number in sc.phase)
      int base0 = (sc.kind == STREAK_DOWN) ? (int)N - sc.phase : (int)sc.phase;
      int t = (int)i - base0;
      return (t >= 0 && t <= 102 && (t % 20) < 3) ? sc.a : 0;
    }
  }
  return 0;
}

static bool sameForAllStrips(Kind k) { return k != CHECK && k != LATHROP; }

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
  bool same = sameForAllStrips(sc.kind);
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

static void chase(uint8_t n, uint32_t a, uint32_t b) {   // holds until a byte arrives
  while (!incoming()) showScene((Scene){CHECK, n, 0, a, b});
}

static void streaks(uint32_t c, bool down, uint16_t pause) {
  while (!incoming()) {
    for (uint8_t f = 0; f < N; f++) {
      showScene((Scene){down ? STREAK_DOWN : STREAK_UP, 0, f, c, 0});
      if (incoming()) return;
      delay(pause);
    }
  }
}

static uint8_t cyclePhase = 0, sweepPhase = 0;     // kept between runs so a repeated mode does not jump
static void rainbowCycle() {
  while (!incoming()) {
    showScene((Scene){CYCLE, 0, cyclePhase, 0, 0});
    cyclePhase++;
    delay(20);
  }
}
static void rainbowSweep() {
  while (!incoming()) {
    showScene((Scene){SWEEP, 0, sweepPhase, 0, 0});
    sweepPhase++;
    delay(20);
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
    case 'h': chase(2, GOLD, MAGENTA); delay(2000); chase(2, MAGENTA, GOLD); delay(2000); break;
    case 'j': chase(3, RED, GREEN); delay(1000); chase(3, GREEN, RED); delay(1000); break;
    case 'u': rainbowCycle(); break;
    case 'y': rainbowSweep(); break;
    case 'b': streaks(BLUE, true, 1); break;           // rain
    case 'x': streaks(WHITE, true, 30); break;         // snow
    case 'v': streaks(0xFF3200, false, 5); break;      // fire
    default: break;                                    // k, l, m (sound, not rebuilt), c, n: ignored
  }
}

void setup() {
  Serial.begin(9600);
  for (uint8_t s = 0; s < NSTRIPS; s++) { pinMode(PINS[s], OUTPUT); digitalWrite(PINS[s], LOW); }
  for (uint8_t i = 0; i < 3; i++) pinMode(SOUND_PINS[i], INPUT);
  pinMode(BUZZER_PIN, OUTPUT); digitalWrite(BUZZER_PIN, LOW);
  px.begin();
  px.clear();
  for (uint8_t s = 0; s < NSTRIPS; s++) sendToStrip(s);   // all dark
}

void loop() {
  if (!Serial.available()) { flushDirty(); return; }
  char m = Serial.peek();
  if (m == 'L') { Serial.read(); handleLightLine(); return; }
  tone(BUZZER_PIN, 2000, 50);            // 50 ms beep (non-blocking; works with active or passive buzzers)
  Serial.println(F("Next Mode Activated"));
  m = Serial.read();
  Serial.print(F("Received: "));
  Serial.println((int)(unsigned char)m, DEC);
  runMode(m);
}
