// BoatNode v3 boat firmware for the original v1 PCB.
//
// All protocol decisions live in node/BoatNode (hardware-free, host-tested).
// This file only wires it to the radio, GPS, button, status light, battery
// sense, Bluetooth and the clock. No delay() in the radio path.
// What rests when, to save the battery: docs/boatnode-battery.md.

#include <Arduino.h>
#include <Preferences.h>
#include <TinyGPS++.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include <BLE2902.h>
#include <esp_task_wdt.h>
#include <esp_system.h>

#include "app/board.h"
#include "app/lora_radio.h"
#include "node/boat_node.h"
#include "node/gps_schedule.h"

#ifndef DEFAULT_JOURNEY_ACTIVE
#define DEFAULT_JOURNEY_ACTIVE 0
#endif

#ifndef BOATNODE_FW_VERSION
#define BOATNODE_FW_VERSION "3.0.0-dev"
#endif

namespace {

constexpr uint32_t WDT_TIMEOUT_S     = 15;
constexpr uint32_t SOS_HOLD_MS       = 3000;   // hold the button 3 s for SOS / cancel
constexpr uint32_t BATT_EVERY_MS     = 10000;
constexpr uint32_t BLE_NOTIFY_MS     = 1000;
constexpr uint32_t GPS_FIX_MAX_AGE_MS = 10000;
constexpr uint32_t CPU_MHZ           = 80;     // the least that Bluetooth works with
constexpr uint32_t LOOP_REST_MS      = 5;      // between two turns of loop(); a frame from the radio ends it
constexpr uint16_t BLE_CALL_EVERY    = 1600;   // in 0.625 ms: once a second. The library's own is every 20 to 40 ms

// Same service/characteristics as the earlier firmware so the app keeps working.
#define SERVICE_UUID   "4fafc201-1fb5-459e-8fcc-c5c9c331914b"
#define CHAR_DATA_UUID "beb5483e-36e1-4688-b7f5-ea07361b26a8"
#define CHAR_CMD_UUID  "8246d623-6447-4ec6-8c46-d2432924151a"

LoraRadio      radio;
BoatNode       node;
StatusLight    light;
TinyGPSPlus    gps;
GpsSchedule    gpsPlan;
HardwareSerial gpsSerial(1);
Preferences    prefs;

BLECharacteristic* dataChar = nullptr;
volatile bool bleConnected = false;
volatile bool phoneCame = false;        // set from the BLE task, shown in loop()
volatile int  pendingJourney = -1;      // set from the BLE task, applied in loop()
bool gpsLost = false;                   // the receiver once slept and never woke: it stays on from then on
bool supplyDipped = false;              // this start came after a brownout

uint16_t savedSosSeq = 0;
uint8_t  lbtTries = 0;
uint32_t nextTxTryMs = 0;

// ---------------------------------------------------------------------------
// Identity
// ---------------------------------------------------------------------------
void loadIdentity(BoatConfig& cfg) {
  prefs.begin("boat_cfg", false);

  uint32_t src = prefs.getUInt("mesh_src_id", 0);
  cfg.registered = src != 0 && src <= ADDR_BOAT_MAX;
  if (!cfg.registered) {
    // Not provisioned by the app yet: derive a stable id from the chip MAC.
    const uint64_t mac = ESP.getEfuseMac();          // bytes 0..5, byte 5 = last
    src = (uint32_t)((mac >> 32) & 0xFFFF) % ADDR_BOAT_MAX;
    if (src == 0) src = 1;
  }
  cfg.src = (uint16_t)src;

#if BENCH_SHARED_KEY
  memcpy(cfg.key, "BoatNodeBenchKey", 16);     // bench only: matches bench_gateway
  cfg.registered = true;
#else
  if (prefs.getBytes("hmac_secret", cfg.key, 16) != 16) {
    for (int i = 0; i < 16; i += 4) { const uint32_t r = esp_random(); memcpy(cfg.key + i, &r, 4); }
    prefs.putBytes("hmac_secret", cfg.key, 16);
  }
#endif

  savedSosSeq = prefs.getUShort("last_sos_seq", 0);
  cfg.last_sos_seq = savedSosSeq;
}

// ---------------------------------------------------------------------------
// GPS -> node
// ---------------------------------------------------------------------------
uint32_t daysFromCivil(int y, unsigned m, unsigned d) {
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned)(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return (uint32_t)(era * 146097 + (int)doe - 719468);
}

void pumpGps(uint32_t now) {
  while (gpsSerial.available()) gps.encode(gpsSerial.read());

  const bool position = gps.location.isUpdated();   // a new one came in
  const bool fix = gps.location.isValid() && gps.location.age() < GPS_FIX_MAX_AGE_MS;
  node.set_fix(fix,
               (int32_t)(gps.location.lat() * 1e7),
               (int32_t)(gps.location.lng() * 1e7),
               gps.speed.isValid() ? (uint16_t)(gps.speed.mps() * 100) : 0,
               gps.course.isValid() ? (uint16_t)(gps.course.deg() * 100) : 0);

  if (gps.date.isUpdated() && gps.time.isUpdated() && gps.date.isValid() &&
      gps.time.isValid() && gps.date.year() >= 2024) {
    const uint32_t unix_s = daysFromCivil(gps.date.year(), gps.date.month(), gps.date.day()) * 86400u +
                            gps.time.hour() * 3600u + gps.time.minute() * 60u + gps.time.second();
    if (position || gpsPlan.untouched()) node.set_unix_time(unix_s, now);
  }
  static uint32_t sentences = 0;
  if (gps.passedChecksum() != sentences) { sentences = gps.passedChecksum(); gpsPlan.heard(position, now); }
}

// Lets the receiver sleep between our sends. The button wakes it 3 s before that is an SOS: mostly enough for a new position.
void restGps(uint32_t now) {
  const bool needed = node.sos_phase() == SosPhase::ACTIVE || bleConnected || digitalRead(PIN_BUTTON) == LOW;
  const auto what = gpsPlan.tick(needed, node.next_location_in(now), now);
  if (gpsPlan.lost() && !gpsLost) prefs.putBool("gps_lost", gpsLost = true);
  switch (what) {
    case GpsSchedule::Do::NOTHING: break;
    case GpsSchedule::Do::WAKE:    gpsSerial.write((uint8_t)0xFF); break;
    case GpsSchedule::Do::SLEEP: {
      uint8_t msg[GPS_SLEEP_LEN];
      gpsSerial.write(msg, gps_sleep_message(gpsPlan.sleep_ms(), msg));
      break;
    }
  }
}

// ---------------------------------------------------------------------------
// Battery
// ---------------------------------------------------------------------------
uint8_t readBatteryPct() {
#if HAS_BATT_SENSE
  const float v = analogReadMilliVolts(PIN_BATT_ADC) * BATT_DIVIDER / 1000.0f;
  if (v <= 3.3f) return 0;
  if (v >= 4.15f) return 100;
  return (uint8_t)((v - 3.3f) / (4.15f - 3.3f) * 100.0f);
#else
  return BATT_UNKNOWN;            // v1 PCB has no divider yet
#endif
}

// ---------------------------------------------------------------------------
// Button: hold 3 s = SOS; hold 3 s again while SOS is active = cancel
// ---------------------------------------------------------------------------
void pollButton(uint32_t now) {
  static uint32_t downSince = 0;
  static bool fired = false;
  const bool down = digitalRead(PIN_BUTTON) == LOW;
  if (!down) { downSince = 0; fired = false; return; }
  if (downSince == 0) downSince = now;
  if (!fired && now - downSince >= SOS_HOLD_MS) {
    fired = true;
    if (node.sos_phase() == SosPhase::ACTIVE) {
      node.cancel_sos(now);
    } else {
      node.trigger_sos(/*reason=*/0, /*user_id=*/0, now);
      if (node.sos_seq() != savedSosSeq) {
        savedSosSeq = node.sos_seq();
        prefs.putUShort("last_sos_seq", savedSosSeq);
      }
    }
  }
}

// ---------------------------------------------------------------------------
// Status light (WS2812B). The codes: node/status_light.h, docs/boatnode-light.md
// ---------------------------------------------------------------------------
void writeLight(Rgb c) {
  static Rgb last;                                   // it keeps its colour by itself
  if (c != last) { neopixelWrite(PIN_LED, c.r, c.g, c.b); last = c; }
}

void showLight(uint32_t now) {
  if (phoneCame) { phoneCame = false; light.phone(now); }
  // The v1 board can't measure its battery. All it notices is a supply too weak to carry a send: the restart after it.
  if (supplyDipped && now >= LIGHT_BROWNOUT_MS) supplyDipped = false;
  writeLight(light.show(node.light(now), node.battery_low() || supplyDipped, now));
}

const char* linkText(uint32_t now) {
  if (node.sos_phase() == SosPhase::ACTIVE) return "SOS";
  if (node.sos_phase() == SosPhase::ACKED)  return "SOS-ACK";
  switch (node.link(now)) {
    case LinkPhase::IN_RANGE: return "InRange";
    case LinkPhase::RELAYED:  return "Relayed";
    default:                  return "Alone";
  }
}

// ---------------------------------------------------------------------------
// Bluetooth (unchanged service so the current app still connects)
// TODO(phase 1b): crew/owner auth (ble/auth) before allowing SOS over BLE.
// ---------------------------------------------------------------------------
class ServerCB : public BLEServerCallbacks {
  void onConnect(BLEServer*) override { bleConnected = true; phoneCame = true; }
  void onDisconnect(BLEServer* s) override { bleConnected = false; s->startAdvertising(); }
};

class CmdCB : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* c) override {
    const std::string v = c->getValue();
    if (v == "START_JOURNEY") pendingJourney = 1;
    else if (v == "END_JOURNEY") pendingJourney = 0;
  }
};

