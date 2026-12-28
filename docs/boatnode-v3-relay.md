# BoatNode: gateway beacon and in-range relay plan (original board)

> **Status (20 Dec 2026):** phases 0, 1 and 2 are implemented on branch `claude/boatnode-hybrid-v3`:
> firmware (firmware/src), Pi listener (gateway/pi-listener), backend (backend/migrations v11 +
> supabase/functions/mesh-ingest), provisioning (firmware/tools/provision_boat.py). Host tests,
> a fleet simulation and a local-Postgres run pass; not yet flashed or run on the Pi. The beacon lists acknowledgements in two groups (heard directly /
> carried by a relay), so a boat that land only hears through a neighbour never counts itself in range.

>
> **28 Dec 2026:** sending moments, carrying, acknowledgements and SOS repeats changed: see
> [boatnode-v3-slots.md](boatnode-v3-slots.md). Where the two differ, that one holds.

Date: 20 Dec 2026. Repo: Joe-Ralph/boat-node. Builds on the May branch `feat/boatnode-backend-v10`.

## Goal

The land gateway sits at the harbour.

- **In range:** a boat sends its own location straight to the gateway. It also collects location packets it hears from boats that are out of range and passes them on to the gateway along with its own.
- **Out of range:** a boat broadcasts its location to the boats nearby and asks them to pass it on.
- **SOS:** an SOS always goes out right away, gets repeated by every boat that hears it, and keeps repeating until land acknowledges it.

Hardware stays the original v1 board: ESP32-WROOM-32E, RFM95 (SX1276), GY-NEO6MV2 GPS, TP4056, WS2812B, CH340C. No new chips, except a low-dropout regulator in place of the AMS1117 (see part 7).

## 1. Architecture decisions

| # | Decision | Choice | Why |
|---|---|---|---|
| D1 | Radio stack on boats | RadioLib only. LMIC and LoRaWAN come out of the boat firmware. | One RFM95 can't serve two libraries. This fixes v1 critical issue 5 with no second radio. |
| D2 | Land gateway | **Recommended:** your existing SX1302 gateway on the Pi, switched to the private mesh channel and run by a small listener script instead of ChirpStack. **Fallback:** a second BoatNode board with WiFi, running shore firmware. | You already own the SX1302 and it costs nothing more. It has a better receiver and can transmit beacons. The fallback board costs about one boat node, and a second harbour could use one. |
| D3 | Channel | One channel: 865.2 MHz, SF9, BW125, CR4/5, private sync word 0x12. | Every node, the gateway included, hears everything on the same settings. That keeps the protocol simple. |
| D4 | Knowing you're in range | Gateway beacon, plus acknowledgements of the boat's own sends (part 3). | "Joined LoRaWAN once" can't tell when a boat has sailed out. |
| D5 | Hops | Phase 1 is one relay hop, as you described it: an out-of-range boat goes through an in-range boat to land. Phase 3 adds up to 3 hops using a hop count to land. | Ship the simple case first. Multi-hop builds on the same packets. |
| D6 | Security | Keep HMAC on SOS, SOS acknowledgements and cancels. The signature covers only the fields that never change; hops and TTL are left out of it. Relays never check HMAC. | Fixes the May branch bug where every relayed SOS fails its check. |
| D7 | Time | Timestamps come from GPS time on boats and from the gateway clock in beacons. | Fixes boats rejecting each other because uptime was used as the time. |

### Gateway option D2, recommended

- In `global_conf.json`, set `lorawan_public: false` (sync word 0x12) and put one channel at 865.2 MHz. SF9 is covered by the multi-SF channels. Check this on the bench: on the SX1302, the sync word setting applies to both receive and transmit.
- Run the Semtech UDP packet forwarder and stop ChirpStack. A Python service of about 200 lines on the Pi will:
  - take received frames (PUSH_DATA) and post the raw bytes, RSSI and SNR to a Supabase edge function, `mesh-ingest`
  - send a BEACON every 30 s through PULL_RESP, carrying the acknowledgements from part 2
  - send signed SOS acknowledgements that the backend returns.
- Your SX1302 currently listens on 865.0625, 865.4025 and 865.985 MHz for LoRaWAN. Those channels go away.

## 2. Packets (protocol v3, little-endian, packed)

The header is 14 bytes and every frame has it:

```
magic u8 = 0xBA | ver u8 = 0x03 | type u8 | flags u8 | src u16 | seq u16 | ts u32 | hops u8 | ttl u8
```

- `flags`: bit0 IN_RANGE, bit1 RELAY_REQ, bit2 JOURNEY, bit3 GPS_FIX, bit4 LOW_BATT.
- `seq` counts up for each sender and each type. It never stays at 0.
- The CRC16 covers the whole frame, and relays recompute it.
- The HMAC is computed with hops and ttl set to 0.

