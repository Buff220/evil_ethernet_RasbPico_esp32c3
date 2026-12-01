// ESP32-C3: WiFi <-> UART SLIP L2 bridge for the Pico usbnet  (v4 + BLE UART trigger)
// Wiring: ESP GPIO4 (RX) <- Pico GP8 (TX), ESP GPIO5 (TX) -> Pico GP9 (RX), GND common
//
// BLE UART (Nordic UART Service) runs alongside WiFi.
// Connect with any BLE terminal app (e.g. nRF Connect, Serial Bluetooth Terminal).
// Send "hello123" (with or without newline) to trigger the Pico HID keyboard sequence.
//
// Device name: "ESP-Bridge"

#include <WiFi.h>
#include "esp_wifi.h"
#include "esp_private/wifi.h"
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>

const char *SSID = "Katv1-5";
const char *PASS = "25022007";

#define BAUD 1500000
#define RXD 4
#define TXD 5

#define SLIP_END     0xC0
#define SLIP_ESC     0xDB
#define SLIP_ESC_END 0xDC
#define SLIP_ESC_ESC 0xDD
#define MAXF 1600

// Ethertype 0x88B8 = HID trigger to Pico
#define ETHERTYPE_HID_CMD_HI 0x88
#define ETHERTYPE_HID_CMD_LO 0xB8

// Nordic UART Service UUIDs
#define NUS_SERVICE_UUID        "6E400001-B5A3-F393-E0A9-E50E24DCCA9E"
#define NUS_RX_CHAR_UUID        "6E400002-B5A3-F393-E0A9-E50E24DCCA9E"  // phone writes here
#define NUS_TX_CHAR_UUID        "6E400003-B5A3-F393-E0A9-E50E24DCCA9E"  // ESP notifies here

#define TRIGGER_MAGIC "hello123"

// ---------- BLE state ----------
static BLEServer          *bleServer   = nullptr;
static BLECharacteristic  *txChar      = nullptr;  // ESP -> phone (notify)
static volatile bool       bleConnected = false;
static volatile bool       hidPending   = false;   // set by BLE callback, consumed in loop()

// BLE server callbacks (connection events)
class ServerCB : public BLEServerCallbacks {
  void onConnect(BLEServer *s) override {
    bleConnected = true;
    Serial.println("[BLE] client connected");
  }
  void onDisconnect(BLEServer *s) override {
    bleConnected = false;
    Serial.println("[BLE] client disconnected, restarting advertising");
    BLEDevice::startAdvertising();
  }
};

// BLE RX characteristic callback (phone -> ESP)
class RxCB : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic *c) override {
    String val = c->getValue().c_str();
    val.trim();
    Serial.printf("[BLE] received: '%s'\n", val.c_str());
    if (val == TRIGGER_MAGIC) {
      hidPending = true;
      // send acknowledgement back to phone
      if (txChar && bleConnected) {
        txChar->setValue("OK: triggering keyboard\n");
        txChar->notify();
      }
    } else {
      if (txChar && bleConnected) {
        txChar->setValue("ERR: unknown command\n");
        txChar->notify();
      }
    }
  }
};

void bleInit() {
  BLEDevice::init("ESP-Bridge");
  bleServer = BLEDevice::createServer();
  bleServer->setCallbacks(new ServerCB());

  BLEService *nus = bleServer->createService(NUS_SERVICE_UUID);

  // TX characteristic (ESP notifies phone)
  txChar = nus->createCharacteristic(
    NUS_TX_CHAR_UUID,
    BLECharacteristic::PROPERTY_NOTIFY
  );
  txChar->addDescriptor(new BLE2902());

  // RX characteristic (phone writes to ESP)
  BLECharacteristic *rxChar = nus->createCharacteristic(
    NUS_RX_CHAR_UUID,
    BLECharacteristic::PROPERTY_WRITE | BLECharacteristic::PROPERTY_WRITE_NR
  );
  rxChar->setCallbacks(new RxCB());

  nus->start();

  BLEAdvertising *adv = BLEDevice::getAdvertising();
  adv->addServiceUUID(NUS_SERVICE_UUID);
  adv->setScanResponse(true);
  adv->setMinPreferred(0x06);
  BLEDevice::startAdvertising();
  Serial.println("[BLE] advertising as 'ESP-Bridge' (Nordic UART Service)");
}