void startBle() {
  BLEDevice::init("Neduvaai-Node");
  BLEServer* server = BLEDevice::createServer();
  server->setCallbacks(new ServerCB());
  BLEService* svc = server->createService(SERVICE_UUID);
  dataChar = svc->createCharacteristic(CHAR_DATA_UUID,
      BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_NOTIFY);
  dataChar->addDescriptor(new BLE2902());
  BLECharacteristic* cmd = svc->createCharacteristic(CHAR_CMD_UUID, BLECharacteristic::PROPERTY_WRITE);
  cmd->setCallbacks(new CmdCB());
  svc->start();
  BLEDevice::getAdvertising()->addServiceUUID(SERVICE_UUID);
  BLEDevice::getAdvertising()->setMinInterval(BLE_CALL_EVERY);
  BLEDevice::getAdvertising()->setMaxInterval(BLE_CALL_EVERY);
  BLEDevice::getAdvertising()->start();
}

void notifyBle(uint32_t now) {
  static uint32_t last = 0;
  if (!bleConnected || now - last < BLE_NOTIFY_MS) return;
  last = now;
  char msg[96];
  snprintf(msg, sizeof msg, "S:%u,Lat:%.5f,Lon:%.5f,Bat:%d,St:%s,Id:%u",
           (unsigned)gps.satellites.value(), gps.location.lat(), gps.location.lng(),
           (int)readBatteryPct(), linkText(now), (unsigned)node.src());
  dataChar->setValue((uint8_t*)msg, strlen(msg));
  dataChar->notify();
}

