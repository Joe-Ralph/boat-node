# BoatNode v3 with time slots

Date: 28 Dec 2026. Branch `claude/boatnode-mesh-slots`, on top of `claude/boatnode-hybrid-v3`.
Builds on `boatnode-v3-relay.md`; where the two differ, this one holds. Same board (ESP32, one
RFM95), same gateway, same channel and settings (865.2 MHz, SF9, 14 dBm). No chip has run it yet:
the figures come from simulated fleets, see part 6.

## 1. Why

A run of the previous firmware with 100 simulated boats lost 21 to 31% of all positions:

- 56% of the lost ones came from boats that wrongly counted themselves in range and so didn't ask
  a neighbour to carry them.
- Boats that couldn't hear each other sent at the same time, and carriers sent in bursts.
- Two of three carried positions were ones that land already had.
- Land's answer to an SOS drowned in the repeats of the call.

## 2. Every boat has its own moment to send

GPS gives every boat the same time. It is cut into blocks of 30 s: first 1.5 s for land, then 57
slots of 0.5 s for boats.

| Boats land knows | Every boat sends every | Slots |
|---|---|---|
| up to 108 | 60 s | 114 |
| up to 216 | 120 s | 228 |
| more | 240 s | 456 |

- Land counts boats and names the interval in two spare flag bits of its beacon. Boats pass it on.
- A boat's slot is its mesh id modulo the number of slots. **Hand out ids in a row (1, 2, 3 ...),
  below 232**, and no two boats share a slot. If two do, one of them hears it and moves to a free
  slot; now and then a boat listens in its own slot to find that out.
- A boat still checks the channel first. If it is busy, it tries one free slot later.
- Without GPS time a boat goes by land's beacon, and without that it sends at random.
- SOS, its answers and cancels never wait for a slot.

## 3. Who carries what

- Land lists 8 boats per beacon in turn. A boat is in range if it hears clear beacons and was listed
  in the last 10 minutes. One with weak beacons also asks a neighbour to carry it.
- After the beacon, land sends **HAVE** (type 0x07, 45 bytes): one bit per boat, whose position of
  the last 30 s it has. Boats drop what land has and carry again what it lacks. If two boats share a
  bit, it is set only when both have come.
- **PACK** (type 0x08, up to 71 bytes) carries 5 neighbours in one slot, where the old frame fits 3.
  The Pi listener turns it into the old frame, so **the backend needs no change**.
- Boats closer to land carry for those farther out, over more than one step (`gw_hops`).
- A location's sequence number is the time in units of 30 s, so it goes on after a restart.

## 4. SOS

- Boats in range repeat a call first; the others usually needn't. The random wait is now longer than
  a repeat, so "stay quiet after hearing two" works.
- Positions wait 2.5 s when a new call is heard, at most once in 10 s.
- Retries after 12, 30, 60, 120, 300 s are passed on as new calls, also from a boat without the time.
- Land answers at once, again after 4.5 s and once more in its next window.
- A low battery makes the calls rarer (every 5 min). It no longer stops or cancels them.

## 5. Faults fixed on the way

All of them are in the previous firmware too.

- A 34-byte packet with a certain wrong count crashed every boat in earshot.
- An SOS whose first answer was lost got no second one: neighbours took retries for copies.
- Battery under 10% sent "cancel" for an open SOS.
- An SOS that was open when `millis()` wrapped (every 49.7 days) was sent without pause.
- A restart at sea switched tracking off. Now only switching the board on does, or the app.
- Checking the channel cut off a packet that was coming in.
- Anyone's packet was taken for land's beacon. Now only one from a gateway address. That stops mistakes, not an attacker: beacons aren't signed.

## 6. What is measured

Simulated in Aether (branch `boatnode-fleet`, `docs/examples/boatnode-fleet`): this firmware's own
code for each boat and the Pi's listener, over a modelled radio channel. Waves, antennas and real
GPS receivers aren't in it, so a sea trial has to confirm all of it.

