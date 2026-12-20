#pragma once
// Pin map for the original BoatNode v1 PCB (KiCad v9 board, reviewed Jul 2026):
// ESP32-WROOM-32E + RFM95 (SX1276) + GY-NEO6MV2 + WS2812B + TP4056/AMS1117.
// These match the PCB netlist, not the older sketches (which had DIO0 = 26,
// DIO1 = 18 (the SPI clock), button = 0 and a discrete RGB LED).

// RFM95 on the ESP32 VSPI pins
#define PIN_LORA_SCK    18
#define PIN_LORA_MISO   19
#define PIN_LORA_MOSI   23
#define PIN_LORA_NSS    5
#define PIN_LORA_RST    14
#define PIN_LORA_DIO0   2    // strapping pin: needs the radio idle during flashing
#define PIN_LORA_DIO1   4

// GPS on UART1: ESP32 RX <- GPS TX, ESP32 TX -> GPS RX
#define PIN_GPS_RX      16
#define PIN_GPS_TX      17
#define GPS_BAUD        9600

// User / SOS button to GND (internal pull-up)
#define PIN_BUTTON      25

// WS2812B status light data in
#define PIN_LED         12

// Battery divider (1M / 1M + 100 nF) into IO34. NOT on the v1 PCB yet:
// build with -D HAS_BATT_SENSE=1 once the respin adds it.
#define PIN_BATT_ADC    34
#ifndef HAS_BATT_SENSE
#define HAS_BATT_SENSE  0
#endif
#define BATT_DIVIDER    2.0f
