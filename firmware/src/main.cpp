// Lathrop Room Lights: runs the bell schedule standalone and drives the lights.
// Configure from the web page: over Wi-Fi (phone joins the LathropLights network, opens http://192.168.4.1/)
// or over USB from a computer using Chrome's Web Serial. The phone app also has a Bluetooth (BLE) backup link
// for when Wi-Fi drops. All three speak the same line protocol.
#include <Arduino.h>
#include <LittleFS.h>
#include <ArduinoJson.h>
#include <WiFi.h>
#include <WebServer.h>
#include <WebSocketsServer.h>
#include <time.h>
#include <vector>
#include <map>
#include <string>
#include "core.h"
#include "lights.h"
#include "ble_link.h"
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <Preferences.h>
#if __has_include("secrets.h")
#include "secrets.h"   // optional: AP_PASS (not in git; see secrets.example.h)
#endif
#include "web_page.h"  // the web page, gzipped (generated from ../web/index.html by embed_web.py)

// The controller makes its own Wi-Fi network so a phone can open the page with no cable.
// Join it, then browse to http://192.168.4.1/. It has no password. To add one, define AP_PASS (8+ characters) in secrets.h.
#ifndef AP_SSID
#define AP_SSID "LathropLights"
#endif
#ifndef AP_PASS
#define AP_PASS nullptr   // open network
#endif
// The controller never joins another network (the school Wi-Fi): doing so makes its one radio leave its own
// channel to search, which drops phones and hides LathropLights. Its clock is set by the phone or computer
// each time one connects (and kept in step while it stays connected).
#ifndef AP_CHANNEL
#define AP_CHANNEL 1
#endif

static const char* CONFIG_PATH = "/config.json";
// Used until a schedule is sent from the web page: the Lathrop HS bell schedule (Mon/Fri share one;
// lunch is not a class, so it is left out and shows the rainbow like the passing periods).
static const char* DEFAULT_CONFIG = "{\"week\":[\"\",\"MonFri\",\"Tuesday\",\"Wednesday\",\"Thursday\",\"MonFri\",\"\"],\"days\":{\"MonFri\":[[\"Period 1\",\"07:30\",\"08:24\"],[\"Period 2\",\"08:31\",\"09:25\"],[\"Period 3\",\"09:32\",\"10:26\"],[\"Period 4\",\"11:04\",\"11:58\"],[\"Period 5\",\"12:05\",\"12:59\"],[\"Period 6\",\"13:06\",\"14:00\"]],\"Tuesday\":[[\"Extension\",\"07:30\",\"08:05\"],[\"Period 1\",\"08:13\",\"09:26\"],[\"Period 2\",\"09:34\",\"10:47\"],[\"Period 4\",\"11:26\",\"12:39\"],[\"Period 5\",\"12:47\",\"14:00\"]],\"Wednesday\":[[\"Extension\",\"07:30\",\"08:05\"],[\"Period 2\",\"08:13\",\"09:26\"],[\"Period 3\",\"09:34\",\"10:47\"],[\"Period 5\",\"11:26\",\"12:39\"],[\"Period 6\",\"12:47\",\"14:00\"]],\"Thursday\":[[\"Extension\",\"07:30\",\"08:05\"],[\"Period 1\",\"08:13\",\"09:26\"],[\"Period 3\",\"09:34\",\"10:47\"],[\"Period 4\",\"11:26\",\"12:39\"],[\"Period 6\",\"12:47\",\"14:00\"]],\"EarlyOut\":[[\"Period 1\",\"07:30\",\"08:10\"],[\"Period 2\",\"08:15\",\"08:55\"],[\"Period 3\",\"09:00\",\"09:40\"],[\"Period 4\",\"09:50\",\"10:30\"],[\"Period 5\",\"10:35\",\"11:15\"],[\"Period 6\",\"11:20\",\"12:00\"]]}}";
static const char* DEFAULT_TZ = "AKST9AKDT,M3.2.0,M11.1.0";  // Alaska; change from the web page

// Where replies go: USB serial, or a buffer that is sent back to the Wi-Fi (WebSocket) client.
struct BufPrint : Print {
  String s;
  size_t write(uint8_t c) override { s += (char)c; return 1; }
  size_t write(const uint8_t* b, size_t n) override { s.concat((const char*)b, n); return n; }
};
static Print* out = &Serial;
static WebServer http(80);
static WebSocketsServer ws(81);