| Type | Sent by | Contents after header | Bytes | Airtime (SF9) |
|---|---|---|---|---|
| POS 0x01 | boat | lat i32, lon i32, spd u16, hdg u16, batt u8, gw_hops u8, crc | 30 | ~226 ms |
| RELAY 0x05 | in-range boat | own POS fields + count u8 + up to 6 entries {src u16, seq u16, lat i32, lon i32, age u8 (4 s units), batt u8} + crc | 73 (3 entries) / 115 (6) | ~431 / ~615 ms |
| BEACON 0x06 | gateway | n_direct u8 + n_relayed u8 + up to 8 {src u16, seq u16} + crc | 18–50 | ~206–328 ms |
| SOS 0x02 | boat | lat, lon, spd, hdg, batt, reason u8, trigger_user u16, hmac4, crc | 36 | ~267 ms |
| ACK 0x03 | gateway | ack_src u16, ack_seq u16, status u8, hmac4, crc | 25 | ~206 ms |
| CANCEL 0x04 | boat | cancel_seq u16, trigger_user u16, hmac4, crc | 24 | ~206 ms |

The boat's name and user id are no longer sent over the air, because the backend looks them up from `src`. That cuts POS from 46 to 30 bytes.

**Channel load:** 30 boats sending POS every 120 s plus a beacon every 30 s comes to about 7% of the channel. That's well inside what a shared LoRa channel handles. India's 2021 rules for 865–868 MHz do set limits on time on air: see the end of boatnode-v3-slots.md.

## 3. Link state machine (boat)

States: `IN_RANGE`, `RELAYED` (a neighbour is relaying for me), `ISOLATED` (no gateway, no neighbour).

- **Enter IN_RANGE** after a beacon with `hops == 0` is heard directly, with SNR at least 3 dB above the SF9 floor (about −9.5 dB), **and** at least one of the boat's last 3 sends has been acknowledged in a beacon. Until it's confirmed, the boat keeps behaving as out of range.
- **Leave IN_RANGE** after 3 beacons in a row are missed (90 s), or 3 own sends in a row go unacknowledged. The second rule catches the case where the boat can hear land but land can't hear the boat.
- **RELAYED:** the boat is out of range, but a RELAY frame from a neighbour in the last 5 min held this boat's own `src`/`seq`.
- **ISOLATED:** anything else.

Unit-test the hysteresis on the host with the native test environment.

## 4. Boat behaviour by state

**In range**
1. Every POS interval (120 s ±20 s random offset), send a RELAY frame. It carries the boat's own position plus pending neighbour entries, or a plain POS if there are none.
2. Neighbour entries are the latest relay-request POS heard from each boat. Keep them in the existing 30-entry nearby cache, one row per `src`, newest `seq` wins.
3. Send early if 4 or more entries are pending, after a random wait of 0.5–2 s.
4. **Suppression:** if the boat overhears another in-range boat's RELAY that already holds entry X at the same or a newer `seq`, it drops X from its own list.
5. When a beacon acknowledges `(src, seq)`, mark that entry done. Entries older than 15 min are dropped either way.

**Out of range (RELAYED or ISOLATED)**
1. Every POS interval, send POS with `RELAY_REQ` set. Positions aren't retried, because the next one replaces them.
2. Hearing its own `src`/`seq` inside a neighbour's RELAY is the per-hop acknowledgement. The LED shows "relayed".
3. In phase 3, it also relays for others when its `gw_hops` < 3.

**SOS (any state)**
- Send at once, then retry at 0/30/60/120/300 s and every 300 s after that, until the signed ACK arrives, the user cancels, or the battery drops below 10%. This logic is already in `sos_state.cpp`.
- Every boat that hears an SOS repeats it once after a random wait of 50–200 ms, with TTL 4 and dedup on `(src, seq, type)`. A boat skips repeating if it has already heard two others repeat it (the K=2 suppression from the May spec).
- In-range boats also put the SOS at the front of their next send.
- The gateway posts the SOS to the backend. The backend verifies the HMAC and returns a signed ACK. The gateway transmits it, and boats repeat it with the same rules until it reaches the originator.

**Before every send:** do a channel activity check (`scanChannel()`). If the channel is busy, wait 100–400 ms at random and check again, up to 5 tries.

## 5. Firmware work, in order

**Phase 0: board bring-up on the v1 PCB**
- Fix the pin map to match the PCB:
  - RFM95: NSS 5, DIO0 2, RST 14, DIO1 4, SPI 18/19/23
  - GPS: UART1 RX 16 / TX 17
  - button: GPIO25
  - WS2812B: GPIO12 (RMT)
  - battery ADC: GPIO34, once the divider is added