// ---------------------------------------------------------------------------
// USB provisioning (needs the board on a cable, so physical access).
//   ID?                          -> "ID <mesh id>"
//   STATUS?                      -> "STATUS id=.. fw=.. provisioned=.. fix=.. sats=.. bat=.. link=.. journey=.. light=.. gps=.."
//                                   (the admin console's "Read board over USB")
//   PROVISION <id> <32 hex>      -> stores id + secret, replies "OK", restarts
// tools/provision_boat.py drives this and registers the same values in Supabase.
// The secret is never printed.
// ---------------------------------------------------------------------------
int hexNibble(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

void handleUsbLine(const char* line) {
  if (strcmp(line, "ID?") == 0) {
    Serial.printf("ID %u\n", (unsigned)node.src());
    return;
  }
  if (strcmp(line, "STATUS?") == 0) {
    const uint32_t now = millis();
    const bool fix = gps.location.isValid() && gps.location.age() < 60000;     // it may be asleep
    Serial.printf("STATUS id=%u fw=%s provisioned=%d fix=%d sats=%u bat=%d link=%s journey=%d light=%s gps=%s\n",
                  (unsigned)node.src(), BOATNODE_FW_VERSION, prefs.isKey("mesh_src_id") ? 1 : 0,
                  fix ? 1 : 0, (unsigned)gps.satellites.value(), (int)readBatteryPct(),
                  linkText(now), node.journey() ? 1 : 0, light_name(node.light(now)),
                  gpsPlan.always_on() ? "wont-sleep" : gpsPlan.asleep() ? "asleep" : "on");
    return;
  }
  unsigned id = 0;
  char keyHex[40] = {0};
  if (sscanf(line, "PROVISION %u %39s", &id, keyHex) == 2) {
    uint8_t key[16];
    bool ok = id >= 1 && id <= ADDR_BOAT_MAX && strlen(keyHex) == 32;
    for (int i = 0; ok && i < 16; ++i) {
      const int hi = hexNibble(keyHex[2 * i]), lo = hexNibble(keyHex[2 * i + 1]);
      if (hi < 0 || lo < 0) ok = false; else key[i] = (uint8_t)(hi << 4 | lo);
    }
    if (!ok) { Serial.println("ERR bad id or key"); return; }
    prefs.putUInt("mesh_src_id", id);
    prefs.putBytes("hmac_secret", key, 16);
    prefs.putUShort("last_sos_seq", 0);
    prefs.putBool("gps_lost", false);                // perhaps it got another receiver
    Serial.println("OK");
    Serial.flush();
    delay(100);
    ESP.restart();
  }
  if (line[0]) Serial.println("ERR unknown command");
}

void pollUsb() {
  static char buf[80];
  static uint8_t n = 0;
  while (Serial.available()) {
    const char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c == '\n') { buf[n] = 0; handleUsbLine(buf); n = 0; }
    else if (n < sizeof(buf) - 1) buf[n++] = c;
  }
}