100 boats up to 25 km out, 20 minutes, 8 boats call SOS, 10 cross the edge of land's range. In range
is within 11 km of land, one hop out 15 to 25 km. The same three layouts for old and new.

| | Old firmware | New firmware |
|---|---|---|
| Positions that reach land: in range | 73 to 79% | 99% |
| at the edge | 69 to 73% | 98 to 99% |
| one hop out | 60 to 69% | 92 to 95% |
| Age of land's newest position, median: in range | 46 to 55 s | 33 to 35 s |
| at the edge | 70 to 73 s | 35 to 37 s |
| one hop out | 95 to 105 s | 39 to 42 s |
| Age, worst 10% of the time: one hop out | over 249 to 319 s | over 73 to 80 s |
| Channel at land in use | 44 to 45% | 35 to 39% |
| SOS calls answered within 10 s | 17 of 24 | 24 of 24 |
| Slowest answer | 216 s | 8 s |
| Slowest SOS to land | 4 s | 5 s |

Of 1088 positions sent in the first layout 1050 reached land; the old firmware sent 752 and 548 arrived.

Other fleets, one run each (in range / edge / one hop out):

| | Positions that reach land | Age, median | Slowest SOS answer |
|---|---|---|---|
| 50 boats, old | 92 / 79 / 89% | 60 / 68 / 76 s | one never |
| 50 boats, new | 100 / 100 / 96% | 28 / 33 / 36 s | 6 s |
| 200 boats, old | 68 / 54 / 46% | 62 / 80 / 164 s | 95 s |
| 200 boats, new (a position every 120 s) | 100 / 100 / 95% | 64 / 66 / 74 s | 7 s |
| 100, new, one boat in ten still on the old firmware | 97 / 87 / 88% | 36 / 41 / 44 s | 10 s |
| 100, new, random mesh ids | 100 / 97 / 87% | 34 / 38 / 45 s | 6 s |
| 100, new, GPS time up to 200 ms late | 100 / 98 / 94% | 34 / 38 / 40 s | 6 s |
| 100, radio notices only the start of a packet, old | 56 / 48 / 55% | 64 / 92 / 117 s | 514 s |
| the same, new | 98 / 98 / 94% | 33 / 38 / 39 s | 8 s |

Five boards also ran as the real ESP32 image: they sent and received as many packets as the build the
fleets use (56 and 160 against 55 and 157), and both SOS were answered within 2.5 s.

**What still costs positions.** An analysis of three runs before the fixes of part 5: 4% were lost.
Just over half of those a closer boat heard but never carried, mostly because its frames were full. A
third collided at the carrier, most of them with the repeats around an SOS. In the 12 s after a call 22% were
lost, otherwise 2.3%.

## 7. What to know before using it

- **Update land first, then every boat.** Old boats can't read HAVE and PACK and send at random
  moments. A mixed fleet works, less well.
- **The clocks are the assumption to test.** Slots leave about 90 ms between neighbours. The
  simulation lets each boat's GPS time be up to 100 ms late. Compare two real boards first. A NEO-6M
  may also be some whole seconds off in the first minutes after a cold start.
- After about two hours without GPS time, far from land, a boat drifts into its neighbour's slot.
- **109 boats double the interval** to 120 s. More positions than that need a second channel or a
  faster setting on the gateway.
- About 160 boats can count as in range at once: 8 listings per beacon, 10 minutes.
- Two gateways that reach the same boats would send their beacons on top of each other. Not solved.
- Beacons and positions are not signed: a forged packet can mislead boats. SOS and answers are.
- Bluetooth commands still need no pairing (planned since v3).

**Radio rules.** India's rules of 10 December 2021 for 865 to 868 MHz (G.S.R. 853(E)) allow tracking
devices up to 500 mW e.r.p. in a channel of up to 200 kHz, with adaptive power control, on air at
most 2.5% of the time, or 10% for a network access point. In the 100-boat runs the busiest boat was
on air 1.0% of the time and land 2.6%, with an SOS about every 2 minutes. The firmware sends at a fixed
14 dBm and has no adaptive power control, which that row asks for. We found no later change to the
rules; have the type approval confirm it.