struct LightMap { std::string id; int dataPin; int start; int count; };

struct Config {
  String tz = DEFAULT_TZ;
  char mode = 'w';                              // selected mode letter
  String week[7];                               // day-type name for Sun..Sat ("" = no school)
  std::map<std::string, std::vector<Period>> days;
  std::map<std::string, std::string> dates;     // "YYYY-MM-DD" -> day-type name ("" = no school): one-off days such as early outs
  bool perLight = false;                        // send per-light frames to the Mega (needs the per-light sketch)
  std::vector<LightMap> lights;                 // from the "room" part of the config
} cfg;

bool timeValid = false;
String dayOverride = "";   // runtime only; "" = follow the weekday
char lastLetter = 0;

static bool parseHM(const char* s, int16_t& out) {
  int h, m;
  if (sscanf(s, "%d:%d", &h, &m) != 2 || h < 0 || h > 23 || m < 0 || m > 59) return false;
  out = h * 60 + m;
  return true;
}

static bool loadConfigFromJson(const JsonDocument& d, Config& c, String& err) {
  c.tz = d["tz"] | DEFAULT_TZ;
  const char* m = d["mode"] | "w";
  c.mode = m[0] ? m[0] : 'w';
  for (int i = 0; i < 7; i++) c.week[i] = (const char*)(d["week"][i] | "");
  c.dates.clear();
  for (JsonPairConst kv : d["dates"].as<JsonObjectConst>()) c.dates[kv.key().c_str()] = kv.value() | "";
  c.days.clear();
  for (JsonPairConst kv : d["days"].as<JsonObjectConst>()) {
    std::vector<Period> v;
    for (JsonArrayConst row : kv.value().as<JsonArrayConst>()) {
      Period p;
      strlcpy(p.name, row[0] | "?", sizeof(p.name));
      if (!parseHM(row[1] | "", p.start) || !parseHM(row[2] | "", p.end) || p.end <= p.start) {
        err = String("bad period in ") + kv.key().c_str() + ": " + p.name;
        return false;
      }
      v.push_back(p);
    }
    c.days[kv.key().c_str()] = v;
  }
  // Room layout: which light sits on which Mega output pin. The page owns the layout (3D positions
  // etc.); the device keeps it verbatim and only reads what it needs to address a light.
  c.perLight = d["room"]["perLight"] | false;
  c.lights.clear();
  std::map<std::string, int> pinOf;
  for (JsonObjectConst o : d["room"]["outputs"].as<JsonArrayConst>())
    pinOf[std::string(o["id"] | "")] = o["data"] | -1;
  for (JsonObjectConst l : d["room"]["lights"].as<JsonArrayConst>()) {
    auto it = pinOf.find(std::string(l["out"] | ""));
    if (it == pinOf.end() || it->second < 2) continue;   // not mapped to an output yet
    c.lights.push_back({ std::string(l["id"] | ""), it->second, (int)(l["start"] | 0), (int)(l["count"] | 1) });
  }
  return true;
}

// Write the config to flash safely: write a temp file, check it, then swap it in. A power cut or a full
// disk then leaves the old (good) config in place instead of a half-written one. Returns false on failure.
static bool saveConfigText(const String& text) {
  static const char* TMP = "/config.tmp";
  File f = LittleFS.open(TMP, "w");
  if (!f) return false;
  size_t n = f.print(text);
  f.close();
  File chk = LittleFS.open(TMP, "r");
  bool good = chk && n == text.length() && chk.size() == text.length();
  if (chk) chk.close();
  if (!good) { LittleFS.remove(TMP); return false; }
  LittleFS.remove(CONFIG_PATH);
  return LittleFS.rename(TMP, CONFIG_PATH);
}

// The saved config, or the built-in default when nothing valid is saved (never an empty schedule).
static void readConfigDoc(JsonDocument& d) {
  File f = LittleFS.open(CONFIG_PATH, "r");
  bool good = false;
  if (f) { good = !deserializeJson(d, f) && d["days"].is<JsonObject>(); f.close(); }
  if (!good) { d.clear(); deserializeJson(d, DEFAULT_CONFIG); }
}