// ---------- SLIP ----------
SemaphoreHandle_t txMutex;
uint8_t hostMac[6];
volatile bool haveMac = false;

volatile uint32_t rxBytes     = 0;
volatile uint32_t frmFromPico = 0;
volatile uint32_t txFail      = 0;
volatile uint32_t frmToPico   = 0;
volatile uint32_t dhcpOut     = 0;
volatile uint32_t dhcpIn      = 0;
volatile uint32_t macMismatch = 0;
volatile uint32_t hidTriggers = 0;
int lastTxErr = 0;
uint32_t picoStats[7] = {0};

static bool wifiWasConnected = false;

void slipSend(const uint8_t *d, size_t n) {
  static uint8_t o[2 * MAXF + 4];
  if (xSemaphoreTake(txMutex, pdMS_TO_TICKS(100)) != pdTRUE) return;
  size_t k = 0;
  o[k++] = SLIP_END;
  for (size_t i = 0; i < n; i++) {
    uint8_t c = d[i];
    if      (c == SLIP_END) { o[k++] = SLIP_ESC; o[k++] = SLIP_ESC_END; }
    else if (c == SLIP_ESC) { o[k++] = SLIP_ESC; o[k++] = SLIP_ESC_ESC; }
    else                      o[k++] = c;
  }
  o[k++] = SLIP_END;
  Serial1.write(o, k);
  xSemaphoreGive(txMutex);
}

void sendHidTrigger(uint8_t cmd) {
  uint8_t f[15];
  memset(f, 0xFF, 6);
  memset(f + 6, 0x00, 6);
  f[12] = ETHERTYPE_HID_CMD_HI;
  f[13] = ETHERTYPE_HID_CMD_LO;
  f[14] = cmd;
  slipSend(f, sizeof(f));
  hidTriggers++;
  Serial.printf("[HID] trigger #%u sent to Pico\n", (unsigned)hidTriggers);
}

static bool udpPort(const uint8_t *f, size_t len, bool checkDst, uint16_t port) {
  if (len < 14 + 20 + 8) return false;
  if (f[12] != 0x08 || f[13] != 0x00) return false;
  if (f[14 + 9] != 17) return false;
  size_t ihl = (f[14] & 0x0F) * 4;
  if (len < 14 + ihl + 8) return false;
  const uint8_t *u = f + 14 + ihl;
  uint16_t p = checkDst ? ((u[2] << 8) | u[3]) : ((u[0] << 8) | u[1]);
  return p == port;
}

esp_err_t wifiRx(void *buf, uint16_t len, void *eb) {
  if (haveMac && len >= 14 && len <= 1514) {
    if (udpPort((const uint8_t *)buf, len, false, 67)) dhcpIn++;
    frmToPico++;
    slipSend((const uint8_t *)buf, len);
  }
  esp_wifi_internal_free_rx_buffer(eb);
  return ESP_OK;
}

void handleFrame(const uint8_t *f, size_t len) {
  if (len == 20 && f[12] == 0x88 && f[13] == 0xB5) {
    if (!haveMac) {
      memcpy(hostMac, f + 14, 6);
      haveMac = true;
      Serial.printf("\nhost MAC: %02X:%02X:%02X:%02X:%02X:%02X\n",
                    hostMac[0], hostMac[1], hostMac[2],
                    hostMac[3], hostMac[4], hostMac[5]);
    }
    return;
  }
  if (len == 14 + 28 && f[12] == 0x88 && f[13] == 0xB6) {
    memcpy(picoStats, f + 14, sizeof(picoStats));
    return;
  }
  if (!haveMac || len < 14) return;
  if (memcmp(f + 6, hostMac, 6) != 0) macMismatch++;
  if (udpPort(f, len, true, 67)) dhcpOut++;
  frmFromPico++;
  esp_err_t e = esp_wifi_internal_tx(WIFI_IF_STA, (void *)f, (uint16_t)len);
  if (e != ESP_OK) { txFail++; lastTxErr = e; }
}

