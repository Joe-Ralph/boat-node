#include "app/lora_radio.h"
#include "app/board.h"
#include "mesh/constants.h"
#include <Arduino.h>
#include <SPI.h>
#include <RadioLib.h>
#include <string.h>

namespace {
SX1276 radio = new Module(PIN_LORA_NSS, PIN_LORA_DIO0, PIN_LORA_RST, PIN_LORA_DIO1);
volatile bool dio0_flag = false;
void (*on_wake)() = nullptr;
void IRAM_ATTR on_dio0() { dio0_flag = true; if (on_wake) on_wake(); }

void rearm() {
  dio0_flag = false;          // TX-done / CAD-done also fire DIO0
  radio.startReceive();
}
}  // namespace

bool LoraRadio::begin(void (*woken)()) {
  on_wake = woken;
  SPI.begin(PIN_LORA_SCK, PIN_LORA_MISO, PIN_LORA_MOSI, PIN_LORA_NSS);
  const int16_t st = radio.begin(MESH_FREQ_MHZ, MESH_BW_KHZ, MESH_SF, MESH_CR,
                                 MESH_SYNC_WORD, MESH_TX_DBM, MESH_PREAMBLE);
  if (st != RADIOLIB_ERR_NONE) {
    Serial.printf("[radio] init failed: %d\n", st);
    return false;
  }
  radio.setCRC(true);
  radio.setCurrentLimit(120);          // RadioLib leaves it at 60 mA, and 17 dBm takes about 87
  radio.setDio0Action(on_dio0, RISING);
  rearm();
  return true;
}

size_t LoraRadio::receive(uint8_t* buf, size_t max, float* snr_db, float* rssi_dbm) {
  if (!dio0_flag) return 0;
  dio0_flag = false;
  const size_t len = radio.getPacketLength();
  if (len == 0 || len > max) { rearm(); return 0; }
  const int16_t st = radio.readData(buf, len);
  if (snr_db)   *snr_db = radio.getSNR();
  if (rssi_dbm) *rssi_dbm = radio.getRSSI();
  rearm();
  return st == RADIOLIB_ERR_NONE ? len : 0;
}

bool LoraRadio::channel_free() {
  // A packet is coming in: the channel is busy, and a scan would leave RX and lose it.
  if (radio.getModemStatus() & 0x03) return false;       // signal detected / synchronized
  const int16_t st = radio.scanChannel();
  rearm();
  return st == RADIOLIB_CHANNEL_FREE;
}

bool LoraRadio::send(const uint8_t* buf, size_t len) {
  uint8_t tmp[MAX_FRAME_LEN];
  if (len > sizeof(tmp)) return false;
  memcpy(tmp, buf, len);
  const int16_t st = radio.transmit(tmp, len);
  rearm();
  if (st != RADIOLIB_ERR_NONE) Serial.printf("[radio] send failed: %d\n", st);
  return st == RADIOLIB_ERR_NONE;
}
