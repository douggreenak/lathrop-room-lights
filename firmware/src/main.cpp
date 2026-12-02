// Lathrop Room Lights: runs the bell schedule standalone and drives the lights.
// Configure from the web page: over Wi-Fi (phone joins the LathropLights network, opens http://192.168.4.1/)
// or over USB from a computer using Chrome's Web Serial. Both speak the same line protocol.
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
#include "secrets.h"   // WIFI_SSID / WIFI_PASS (not in git; copy secrets.example.h)
#include "web_page.h"  // the web page, gzipped (generated from ../web/index.html by embed_web.py)

// The controller makes its own Wi-Fi network so a phone can open the page with no cable.
// Join it, then browse to http://192.168.4.1/. It has no password. To add one, define AP_PASS (8+ characters) in secrets.h.
#ifndef AP_SSID
#define AP_SSID "LathropLights"
#endif
#ifndef AP_PASS
#define AP_PASS nullptr   // open network
#endif

static const char* CONFIG_PATH = "/config.json";
// Used until a schedule is sent from the web page: the Lathrop HS bell schedule (Mon/Fri share one;
// lunch is not a class, so it is left out and shows the rainbow like the passing periods).
static const char* DEFAULT_CONFIG = "{\"week\":[\"\",\"MonFri\",\"Tuesday\",\"Wednesday\",\"Thursday\",\"MonFri\",\"\"],\"days\":{\"MonFri\":[[\"Period 1\",\"07:30\",\"08:24\"],[\"Period 2\",\"08:31\",\"09:25\"],[\"Period 3\",\"09:32\",\"10:26\"],[\"Period 4\",\"11:04\",\"11:58\"],[\"Period 5\",\"12:05\",\"12:59\"],[\"Period 6\",\"13:06\",\"14:00\"]],\"Tuesday\":[[\"Extension\",\"07:30\",\"08:05\"],[\"Period 1\",\"08:13\",\"09:26\"],[\"Period 2\",\"09:34\",\"10:47\"],[\"Period 4\",\"11:26\",\"12:39\"],[\"Period 5\",\"12:47\",\"14:00\"]],\"Wednesday\":[[\"Extension\",\"07:30\",\"08:05\"],[\"Period 2\",\"08:13\",\"09:26\"],[\"Period 3\",\"09:34\",\"10:47\"],[\"Period 5\",\"11:26\",\"12:39\"],[\"Period 6\",\"12:47\",\"14:00\"]],\"Thursday\":[[\"Extension\",\"07:30\",\"08:05\"],[\"Period 1\",\"08:13\",\"09:26\"],[\"Period 3\",\"09:34\",\"10:47\"],[\"Period 4\",\"11:26\",\"12:39\"],[\"Period 6\",\"12:47\",\"14:00\"]],\"Short\":[]}}";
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
  return dayOverride.length() ? dayOverride : cfg.week[t.tm_wday];
}

static void printStatus() {
  struct tm t;
  JsonDocument d;
  d["fw"] = 2;
  d["perLight"] = cfg.perLight;
  d["lights"] = (int)cfg.lights.size();
  d["timeValid"] = timeValid;
  d["wifi"] = WiFi.status() == WL_CONNECTED;
  d["wifiStatus"] = (int)WiFi.status();   // 3 = connected, 1 = network not found, 4 = wrong password/failed
  if (WiFi.status() == WL_CONNECTED) d["ip"] = WiFi.localIP().toString();
  d["ap"] = AP_SSID;
  d["mode"] = String(cfg.mode);
  d["letter"] = String(lastLetter ? lastLetter : '-');
  if (localNow(t)) {
    char buf[32];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &t);
    d["now"] = buf;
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
  if (line == "WIFISCAN") {   // list the networks the ESP32 can hear (for troubleshooting)
    WiFi.disconnect();
    delay(200);
    int n = WiFi.scanNetworks();
    out->printf("scan result %d\n", n);
    for (int i = 0; i < n; i++) out->printf("NET %s ch%d rssi%d enc%d\n", WiFi.SSID(i).c_str(), WiFi.channel(i), WiFi.RSSI(i), (int)WiFi.encryptionType(i));
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    out->println("OK");
    return;
  }
  if (line.startsWith("TIME ")) {
    time_t t = (time_t)line.substring(5).toInt();
    if (t < 1700000000) { out->println("ERR bad time"); return; }
    setSystemTime(t);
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
  LittleFS.begin(true);
  loadConfig();
  applyTz();
  lightsBegin();
  // The time comes from the network (NTP) over Wi-Fi. Until it arrives the schedule stays idle;
  // opening the web page also sets it (TIME command).
  WiFi.mode(WIFI_AP_STA);       // own network for the phone + (optionally) the school network for NTP
  WiFi.softAP(AP_SSID, AP_PASS);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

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
  http.handleClient();
  ws.loop();
  static String buf;
  while (Serial.available()) {
    char ch = Serial.read();
    if (ch == '\n') { handleLine(buf); buf = ""; }
    else if (buf.length() < 16384) buf += ch;
  }

  // Start (or keep) NTP once Wi-Fi is up; the SNTP client then re-syncs by itself every hour.
  static uint32_t lastNet = 0;
  static bool ntpStarted = false;
  if (millis() - lastNet >= 2000) {
    lastNet = millis();
    if (WiFi.status() == WL_CONNECTED) {
      if (!ntpStarted) { configTzTime(cfg.tz.c_str(), "pool.ntp.org", "time.google.com", "time.nist.gov"); ntpStarted = true; }
      if (time(nullptr) > 1700000000) timeValid = true;
    } else if (millis() > 20000 && (millis() / 2000) % 15 == 0) {
      WiFi.reconnect();   // belt and braces: retry every ~30 s while offline
    }
  }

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