static void loadConfig() {
  // A power cut between the delete and the rename in saveConfigText leaves only the temp file: recover it.
  if (!LittleFS.exists(CONFIG_PATH) && LittleFS.exists("/config.tmp")) LittleFS.rename("/config.tmp", CONFIG_PATH);
  JsonDocument d;
  String err;
  readConfigDoc(d);
  if (!loadConfigFromJson(d, cfg, err)) { d.clear(); deserializeJson(d, DEFAULT_CONFIG); loadConfigFromJson(d, cfg, err); }
}

static void applyTz() { setenv("TZ", cfg.tz.c_str(), 1); tzset(); }

static void setSystemTime(time_t utc) {
  struct timeval tv = { utc, 0 };
  settimeofday(&tv, nullptr);
  timeValid = true;
}

static bool localNow(struct tm& t) {
  if (!timeValid) return false;
  time_t now = time(nullptr);
  localtime_r(&now, &t);
  return true;
}

static String activeDayName(const struct tm& t) {
  if (dayOverride.length()) return dayOverride;
  char key[12];
  snprintf(key, sizeof key, "%04d-%02d-%02d", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday);
  auto it = cfg.dates.find(key);                       // a date picked on the calendar beats the weekly pattern
  if (it != cfg.dates.end()) return String(it->second.c_str());
  return cfg.week[t.tm_wday];
}

static const char* resetReason() {
  switch (esp_reset_reason()) {
    case ESP_RST_POWERON:  return "power on";
    case ESP_RST_EXT:      return "reset button";
    case ESP_RST_SW:       return "software restart";
    case ESP_RST_PANIC:    return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:      return "watchdog (froze)";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_DEEPSLEEP:return "wake from sleep";
    default:               return "unknown";
  }
}

// Restart counts kept in flash (they survive power cuts and reflashing): a growing "brownouts" count means
// the power supply is too weak; "crashes" means a firmware fault or a freeze caught by the watchdog.
static uint32_t bootCount = 0, brownouts = 0, crashes = 0;

// Light/dark choice for the control page, kept in flash (NVS) so it survives restarts and config rewrites.
static String uiTheme = "";   // "light", "dark", or "" when never chosen (the page then follows the device)
static void loadTheme() {
  Preferences p;
  if (!p.begin("ui", true)) return;
  uiTheme = p.getString("theme", "");
  p.end();
  if (uiTheme != "light" && uiTheme != "dark") uiTheme = "";
}
static bool saveTheme(const String& t) {
  Preferences p;
  if (!p.begin("ui", false)) return false;
  bool ok = p.putString("theme", t) > 0;
  p.end();
  if (ok) uiTheme = t;
  return ok;
}
static void countBoot() {
  Preferences p;
  if (!p.begin("health", false)) return;
  bootCount = p.getUInt("boots", 0) + 1; p.putUInt("boots", bootCount);
  brownouts = p.getUInt("brownouts", 0); crashes = p.getUInt("crashes", 0);
  switch (esp_reset_reason()) {
    case ESP_RST_BROWNOUT: p.putUInt("brownouts", ++brownouts); break;
    case ESP_RST_PANIC: case ESP_RST_INT_WDT: case ESP_RST_TASK_WDT: case ESP_RST_WDT: p.putUInt("crashes", ++crashes); break;
    default: break;
  }
  p.end();
}