- Remove LMIC from `platformio.ini` for the boat build. Remove `delay()` from all radio paths.
- Turn on the brownout detector and the task watchdog.

**Phase 1: one-hop scheme (the goal above)**
- Reuse from the May branch: `crc16`, `dedup`, `sos_state`, `uplink_queue`, and BLE `auth`/`acl`.
- Rewrite `packet.h` and `build_parse.cpp` for v3:
  - move hops and ttl out of the HMAC input
  - add RELAY and BEACON
  - real sequence numbers
  - GPS time.
- Replace `radio/scheduler.cpp` with:
  - `link_state.cpp` (part 3), pure logic with unit tests
  - `relay_table.cpp` (pending neighbour entries, suppression, acknowledgements), pure logic with unit tests
  - `radio_task.cpp`: RadioLib driver, DIO0 interrupt, channel check before each send, send queue with priority SOS > ACK > RELAY/POS.
- Connect the module to the GPS fix, battery %, button and BLE in `main.cpp`. Today `main.cpp` never starts the mesh.
- LED: green = in range, blue blink = relayed, amber = isolated, red fast = SOS active, green pulse = SOS acknowledged.

**Phase 2: gateway and backend**
- Pi listener service and `global_conf.json` changes (part 1).
- `mesh-ingest` edge function:
  - decode POS, RELAY and SOS
  - dedup on `(src, seq)`
  - write `boat_logs` with `via_src` and `hops`
  - SOS goes into `sos_signals` and gets a signed ACK.
- Reuse schema v10 from the May branch, and add `via_src` and `hops` columns to `boat_logs`.

**Phase 3: multi-hop (optional)**
- POS and RELAY carry `gw_hops`: 0 means "I am in range", 255 means "no route".
- A boat out of range sets its `gw_hops` to the lowest value it has heard in the last 5 min, plus 1.
- It relays for neighbours when `gw_hops` ≤ 2, so at most 3 hops.

## 6. Testing

- **Host unit tests:**
  - link state changes, including the case where the boat hears land but land doesn't hear it
  - relay table suppression and expiry
  - packet encode/decode
  - HMAC excluding hops
  - dedup.
- **Bench, 3 boats + gateway:** fake "out of range" by turning gateway TX power down and putting one boat behind a 50 Ω dummy load with no antenna. Check that:
  - the isolated boat's position reaches the backend through the relaying boat
  - the per-hop and gateway acknowledgements come back
  - an SOS gets its signed ACK.
- **Sniffer:** a spare RFM95 on 865.2/SF9/0x12 dumping frames, as in `test/bench/LAYER2.md`.
- **Field:** gateway at the harbour, one boat inside range and one past it. Then swap them over to test leaving and re-entering range.

## 7. Board respin on the original parts

**Wiring and layout only:**
- Put C4 and C5 in parallel, and add 10 µF + 100 nF at the ESP32 3V3 pin and at RFM95 pin 13.
- USB-C: short B6 to A6 and B7 to A7, tie B4/A9 to VBUS, and ground the shield.
- Move the charging-status line (IS_CHARGING) off the unconnected pin to IO33 or IO35, with a 100k pull-up.
- RF feed: put the u.FL within 5 mm of the RFM95, route on the top layer with no vias as a grounded coplanar waveguide, add a row of GND vias along it, and leave unpopulated pads for a matching network.
- Charge current: change R3 from 1.2k to 2.4k (0.5 A).
- Battery sense: a 1M/1M divider with 100 nF into IO34.
- A 10k pull-up on NSS, plus BOOT and RESET buttons.
- Trace widths: VBAT/5V at least 0.8 mm, 3V3 at least 0.5 mm.

**Cheap part changes:**
- AMS1117 → a low-dropout LDO such as HT7833 or ME6217C33. It costs a few rupees, about the same as the AMS1117, but needs a different footprint.
- Load sharing on the TP4056: a P-channel MOSFET plus a Schottky diode.
- Cell protection: DW01A + 8205A, or protected 18650 cells with a keyed connector.

None of the v3 parts (ESP32-S3, SX1262, L86, BQ24074, TPS63021, MAX17048, TPL5010) are needed for this scheme.

**Power note:** the SX1276 always listening (about 11 mA) plus the ESP32 awake with BLE won't reach a week on 7 Ah. Running the CPU at 80 MHz, keeping WiFi off and using CAD-based listening is the next thing to work on after phase 1.

## 8. Open choices

1. Gateway: your existing SX1302 on the Pi (recommended), or a BoatNode board on WiFi.
2. Hops: one hop first (recommended), or go straight to up to 3.
3. Internet at the harbour for the gateway: WiFi, 4G router or wired.
