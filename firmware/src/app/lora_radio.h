#pragma once
#include <stdint.h>
#include <stddef.h>

// Thin wrapper over RadioLib for the RFM95 (SX1276) on the v1 board.
// One program owns the radio; it stays on the shared mesh channel
// (865.2 MHz, SF9, 125 kHz, CR 4/5, sync word 0x12) and goes back to
// receiving after every send or channel check.

class LoraRadio {
public:
  // `woken` is called from the radio's interrupt, when a frame has come in: it has to be in IRAM.
  bool begin(void (*woken)() = nullptr);

  // A frame arrived since the last call. Copies it to buf and returns its
  // length (0 if nothing, or if it was damaged). snr/rssi are set on success.
  size_t receive(uint8_t* buf, size_t max, float* snr_db, float* rssi_dbm);

  // Listen-before-talk: false if the channel is busy right now.
  bool channel_free();

  // Blocking send (up to ~0.6 s at SF9), then back to receive.
  bool send(const uint8_t* buf, size_t len);
};
