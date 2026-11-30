// Lathrop Room Lights: runs the bell schedule standalone and drives the lights.
// Configure over USB from the web page (web/index.html) using Chrome's Web Serial.
#include <Arduino.h>
#include <LittleFS.h>
#include <ArduinoJson.h>
#include <WiFi.h>
#include <time.h>
#include <vector>
#include <map>
#include <string>
#include "core.h"
#include "lights.h"
#include "secrets.h"   // WIFI_SSID / WIFI_PASS (not in git; copy secrets.example.h)

static const char* CONFIG_PATH = "/config.json";
static const char* DEFAULT_TZ = "AKST9AKDT,M3.2.0,M11.1.0";  // Alaska; change from the web page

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

static void saveConfigText(const String& text) {
  File f = LittleFS.open(CONFIG_PATH, "w");
  if (f) { f.print(text); f.close(); }
}

static void loadConfig() {
  File f = LittleFS.open(CONFIG_PATH, "r");
  if (!f) return;
  JsonDocument d;
  String err;
  if (!deserializeJson(d, f)) loadConfigFromJson(d, cfg, err);
  f.close();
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
  Serial.print("STATUS ");
  serializeJson(d, Serial);
  Serial.println();
}

static void handleLine(String line) {
  line.trim();
  if (!line.length()) return;
  if (line == "PING") { Serial.println("PONG"); return; }
  if (line == "STATUS") { printStatus(); return; }
  if (line == "GET") {
    File f = LittleFS.open(CONFIG_PATH, "r");
    Serial.print("CFG ");
    if (f) { while (f.available()) Serial.write(f.read()); f.close(); } else Serial.print("{}");
    Serial.println();
    return;
  }
  if (line.startsWith("SET ")) {
    JsonDocument d;
    String err;
    Config c;
    if (deserializeJson(d, line.substring(4))) { Serial.println("ERR invalid json"); return; }
    if (!loadConfigFromJson(d, c, err)) { Serial.println("ERR " + err); return; }
    cfg = c;
    saveConfigText(line.substring(4));
    applyTz();
    Serial.println("OK");
    return;
  }
  if (line == "WIFISCAN") {   // list the networks the ESP32 can hear (for troubleshooting)
    WiFi.disconnect();
    delay(200);
    int n = WiFi.scanNetworks();
    Serial.printf("scan result %d\n", n);
    for (int i = 0; i < n; i++) Serial.printf("NET %s ch%d rssi%d enc%d\n", WiFi.SSID(i).c_str(), WiFi.channel(i), WiFi.RSSI(i), (int)WiFi.encryptionType(i));
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    Serial.println("OK");
    return;
  }
  if (line.startsWith("TIME ")) {
    time_t t = (time_t)line.substring(5).toInt();
    if (t < 1700000000) { Serial.println("ERR bad time"); return; }
    setSystemTime(t);
    Serial.println("OK");
    return;
  }
  if (line.startsWith("MODE ") && line.length() >= 6) {
    cfg.mode = line[5];
    // persist the mode choice
    File f = LittleFS.open(CONFIG_PATH, "r");
    JsonDocument d;
    if (f) { deserializeJson(d, f); f.close(); }
    d["mode"] = String(cfg.mode);
    String out; serializeJson(d, out); saveConfigText(out);
    Serial.println("OK");
    return;
  }
  if (line.startsWith("LIGHT ")) {      // LIGHT <id> <RRGGBB>: set one light (needs per-light output on)
    if (!cfg.perLight) { Serial.println("ERR per-light output is off"); return; }
    int sp = line.indexOf(' ', 6);
    if (sp < 0) { Serial.println("ERR usage: LIGHT <id> <RRGGBB>"); return; }
    String id = line.substring(6, sp);
    String hex = line.substring(sp + 1); hex.trim();
    uint32_t rgb;
    if (!parseHex6(hex.c_str(), rgb)) { Serial.println("ERR bad color"); return; }
    for (const LightMap& l : cfg.lights) {
      if (l.id != id.c_str()) continue;
      char f[48];
      int n = formatMegaFrame(f, sizeof f, l.dataPin, l.start, l.count, rgb);
      if (!n) { Serial.println("ERR bad pin or pixel range"); return; }
      lightsSendFrame(f, n);
      Serial.println("OK");
      return;
    }
    Serial.println("ERR unknown light (is it mapped to an output and sent to the controller?)");
    return;
  }
  if (line.startsWith("DAY ")) {
    String v = line.substring(4); v.trim();
    dayOverride = (v == "auto") ? "" : v;
    Serial.println("OK");
    return;
  }
  Serial.println("ERR unknown command");
}

void setup() {
  Serial.begin(115200);
  LittleFS.begin(true);
  loadConfig();
  applyTz();
  lightsBegin();
  // The time comes from the network (NTP) over Wi-Fi. Until it arrives the schedule stays idle;
  // opening the web page also sets it (TIME command).
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
}

void loop() {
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