static void printStatus() {
  struct tm t;
  JsonDocument d;
  d["fw"] = 3;
  d["perLight"] = cfg.perLight;
  d["lights"] = (int)cfg.lights.size();
  d["timeValid"] = timeValid;
  d["ap"] = AP_SSID;                      // the controller's own Wi-Fi network (phones join this)
  d["channel"] = WiFi.channel();
  d["stations"] = WiFi.softAPgetStationNum();   // devices joined to LathropLights right now
  d["uptime"] = (uint32_t)(millis() / 1000);    // seconds since the controller started
  d["theme"] = uiTheme;                         // "light", "dark" or "" (never chosen)
  d["reset"] = resetReason();                   // why it last started (a "brownout" means the power supply sagged)
  d["heap"] = (uint32_t)ESP.getFreeHeap();
  d["boots"] = bootCount;                       // starts counted so far (every power-on and restart)
  d["brownouts"] = brownouts;
  d["crashes"] = crashes;
  d["bleName"] = AP_SSID;                 // its Bluetooth name (see blelink::begin)
  d["ble"] = blelink::isConnected();
  d["bleAddr"] = NimBLEDevice::getAddress().toString().c_str();   // lets the phone app connect without searching
  d["mode"] = String(cfg.mode);
  d["letter"] = String(lastLetter ? lastLetter : '-');
  if (localNow(t)) {
    char buf[32];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &t);
    d["now"] = buf;
    d["epoch"] = (uint32_t)time(nullptr);   // seconds since 1970 (UTC), for the page's time check
    struct timeval tv; gettimeofday(&tv, nullptr);
    d["epochMs"] = (uint64_t)tv.tv_sec * 1000ULL + tv.tv_usec / 1000;   // the same in milliseconds (a phone can copy it)
    String day = activeDayName(t);
    d["day"] = day;
    d["dayOverride"] = dayOverride.length() > 0;
    auto it = cfg.days.find(day.c_str());
    if (it != cfg.days.end()) {
      int nowMin = t.tm_hour * 60 + t.tm_min;
      int i = findPeriod(it->second.data(), it->second.size(), nowMin);
      if (i >= 0) {
        d["period"] = it->second[i].name;
        d["minsLeft"] = it->second[i].end - nowMin;
      }
    }
  }
  out->print("STATUS ");
  serializeJson(d, *out);
  out->println();
}

static void handleLine(String line) {
  line.trim();
  if (!line.length()) return;
  if (line == "PING") { out->println("PONG"); return; }
  if (line == "STATUS") { printStatus(); return; }
  if (line == "GET") {
    File f = LittleFS.open(CONFIG_PATH, "r");
    out->print("CFG ");
    if (f) { while (f.available()) out->write(f.read()); f.close(); } else out->print("{}");
    out->println();
    return;
  }
  if (line.startsWith("SET ")) {
    JsonDocument d;
    String err;
    Config c;
    if (deserializeJson(d, line.substring(4))) { out->println("ERR invalid json"); return; }
    if (!loadConfigFromJson(d, c, err)) { out->println("ERR " + err); return; }
    if (!saveConfigText(line.substring(4))) { out->println("ERR could not save to flash"); return; }
    cfg = c;
    applyTz();
    out->println("OK");
    return;
  }
  if (line.startsWith("THEME ")) {      // THEME light|dark: the page's appearance, saved in flash
    String v = line.substring(6); v.trim();
    if (v != "light" && v != "dark") { out->println("ERR usage: THEME light|dark"); return; }
    out->println(saveTheme(v) ? "OK" : "ERR could not save to flash");
    return;
  }
  if (line.startsWith("TIME ")) {
    time_t t = (time_t)line.substring(5).toInt();
    if (t < 1700000000) { out->println("ERR bad time"); return; }
    setSystemTime(t);
    out->println("OK");
    return;
  }
  if (line.startsWith("TIMEADJ ")) {   // TIMEADJ <seconds>: move the clock by exactly that many seconds (keeps the sub-second part)
    long n = line.substring(8).toInt();
    if (!timeValid || n < -3600 || n > 3600) { out->println("ERR bad adjust"); return; }
    struct timeval tv; gettimeofday(&tv, nullptr);
    tv.tv_sec += n;
    settimeofday(&tv, nullptr);
    out->println("OK");
    return;
  }
  if (line.startsWith("MODE ") && line.length() >= 6) {
    cfg.mode = line[5];
    // persist the mode choice
    JsonDocument d;
    readConfigDoc(d);                 // keeps the schedule (saved or built-in) and only changes the mode
    d["mode"] = String(cfg.mode);
    String txt; serializeJson(d, txt);
    out->println(saveConfigText(txt) ? "OK" : "ERR could not save to flash");
    return;
  }
  if (line.startsWith("LIGHT ")) {      // LIGHT <id> <RRGGBB>: set one light (needs per-light output on)
    if (!cfg.perLight) { out->println("ERR per-light output is off"); return; }
    int sp = line.indexOf(' ', 6);
    if (sp < 0) { out->println("ERR usage: LIGHT <id> <RRGGBB>"); return; }
    String id = line.substring(6, sp);
    String hex = line.substring(sp + 1); hex.trim();
    uint32_t rgb;
    if (!parseHex6(hex.c_str(), rgb)) { out->println("ERR bad color"); return; }
    for (const LightMap& l : cfg.lights) {
      if (l.id != id.c_str()) continue;
      char f[48];
      int n = formatMegaFrame(f, sizeof f, l.dataPin, l.start, l.count, rgb);
      if (!n) { out->println("ERR bad pin or pixel range"); return; }
      lightsSendFrame(f, n);
      out->println("OK");
      return;
    }
    out->println("ERR unknown light (is it mapped to an output and sent to the controller?)");
    return;
  }
  if (line.startsWith("DAY ")) {
    String v = line.substring(4); v.trim();
    dayOverride = (v == "auto") ? "" : v;
    out->println("OK");
    return;
  }
  out->println("ERR unknown command");
}

