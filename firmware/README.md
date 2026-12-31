# BoatNode firmware (v3 mesh, original v1 board)

Runs on the original v1 PCB: ESP32-WROOM-32E, RFM95 (SX1276), GY-NEO6MV2 GPS,
WS2812B status light, TP4056 charger. Design: `../docs/boatnode-v3-relay.md`,
and `../docs/boatnode-v3-slots.md` for when boats send and what they carry.

- A boat **in range** of the land gateway sends its location straight to land and
  carries the latest location of up to 7 neighbours in the same frame.
- Every boat has its own moment to send, from GPS time and its **mesh id: give out ids
  in a row, below 232**. A location goes out every 30 s (up to 54 boats), 60 s (up to 108) or less often.
- A boat **out of range** broadcasts its location asking neighbours to pass it on.
  Hearing its own location inside a neighbour's frame is its receipt.
- **SOS** goes out at once, every boat repeats it once (boats near land first, quiet if two others already
  did), and land answers with a signed acknowledgement that travels back the same way. Until another boat is heard
  passing it on, the caller sends it again every few seconds.
- The same firmware runs on every boat, small or large; there is nothing to set for its size or build. How far a boat
  is heard depends on **where the board sits**: antenna high, upright and outside, never in a steel cabin. The list is
  in part 10 of `../docs/boatnode-v3-slots.md`.

## Layout

| Path | What |
|---|---|
| `src/mesh/` | protocol v3: codec, in/out-of-range state, relay table, repeats, send queue, SOS steps |
| `src/node/boat_node.*` | the whole boat protocol, hardware-free (host-tested) |
| `src/node/gateway_node.*` | land-gateway protocol (bench gateway + simulation; phase 2 ports it to the Pi) |
| `src/node/status_light.*`, `position_proof.*` | the light's codes, and who has shown that it has our position |
| `src/node/gps_schedule.*` | when the GPS receiver may sleep |
| `src/app/board.h` | v1 PCB pin map |
| `src/app/boat_main.cpp` | boat firmware: radio, GPS, button, light, Bluetooth, watchdog |
| `src/app/gateway_main.cpp` | bench land gateway on a spare v1 board, prints frames as JSON |
| `src/main.cpp` | legacy LoRaWAN-only sketch (env `denky32`), kept for reference |
| `hw_tests/` | v1 bring-up sketches (moved out of `test/` so `pio test` only sees unit tests) |

## Build

```
pio run -e boatnode_v1            # boat firmware
pio run -e boatnode_v1_bench      # bench boats: shared test key, journey on at boot
pio run -e bench_gateway          # bench land gateway (spare v1 board)
pio test -e native                # host unit tests + fleet simulation
```

## Provisioning (mesh id + secret, board and backend together)

```
pip install pyserial
export SUPABASE_URL=https://YOUR-PROJECT.supabase.co SUPABASE_SERVICE_ROLE_KEY=...
python3 tools/provision_boat.py --port /dev/ttyUSB0 --boat-id <boats.id>
```

Over USB the board also answers `ID?`. Bench builds (`BENCH_SHARED_KEY`) ignore the stored
secret and use the bench key, so register bench boats with secret
`426f61744e6f646542656e63684b6579` (hex of "BoatNodeBenchKey").

## Status light

| Light | Meaning |
|---|---|
| green, 1 flash every 4 s | tracked: land has a position we sent in the last 5 min |
| blue, 2 flashes | another boat is passing our position on |
| orange, 3 flashes | nobody has confirmed our position (no journey, no GPS fix, nobody near, or not provisioned) |
| then 1 long red | battery under 20% (needs `HAS_BATT_SENSE`) |
| red fast | SOS calling |
| green, stays on | land answered our SOS (for an hour) |
| white fast, 5 s | a phone has just connected |
| red slow, again and again | the radio doesn't work |

White for about a second is the start. Rules, battery cost and what to check on a real board: `../docs/boatnode-light.md`.
For the crew: `../docs/light-guide.pdf`.

## Button

Hold 3 s: SOS. Hold 3 s again while SOS is active: cancel.

## Known gaps (next steps)

- **Battery %**: the v1 PCB has no divider. Build with `-D HAS_BATT_SENSE=1` after the respin adds 1M/1M on IO34.
- **Bluetooth**: the same service as before (status notify, START_JOURNEY / END_JOURNEY). SOS over
  Bluetooth waits for crew/owner sign-in (`src/ble/auth`), so a stranger can't raise an SOS.
- **Identity**: an unprovisioned boat uses an id from its chip MAC and makes its own secret,
  which land doesn't know, so land can't answer its SOS. Provision every boat first (below).
- **Power**: chip, GPS, Bluetooth and light rest between uses, the radio listens all the time. How long a battery lasts, what to
  check on a real board and what comes next: `../docs/boatnode-battery.md`.
