// Bench land gateway on a spare BoatNode v1 board.
//
// Sends the beacon every 30 s, lists what it heard, answers SOS with a signed
// ACK (bench boards share BENCH_SHARED_KEY), and prints every frame it hears
// as one JSON line on USB serial so a laptop can log or forward it.
// Phase 2 moves this job to the SX1302 + Raspberry Pi listener.

#include <Arduino.h>
#include <TinyGPS++.h>
#include <esp_task_wdt.h>
#include "app/board.h"
#include "app/lora_radio.h"
#include "node/gateway_node.h"

namespace {

LoraRadio      radio;
GatewayNode    gw;
TinyGPSPlus    gps;
HardwareSerial gpsSerial(1);

bool benchKey(uint16_t, uint8_t key[16], void*) {
#if BENCH_SHARED_KEY
  memcpy(key, "BoatNodeBenchKey", 16);
  return true;
#else
  return false;
#endif
}

const char* typeName(uint8_t t) {
  switch (t) {
    case PKT_POS: return "pos"; case PKT_RELAY: return "relay"; case PKT_SOS: return "sos";
    case PKT_ACK: return "ack"; case PKT_CANCEL: return "cancel"; case PKT_BEACON: return "beacon";
    case PKT_HAVE: return "have"; case PKT_PACK: return "pack";
  }
  return "?";
}

void printFrame(const Frame& f, const uint8_t* raw, size_t len, float snr, void*) {
  Serial.printf("{\"type\":\"%s\",\"src\":%u,\"seq\":%u,\"hops\":%u,\"flags\":%u,\"ts\":%lu,\"snr\":%.1f",
                typeName(f.hdr.type), f.hdr.src, f.hdr.seq, f.hdr.hops, f.hdr.flags,
                (unsigned long)f.hdr.ts, snr);
  if (f.hdr.type == PKT_POS || f.hdr.type == PKT_RELAY || f.hdr.type == PKT_PACK || f.hdr.type == PKT_SOS)
    Serial.printf(",\"lat\":%.7f,\"lon\":%.7f,\"batt\":%u",
                  f.loc.lat1e7 / 1e7, f.loc.lon1e7 / 1e7, f.loc.batt_pc);
  if (f.hdr.type == PKT_RELAY || f.hdr.type == PKT_PACK) {
    Serial.print(",\"carried\":[");
    for (uint8_t i = 0; i < f.n_entries; ++i) {
      const RelayEntry& e = f.entries[i];
      Serial.printf("%s{\"src\":%u,\"seq\":%u,\"lat\":%.7f,\"lon\":%.7f,\"age_s\":%u,\"batt\":%u}",
                    i ? "," : "", e.src, e.seq, e.lat1e7 / 1e7, e.lon1e7 / 1e7, e.age_4s * 4u, e.batt_pc);
    }
    Serial.print("]");
  }
  Serial.print(",\"raw\":\"");
  for (size_t i = 0; i < len; ++i) Serial.printf("%02x", raw[i]);
  Serial.println("\"}");
}

uint32_t daysFromCivil(int y, unsigned m, unsigned d) {
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned)(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return (uint32_t)(era * 146097 + (int)doe - 719468);
}

}  // namespace

void setup() {
  Serial.begin(115200);
  neopixelWrite(PIN_LED, 20, 20, 20);
  if (!radio.begin()) { delay(2000); ESP.restart(); }
  gpsSerial.setRxBufferSize(1024);
  gpsSerial.begin(GPS_BAUD, SERIAL_8N1, PIN_GPS_RX, PIN_GPS_TX);
  gw.begin(ADDR_GATEWAY_MIN, &benchKey, &printFrame, nullptr, millis());
  esp_task_wdt_init(15, true);
  esp_task_wdt_add(nullptr);
  Serial.println("{\"gateway\":\"bench\",\"src\":65520}");
}

void loop() {
  const uint32_t now = millis();
  esp_task_wdt_reset();

  while (gpsSerial.available()) gps.encode(gpsSerial.read());
  if (gps.date.isUpdated() && gps.time.isUpdated() && gps.date.isValid() && gps.time.isValid() && gps.date.year() >= 2024)
    gw.set_unix_time(daysFromCivil(gps.date.year(), gps.date.month(), gps.date.day()) * 86400u +
                     gps.time.hour() * 3600u + gps.time.minute() * 60u + gps.time.second(), now);

  uint8_t buf[MAX_FRAME_LEN];
  float snr = 0, rssi = 0;
  for (size_t len; (len = radio.receive(buf, sizeof buf, &snr, &rssi)) != 0;) {
    gw.on_rx(buf, len, snr, now);
    neopixelWrite(PIN_LED, 0, 0, 40);
  }

  gw.tick(now);
  const size_t len = gw.peek_tx(buf);
  if (len && radio.channel_free()) { radio.send(buf, len); gw.tx_done(); }

  static uint32_t ledOff = 0;
  if (now - ledOff > 200) { neopixelWrite(PIN_LED, 0, 10, 0); ledOff = now; }
}
