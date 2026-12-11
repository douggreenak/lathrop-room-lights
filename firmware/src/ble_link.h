// Bluetooth (BLE) backup link for the phone app. It carries the same line protocol as USB and the
// WebSocket (PING, STATUS, GET, SET ...), so the app can keep working when the Wi-Fi link drops.
//
// One GATT service, laid out like the common "Nordic UART" service:
//   RX  6E400002-...  phone writes command bytes here (lines end with '\n'; long lines arrive in pieces)
//   TX  6E400003-...  the controller notifies reply bytes here (also split into pieces, '\n' ends a line)
// Like the controller's Wi-Fi network, it has no pairing or PIN.
//
// NimBLE calls back from its own task, so incoming bytes are only queued here; loop() runs the commands.
#pragma once
#include <Arduino.h>
#include <NimBLEDevice.h>
#include <freertos/semphr.h>

#define BLE_SVC_UUID "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
#define BLE_RX_UUID  "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"
#define BLE_TX_UUID  "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"

namespace blelink {
static const size_t MAX_LINE = 16384;           // same limit as the USB line buffer
static NimBLECharacteristic* tx = nullptr;
static SemaphoreHandle_t lock = nullptr;
static std::string rxBuf;                       // bytes from the phone not yet made into lines (guarded by lock)
static std::string txBuf;                       // reply bytes still to notify (loop task only)
static volatile bool connected = false;
static volatile bool txReset = false;           // a connection began or ended: drop a half-sent reply
static volatile uint16_t mtu = 23;
static uint32_t txStallSince = 0;

static void dropRx() { xSemaphoreTake(lock, portMAX_DELAY); rxBuf.clear(); xSemaphoreGive(lock); }

struct ServerCb : NimBLEServerCallbacks {
  void onConnect(NimBLEServer*, NimBLEConnInfo&) override {
    // No connection-speed request from this side: one arriving while the phone is still setting up the link
    // can stall that setup on some phones. The phone asks for a normal (balanced) speed once it is ready.
    mtu = 23; dropRx(); txReset = true; connected = true;
  }
  void onDisconnect(NimBLEServer*, NimBLEConnInfo&, int) override { connected = false; dropRx(); txReset = true; }
  void onMTUChange(uint16_t m, NimBLEConnInfo&) override { mtu = m; }
};

struct RxCb : NimBLECharacteristicCallbacks {
  void onWrite(NimBLECharacteristic* c, NimBLEConnInfo&) override {
    NimBLEAttValue v = c->getValue();
    xSemaphoreTake(lock, portMAX_DELAY);
    if (rxBuf.size() + v.length() <= MAX_LINE + 2) rxBuf.append((const char*)v.data(), v.length());
    else rxBuf.clear();                         // a runaway line: drop it rather than run out of memory
    xSemaphoreGive(lock);
  }
};

inline void begin(const char* name) {
  lock = xSemaphoreCreateMutex();
  NimBLEDevice::init(name);
  NimBLEDevice::setMTU(247);                    // bigger pieces: a whole schedule moves in about a second
  NimBLEServer* srv = NimBLEDevice::createServer();
  srv->setCallbacks(new ServerCb());
  srv->advertiseOnDisconnect(true);             // a phone that drops off can always find it again
  NimBLEService* svc = srv->createService(BLE_SVC_UUID);
  NimBLECharacteristic* rx = svc->createCharacteristic(BLE_RX_UUID, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_NR);
  rx->setCallbacks(new RxCb());
  tx = svc->createCharacteristic(BLE_TX_UUID, NIMBLE_PROPERTY::NOTIFY);
  svc->start();
  NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
  // Scan response first: flags (3) + the 128-bit UUID (18) leave no room for the name in the 31-byte advert,
  // so the name must go in the scan response. (With the old order the name did not fit and was lost.)
  adv->enableScanResponse(true);
  adv->setName(name);
  adv->addServiceUUID(BLE_SVC_UUID);
  adv->start();
}

inline bool isConnected() { return connected; }

// Takes the next complete command line from the phone, if one has arrived.
inline bool nextLine(String& line) {
  if (txReset) { txReset = false; txBuf.clear(); }
  xSemaphoreTake(lock, portMAX_DELAY);
  size_t i = rxBuf.find('\n');
  bool got = i != std::string::npos;
  if (got) { line = String(rxBuf.c_str(), i); rxBuf.erase(0, i + 1); }
  xSemaphoreGive(lock);
  return got;
}

// Queues a reply (one or more '\n'-ended lines) for the phone.
inline void send(const String& s) { if (connected && s.length()) txBuf.append(s.c_str(), s.length()); }

// Sends some queued reply bytes. Called every loop(); never waits for the radio. A notify the stack
// cannot take right now (its buffers are full) is tried again on the next pass.
inline void poll() {
  if (txBuf.empty()) { txStallSince = 0; return; }
  if (!connected) { txBuf.clear(); return; }
  size_t chunk = mtu > 3 ? mtu - 3 : 20;
  if (chunk > 244) chunk = 244;
  for (int n = 0; n < 8 && !txBuf.empty(); n++) {
    size_t len = txBuf.size() < chunk ? txBuf.size() : chunk;
    if (!tx->notify((const uint8_t*)txBuf.data(), len)) {
      if (!txStallSince) txStallSince = millis();
      else if (millis() - txStallSince > 5000) txBuf.clear();   // the link is stuck: give up on this reply
      return;
    }
    txStallSince = 0;
    txBuf.erase(0, len);
  }
}
}  // namespace blelink