void setup() {
  Serial.begin(115200);
  countBoot();
  // Freeze watchdog: if loop() stops running for 20 s, restart (the schedule and settings are kept).
  esp_task_wdt_config_t wdt = { .timeout_ms = 20000, .idle_core_mask = 0, .trigger_panic = true };
  if (esp_task_wdt_reconfigure(&wdt) != ESP_OK) esp_task_wdt_init(&wdt);
  esp_task_wdt_add(nullptr);
  LittleFS.begin(true);
  loadTheme();
  loadConfig();
  applyTz();
  lightsBegin();
  // The time comes from the phone or computer (TIME command each time the page connects). Until then the
  // schedule stays idle.
  WiFi.mode(WIFI_AP);           // only its own network: the radio stays on one channel
  WiFi.softAP(AP_SSID, AP_PASS, AP_CHANNEL);
  // Lower transmit power: plenty for one room, and much smaller current spikes, so a modest USB adapter does
  // not sag (a sag restarts the board: a "brownout"). Raise it if phones across the room lose the network.
  WiFi.setTxPower(WIFI_POWER_13dBm);

  for (const WebAsset& a : WEB_ASSETS) {   // the page, manifest, service worker and icons (see embed_web.py)
    const WebAsset* p = &a;
    http.on(a.url, HTTP_GET, [p]() {
      if (p->gz) http.sendHeader("Content-Encoding", "gzip");
      http.sendHeader("Cache-Control", "no-cache");
      if (strstr(p->type, "android")) http.sendHeader("Content-Disposition", "attachment; filename=\"RoomLights.apk\"");
      http.send_P(200, p->type, (const char*)p->data, p->len);
    });
  }
  http.onNotFound([]() {   // phones probe for internet; answer with the page instead of an error
    http.sendHeader("Location", "/");
    http.send(302, "text/plain", "");
  });
  http.begin();
  blelink::begin(AP_SSID);      // the Bluetooth name matches the Wi-Fi name: LathropLights
  ws.begin();
  ws.onEvent([](uint8_t num, WStype_t type, uint8_t* payload, size_t len) {
    if (type != WStype_TEXT) return;
    String line((const char*)payload, len);   // one command per message, same protocol as USB
    BufPrint reply;
    out = &reply;
    handleLine(line);
    out = &Serial;
    if (reply.s.length()) ws.sendTXT(num, reply.s);
  });
}

void loop() {
  esp_task_wdt_reset();
  http.handleClient();
  ws.loop();
  static String buf;
  while (Serial.available()) {
    char ch = Serial.read();
    if (ch == '\n') { handleLine(buf); buf = ""; }
    else if (buf.length() < 16384) buf += ch;
  }
  // Bluetooth: run each complete line from the phone, and send the reply back the same way.
  String bl;
  while (blelink::nextLine(bl)) {
    BufPrint reply;
    out = &reply;
    handleLine(bl);
    out = &Serial;
    blelink::send(reply.s);
  }
  blelink::poll();

  static uint32_t lastTick = 0;
  if (millis() - lastTick >= 250) {
    lastTick = millis();
    struct tm t;
    char letter = cfg.mode;
    if (localNow(t)) {
      String day = activeDayName(t);
      auto it = cfg.days.find(day.c_str());
      const Period* cur = nullptr;
      int nowMin = t.tm_hour * 60 + t.tm_min;
      if (it != cfg.days.end()) {
        int i = findPeriod(it->second.data(), it->second.size(), nowMin);
        if (i >= 0) cur = &it->second[i];
      }
      letter = lightLetter(cfg.mode, cur, nowMin);
    }
    if (letter != lastLetter) { lastLetter = letter; }
    lightsShow(letter);
  }
}
