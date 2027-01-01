# The battery: what rests when

Date: 31 Dec 2026. Board: v1. Code: `firmware/src/node/gps_schedule.*` and the end of `loop()` in `firmware/src/app/boat_main.cpp`.
Tested on the host and in simulated fleets. **It hasn't been compiled for the ESP32 yet, no current was measured and no real board has run it.**

## What rests

| Part | Before | Now | Saves about |
|---|---|---|---|
| ESP32 | 240 MHz, going round and round | 80 MHz (the least Bluetooth works with), waiting. It wakes every 5 ms, or at once for a frame from the radio | 26 mA |
| GPS | always on | sleeps between our sends | 22 mA (13 in a fleet of up to 54 boats) |
| Bluetooth | calls out every 20 to 40 ms | once a second | 7 mA |
| Light | steady | short flashes ([boatnode-light.md](boatnode-light.md)) | 1 mA |

The radio listens all the time, as before: an SOS can come at any moment. Nothing on the air changed, so old and new boats and the gateway work
together.

## How long a battery lasts

| For 7 days at sea | Average current | With the AMS1117 on the v1 board | With a low-dropout regulator |
|---|---|---|---|
| Before | 109 to 114 mA | 54 Ah, 16 cells | 25 Ah, 8 cells |
| Now, about 100 boats | 51 mA (46 to 66) | 26 Ah, 8 cells | 12 Ah, 4 cells |
| Now, up to 54 boats, where each sends every 30 s | 65 mA (60 to 81) | 33 Ah, 10 cells | 15 Ah, 5 cells |

With the AMS1117 add 5 mA. In brackets: the spread of the parts. A boat whose GPS often loses the sky keeps it on longer: the worst of the simulated ones
needed 5.2 cells with the low-dropout regulator. So 5 cells suit nearly every boat, and 6 leave something for phones.

The AMS1117 needs about 1 V more than it gives out, which a lithium cell can't spare over 3.3 V: more than half of the cell stays unused. A
low-dropout regulator is worth as much as all of the above.
Worked out from the makers' figures and the time each part was on. A cell is a genuine 3350 mAh one; 20% is kept back for ageing and heat; a
cell gives 45% through the AMS1117 and 93% through a low-dropout part (estimates). A connected phone keeps the GPS on and costs about 27 mA more.

## When the GPS sleeps

It is told to with u-blox's RXM-PMREQ, for a set time. A byte on its line wakes it sooner.

- **It wakes 20 s before our next send** and stays on until that is out. With 10 s, 1 position in 10 went out without a new fix.
- **It never sleeps** during an SOS, with a phone connected, with the button down, while the boat has no time to take a slot from, and for 3 min
  after its first fix, when it fetches the orbits of the other satellites. Every half hour it stays on for 40 s to renew them.
- **The button wakes it**, 3 s before the press becomes an SOS.
- **No fix for 45 s**: it sleeps until the next send. After ten such tries it tries 90 s in every 4 min, and 10 min once an hour. Before its
  first fix ever, every try is 10 min long.
- **The clock only takes a time that comes with a position.** Just woken, a receiver tells the time of its own clock.

Modules differ, and copies of the NEO-6M more so. The boat watches what its receiver does:

| The receiver | The boat |
|---|---|
| ignores the message, or doesn't wake when called (3 times in a row) | leaves it on until the next start |
| wakes, but often has its fix too late for our send | leaves it on for an hour, then tries again |
| is silent, as after a restart of the chip alone | calls it every 3 s |
| slept and is still silent a minute after its own timer should have woken it | remembers that in flash and never lets it sleep again. Only taking its power away may bring it back. `PROVISION` clears the note |

`STATUS?` over USB says `gps=on`, `asleep` or `wont-sleep`.

## Does anything get lost?

Simulated fleets of 100 boats, the whole boat program and the real listener, the same fleets with the firmware before (`claude/boatnode-light-codes`)
and now:

| | Before | Now |
|---|---|---|
| Positions that reach land, six fleets, 20 min | 95.7% (6131 of 6406) | 95.4% (6107 of 6403): five fleets a little lower, one higher, within chance |
| SOS calls answered, 8 in each fleet | 48 of 48, slowest 12.5 s | 48 of 48, slowest 16.0 s |
| 10 neighbours call at once, three fleets | 30 of 30, slowest 228 s | 30 of 30, slowest 228 s |
| Positions sent with a GPS fix from the last 10 s | 97.8% | 94.4% |
| Positions that reach land, 50 boats | 99.4% | 99.4% |

The fourth line is the price: about 3 positions in 100 go out as old as the send before, without the "GPS fix" mark, because the receiver wasn't ready in
time. The simulated Bluetooth does nothing, so phones are untested.

How long a receiver takes from waking to a fix is our assumption: 1 s and up, 3 s on average, and in one case out of ten up to 25 s longer. u-blox
gives 1 s.

What is a little less good than before:
- **An SOS can carry an older position.** If the GPS slept and has no fix within the 3 s of the press, the first call carries the last one, at most
  as old as our last send: up to a minute in fleets of up to 108 boats, 2 to 4 minutes in larger ones. With the assumption above that is one press in
  four. The boat's next location is new, but the SOS entry keeps the position of its first call: `mesh_ingest_sos` leaves later ones out.
- **A phone takes a second or two longer** to find the box and to connect.
- **A boat that comes out from under a roof** after more than ten sends without a fix can need up to 2.5 min longer to notice.

## What only a real board can show

V-14 to V-19 in `firmware/test/bench/V3_BENCH.md`: the current, whether each kind of GPS module you buy obeys and wakes in time, and the phone.
Do V-15 before boats go out with a new kind of module.

## What could come next

1. **The radio sleeps too** and looks for a longer lead-in every 50 ms: about 9 mA less. In a trial 1 to 2 more positions in 100 were lost, and
   every boat and gateway has to change at once.
2. **The chip sleeps too**: about 18 mA less. With Bluetooth on, this ESP32 needs a 32.768 kHz crystal for that (IO32 and IO33 are free) and a build
   with that kind of sleep switched on.