void slipPoll() {
  static uint8_t b[MAXF];
  static size_t n = 0;
  static bool esc = false;
  while (Serial1.available()) {
    uint8_t c = Serial1.read();
    rxBytes++;
    if (c == SLIP_END) {
      if (n) handleFrame(b, n);
      n = 0; esc = false;
      continue;
    }
    if (esc) {
      c = (c == SLIP_ESC_END) ? SLIP_END : (c == SLIP_ESC_ESC) ? SLIP_ESC : c;
      esc = false;
    } else if (c == SLIP_ESC) { esc = true; continue; }
    if (n < MAXF) b[n++] = c;
  }
}

void ensureWifiConnected() {
  if (WiFi.status() == WL_CONNECTED) { wifiWasConnected = true; return; }
  wifiWasConnected = false;
  Serial.println("[WiFi] lost, reconnecting...");
  WiFi.disconnect(false);
  delay(500);
  WiFi.begin(SSID, PASS);
  uint32_t t = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t < 15000) {
    slipPoll(); delay(200); Serial.print(".");
  }
  if (WiFi.status() == WL_CONNECTED) {
    Serial.printf("\n[WiFi] reconnected, IP: %s\n", WiFi.localIP().toString().c_str());
    wifiWasConnected = true;
  } else {
    Serial.println("\n[WiFi] reconnect failed, retrying later");
  }
}

// ---------- setup ----------
void setup() {
  Serial.begin(115200);
  txMutex = xSemaphoreCreateMutex();

  // BLE starts first — works independently of WiFi
  bleInit();

  pinMode(RXD, INPUT_PULLUP);
  Serial1.setRxBufferSize(8192);
  Serial1.setTxBufferSize(4096);
  Serial1.begin(BAUD, SERIAL_8N1, RXD, TXD);

  Serial.print("waiting for pico MAC");
  uint32_t lastPrint = 0;
  while (!haveMac) {
    slipPoll(); delay(1);
    if (millis() - lastPrint > 1000) {
      lastPrint = millis();
      Serial.printf(" [rx bytes: %u]", (unsigned)rxBytes);
    }
  }
  Serial.println(" ok");

  WiFi.mode(WIFI_STA);
  esp_wifi_set_mac(WIFI_IF_STA, hostMac);
  WiFi.setSleep(false);
  WiFi.setAutoReconnect(true);
  WiFi.begin(SSID, PASS);
  Serial.print("wifi");
  uint32_t t = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t < 20000) {
    delay(300); Serial.print(".");
  }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    wifiWasConnected = true;
    Serial.printf("bridge mac: %s\n", WiFi.macAddress().c_str());
  }
}

// ---------- loop ----------
void loop() {
  slipPoll();
  ensureWifiConnected();

  // Consume BLE-triggered HID request (safe: main loop only)
  if (hidPending) {
    hidPending = false;
    sendHidTrigger(1);
  }

  static uint32_t lastReg = 0;
  if (millis() - lastReg > 200) {
    lastReg = millis();
    esp_wifi_internal_reg_rxcb(WIFI_IF_STA, wifiRx);
  }

  static uint32_t lastReady = 0;
  if (WiFi.status() == WL_CONNECTED && millis() - lastReady > 1000) {
    lastReady = millis();
    const uint8_t rdy[14] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF, 0,0,0,0,0,0, 0x88,0xB7};
    slipSend(rdy, sizeof(rdy));
  }

  static uint32_t lastStat = 0;
  if (millis() - lastStat > 3000) {
    lastStat = millis();
    Serial.printf("[pc->wifi frames=%u dhcpReq=%u txFail=%u err=0x%x macMismatch=%u hidTriggers=%u ble=%s | wifi->pc frames=%u | uartBytes=%u wifi=%d]\n",
                  (unsigned)frmFromPico, (unsigned)dhcpOut, (unsigned)txFail, lastTxErr,
                  (unsigned)macMismatch, (unsigned)hidTriggers,
                  bleConnected ? "connected" : "advertising",
                  (unsigned)frmToPico, (unsigned)rxBytes, (int)WiFi.status());
    Serial.printf("[PICO: rxBytesFromEsp=%u framesOk=%u framesBad=%u uartOverflow=%u usbSentToPc=%u usbDropped=%u framesFromPc=%u]\n",
                  (unsigned)picoStats[0], (unsigned)picoStats[1], (unsigned)picoStats[2],
                  (unsigned)picoStats[3], (unsigned)picoStats[4], (unsigned)picoStats[5],
                  (unsigned)picoStats[6]);
  }

  delay(1);
}
