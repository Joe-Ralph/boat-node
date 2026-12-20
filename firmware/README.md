# BoatNode firmware (v3 mesh, original v1 board)

Runs on the original v1 PCB: ESP32-WROOM-32E, RFM95 (SX1276), GY-NEO6MV2 GPS,
WS2812B status light, TP4056 charger. Design: `../docs/boatnode-v3-relay.md`.

- A boat **in range** of the land gateway sends its location straight to land and
  carries the latest location of up to 6 out-of-range neighbours in the same frame.
- A boat **out of range** broadcasts its location asking neighbours to pass it on.
  Hearing its own location inside a neighbour's frame is its receipt.
- **SOS** goes out at once, every boat repeats it once (quiet if two others already
  did), and land answers with a signed acknowledgement that travels back the same way.

## Layout

| Path | What |
|---|---|
| `src/mesh/` | protocol v3: codec, in/out-of-range state, relay table, repeats, send queue, SOS steps |
| `src/node/boat_node.*` | the whole boat protocol, hardware-free (host-tested) |
| `src/node/gateway_node.*` | land-gateway protocol (bench gateway + simulation; phase 2 ports it to the Pi) |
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
| green | in range: land hears this boat directly |
| blue blink | out of range, a neighbour carried our location in the last 5 min |
| amber | out of range, nobody has carried us |
| red fast | SOS active |
| green pulse | land answered our SOS |

## Button

Hold 3 s: SOS. Hold 3 s again while SOS is active: cancel.

## Known gaps (next steps)

- **Battery %**: the v1 PCB has no divider. Build with `-D HAS_BATT_SENSE=1` after the respin adds 1M/1M on IO34.
- **Bluetooth**: the same service as before (status notify, START_JOURNEY / END_JOURNEY). SOS over
  Bluetooth waits for crew/owner sign-in (`src/ble/auth`), so a stranger can't raise an SOS.
- **Identity**: an unprovisioned boat uses an id from its chip MAC and makes its own secret,
  which land doesn't know, so land can't answer its SOS. Provision every boat first (below).
- **Power**: the radio listens all the time; a week on 2x 18650 needs CAD-based listening later.