// ---------------------------------------------------------------------------
// Radio pump: receive everything, send one queued frame when the channel is free
// ---------------------------------------------------------------------------
void pumpRadio(uint32_t now) {
  uint8_t buf[MAX_FRAME_LEN];
  float snr = 0, rssi = 0;
  for (size_t len; (len = radio.receive(buf, sizeof buf, &snr, &rssi)) != 0;)
    node.on_rx(buf, len, snr, now);

  if ((int32_t)(now - nextTxTryMs) < 0) return;
  const size_t len = node.peek_tx(buf, now);
  if (!len) { lbtTries = 0; return; }
  static uint8_t lastHead[10];                       // type to time: another frame than last time counts its own tries
  if (memcmp(lastHead, buf + 2, sizeof lastHead) != 0) { memcpy(lastHead, buf + 2, sizeof lastHead); lbtTries = 0; }

  // Listen before talk. How long to insist depends on the frame: see BoatNode.
  if (!node.tx_anyway(lbtTries) && !radio.channel_free()) {
    if (lbtTries < 255) ++lbtTries;
    nextTxTryMs = now + node.tx_backoff_ms();
    return;
  }
  lbtTries = 0;
  light.pause();
  writeLight(Rgb{});          // a flash would last as long as the send
  radio.send(buf, len);       // a failed send is dropped; locations repeat anyway
  node.tx_done();
}

// ---------------------------------------------------------------------------
// Rest: the chip waits between two turns of loop() instead of going round and round
// ---------------------------------------------------------------------------
TaskHandle_t loopHandle = nullptr;

void IRAM_ATTR endRest() {
  BaseType_t higher = pdFALSE;
  if (loopHandle) vTaskNotifyGiveFromISR(loopHandle, &higher);
  if (higher == pdTRUE) portYIELD_FROM_ISR();
}

void rest() { ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(LOOP_REST_MS)); }

}  // namespace

void setup() {
  setCpuFrequencyMhz(CPU_MHZ);
  loopHandle = xTaskGetCurrentTaskHandle();            // Arduino runs setup() and loop() in the same one
  Serial.begin(115200);
  pinMode(PIN_BUTTON, INPUT_PULLUP);
  writeLight(Rgb{20, 20, 20});                       // white and steady: starting
  supplyDipped = esp_reset_reason() == ESP_RST_BROWNOUT;

  BoatConfig cfg;
  loadIdentity(cfg);

  bool ok = false;
  for (int i = 0; i < 3 && !ok; ++i) { ok = radio.begin(endRest); if (!ok) delay(500); }
  if (!ok) {
    // Slow red, again after each restart: the box is broken. An SOS is red too, but fast.
    for (int i = 0; i < 3; ++i) { writeLight(Rgb{120, 0, 0}); delay(1000); writeLight(Rgb{}); delay(1000); }
    ESP.restart();                                   // the radio is the whole point
  }

  gpsSerial.setRxBufferSize(1024);                   // covers a 0.6 s blocking send at 9600 baud
  gpsSerial.begin(GPS_BAUD, SERIAL_8N1, PIN_GPS_RX, PIN_GPS_TX);
  analogReadResolution(12);

  gpsLost = prefs.getBool("gps_lost", false);
  gpsPlan.begin(millis(), gpsLost);

  node.begin(cfg, millis());
  // A crash, a watchdog reset or a dip in the supply at sea must not end the
  // tracking. Switching the board on does: a journey starts in the app.
  const bool restarted = esp_reset_reason() != ESP_RST_POWERON;
  const bool journey = DEFAULT_JOURNEY_ACTIVE || (restarted && prefs.getBool("journey", false));
  if (!journey) prefs.putBool("journey", false);
  node.set_journey(journey);
  node.set_battery(readBatteryPct());

  startBle();

  // Brownout detector stays enabled (Arduino-ESP32 default). Task watchdog:
  esp_task_wdt_init(WDT_TIMEOUT_S, true);
  esp_task_wdt_add(nullptr);

  Serial.printf("[boat] v3 mesh id %u, journey %s\n", cfg.src, journey ? "on" : "off");
}

void loop() {
  const uint32_t now = millis();
  esp_task_wdt_reset();

  if (pendingJourney >= 0) {
    const bool on = pendingJourney == 1;
    pendingJourney = -1;
    node.set_journey(on);
    prefs.putBool("journey", on);
  }

  pumpGps(now);
  pollButton(now);
  pollUsb();

  static uint32_t lastBatt = 0;
  if (now - lastBatt >= BATT_EVERY_MS) { lastBatt = now; node.set_battery(readBatteryPct()); }

  node.tick(now);
  pumpRadio(now);
  showLight(now);
  notifyBle(now);
  restGps(now);
  rest();
}
