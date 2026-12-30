# BoatNode v3 with time slots

Date: 30 Dec 2026, fourth version (part 11). Branch `claude/boatnode-sos-crowd`, on top of the third
(28 Dec, `claude/boatnode-any-boat`), the second
(`claude/boatnode-mesh-slots-2`), the first (`claude/boatnode-mesh-slots`) and `claude/boatnode-hybrid-v3`.
Part 8 says what the second one changed, part 9 what the third one did so that the size and build of a
boat matter less, part 10 what no firmware can do about them, and part 11 what the fourth one changed for
many SOS calls at once.
Builds on `boatnode-v3-relay.md`; where the two differ, this one holds. Same board (ESP32, one
RFM95), same gateway, same channel and settings (865.2 MHz, SF9), but 17 dBm since the third version. No real board has run it yet:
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
| up to 54 | 30 s | 57 |
| up to 108 | 60 s | 114 |
| up to 162 | 90 s | 171 |
| up to 216 | 120 s | 228 |
| up to 324 | 180 s | 342 |
| more | 240 s | 456 |

- Land counts boats and names the interval in three spare flag bits of its beacon. Boats pass it on.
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
  the last send cycle it has. Boats drop what land has and carry again what it lacks. If two boats share a
  bit, it is set only when both have come.
- **PACK** (type 0x09, up to 71 bytes) carries 7 neighbours in one slot, where the old frame fits 3.
  A carried position is exact to about 10 m, a boat's own as before. The Pi listener turns it into old frames,
  so **the backend needs no change**. Of a carried boat's battery only "low" gets through, as 5%.
- Boats closer to land carry for those farther out, over up to 8 steps (`gw_hops`; 3 before the third version).
- Boats one step out or more also carry for others as far out as themselves. Of two boats with the same
  step count one often gets through where the other doesn't, and their frames have room when those of
  the boats closer in are full.
- A location's sequence number is the time in units of 30 s, so it goes on after a restart.

## 4. SOS

- Boats in range repeat a call first; the others usually needn't. The random wait is now longer than
  a repeat, so "stay quiet after hearing two" works.
- Positions wait 2.5 s when a new call is heard, at most once in 10 s.
- Retries after 12, 30, 60, 120, 300 s are passed on as new calls; from a boat without the time one in about 33 s.
- Until the caller hears another boat pass its call on, it sends the same frame again every 4 s, after 20
  times every 15 s, and a new call at least every 60 s (part 9).
- Land answers at once, again after 4.5 s and once more in its next window.
- A boat that has heard land's answer no longer repeats the call it was for (part 11).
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
GPS receivers aren't in it, so a sea trial has to confirm all of it. Part 9 has the runs with waves and antennas, for the third version.

100 boats up to 25 km out, 20 minutes, 8 boats call SOS, 10 cross the edge of land's range. In range
is within 11 km of land, one hop out 15 to 25 km. The same three layouts for all three.

| | Before slots | First version | Second version |
|---|---|---|---|
| Positions that reach land: in range | 73 to 79% | 99% | 99 to 100% |
| at the edge | 69 to 73% | 98 to 99% | 98 to 100% |
| one hop out | 60 to 69% | 92 to 95% | 98% |
| Age of land's newest position, median: in range | 46 to 55 s | 33 to 35 s | 33 to 34 s |
| at the edge | 70 to 73 s | 35 to 37 s | 34 to 37 s |
| one hop out | 95 to 105 s | 39 to 42 s | 35 to 37 s |
| Age, worst 10% of the time: one hop out | over 249 to 319 s | over 73 to 80 s | over 62 to 64 s |
| Channel at land in use | 44 to 45% | 35 to 39% | 35 to 39% |
| SOS calls answered within 10 s | 17 of 24 | 24 of 24 | 24 of 24 |
| Slowest answer | 216 s | 8 s | 8 s |
| Slowest SOS to land | 4 s | 5 s | 4 s |

Other fleets, one run each. Positions that reach land and their median age there, in range / edge /
one hop out:

| | Before slots | First version | Second version |
|---|---|---|---|
| 50 boats | 92 / 79 / 89%, 60 / 68 / 76 s | 100 / 100 / 96%, 28 / 33 / 36 s | 100 / 98 / 97%, 13 / 18 / 15 s |
| 150 boats | not run | 100 / 100 / 96%, 55 / 68 / 76 s | 99 / 99 / 99%, 51 / 52 / 49 s |
| 200 boats | 68 / 54 / 46%, 62 / 80 / 164 s | 100 / 100 / 95%, 64 / 66 / 74 s | 100 / 100 / 99%, 64 / 66 / 68 s |
| 100, one boat in ten still without slots | | 97 / 87 / 88%, 36 / 41 / 44 s | 98 / 95 / 95%, 34 / 40 / 39 s |
| 100, random mesh ids | | 100 / 97 / 87%, 34 / 38 / 45 s | 100 / 96 / 96%, 34 / 37 / 40 s |
| 100, GPS time up to 200 ms late | | 100 / 98 / 94%, 34 / 38 / 40 s | 99 / 99 / 98%, 33 / 35 / 36 s |
| 100, radio notices only the start of a packet | 56 / 48 / 55%, 64 / 92 / 117 s | 98 / 98 / 94%, 33 / 38 / 39 s | 98 / 98 / 98%, 33 / 37 / 35 s |

Five boards also ran as the real ESP32 image, 300 s with two SOS calls: 76 packets sent and 231
received, against 75 and 227 in the build the fleets use. Both calls were answered within 2.6 s.

**What still costs positions.** 70 of 5418 (1.3%) were lost over five layouts of 100 boats, 30 of them in
the 12 s after an SOS, when its repeats cover the channel. Away from calls it is 0.8%. With nothing lost
and no delay the average age at 100 boats would still be 30 s: only more radio time makes it younger.

## 7. What to know before using it

- **Update land first, then every boat.** Old boats can't read HAVE and PACK and send at random
  moments. A mixed fleet works, less well.
- **The clocks are the assumption to test.** Slots leave about 90 ms between neighbours. The
  simulation lets each boat's GPS time be up to 100 ms late. Compare two real boards first. A NEO-6M
  may also be some whole seconds off in the first minutes after a cold start.
- After about two hours without GPS time, far from land, a boat drifts into its neighbour's slot.
- **The interval grows with the fleet**: 60 s at 100 boats, 90 s from 109. More positions than that need
  a second channel or a faster setting on the gateway.
- **30 s up to 54 boats** means twice the sends, so more battery, and twice the rows in the database.
- **The longest frames now come from the edge of range too.** The simulation takes a 71-byte frame to
  arrive as often as a 30-byte one. A real receiver doesn't quite. Measure it on two boards.
- The first and the second version can't share a fleet: PACK and the interval codes differ.
- About 160 boats can count as in range at once: 8 listings per beacon, 10 minutes.
- Two gateways that reach the same boats would send their beacons on top of each other. Not solved.
- Beacons and positions are not signed: a forged packet can mislead boats. SOS and answers are.
- Bluetooth commands still need no pairing (planned since v3).

**Radio rules.** India's rules of 10 December 2021 for 865 to 868 MHz (G.S.R. 853(E)) allow tracking
devices up to 500 mW e.r.p. in a channel of up to 200 kHz, with adaptive power control, on air at
most 2.5% of the time, or 10% for a network access point. In the runs the busiest boat was on air
0.9% of the time with 100 boats and 1.5% with 50, and land 2.6%, with an SOS every 2 to 3 minutes. The firmware sends at a fixed
17 dBm and has no adaptive power control, which that row asks for. We found no later change to the
rules; have the type approval confirm it.

## 8. What the second version changed

An analysis of the first version's runs found that the boats in range had no room left to carry, while
the frames of boats at the edge went out nearly empty. Four changes, tried one after the other on the
same three layouts of 100 boats:

| Change | Positions lost |
|---|---|
| First version | 5.6% |
| Boats one step out carry for each other | 2.9% |
| and land's map covers the whole send cycle, not only the last 30 s | 2.1% |
| and 7 neighbours in a frame, not 5 | 1.3% |
| and intervals of 30, 90 and 180 s (no difference at 100 boats) | 1.3% |

Over five layouts of 100 boats 5.1% were lost before and 1.3% after. SOS code was not touched: of 108
calls in the runs of each version every one was answered, half within 4.5 s before and 4.3 s after, the
slowest after 9.8 and 8.8 s.

Looked at and left out, by replaying the recorded runs or by reasoning:

- **Sharing out rows between carriers by a fixed rule:** no gain. The order they use already does it.
- **Sending slots in order of distance:** 2 s at most, and land would have to hand slots out.
- **Smaller position frames, less power near land:** no gain, a slot is as long as the longest frame.
- **Fewer repeats of land's SOS answer:** would have made some callers wait longer.
- **Dropping a pending SOS repeat once the answer is heard:** saves airtime, but boats can't check the
  answer, so a forged one could silence a real call. Done since, for the first two calls only: part 11.

## 9. What the third version changed: boats of any size and build

Until here every simulated boat had the same radio, and reached another boat as far as it reached land
(13.8 km). At sea neither holds. The earth is round and salt water swallows a low signal, so the height of
both antennas decides:

| Antennas | Reach at 14 dBm | at 17 dBm |
|---|---|---|
| 1 m to 1 m | 3.7 km | 4.3 km |
| 1.5 m to 1.5 m | 5.4 km | 6.3 km |
| 5 m to 5 m | 15 km | 17 km |
| 1 m to land's at 15 m | 12.6 km | 14.4 km |
| 1.5 m to land's at 15 m | 14.7 km | 16.8 km |
| 5 m to land's at 15 m | 22.6 km | 25 km |

(ITU-R P.526 over a smooth sea, no margin.) A boat 25 km out can be 6 or 7 steps from land. **So the 98
to 100% in part 6 were too good for real boats.** Aether now has such a sea: antenna heights, masts and
wheelhouses that shade the antenna on one side, rolling, waves, engine noise, GPS that comes and goes. The
fleets are like Tamil Nadu's: 8% rowed or sailed plank boats, 68% fibreglass boats with an outboard engine,
13% plank boats with an inboard engine, 8% wooden and 3% steel trawlers, one board in seven mounted badly.
Which of these figures are published and which are estimates is in Aether's
`docs/examples/boatnode-fleet/BOATS.md` (branch `boatnode-craft`).

**What broke in the second version:**

| Assumption | What it cost | Now |
|---|---|---|
| Nobody is more than 3 steps out | Boats farther out were carried by nobody | 8 steps |
| 4 repeats are enough for an SOS and its answer | The answer ran out on the way back | 6, and 10 from the third call without an answer |
| All boats as far out as you are are as good as you | A high antenna and a shaded one had the same step count, and only the shaded one was asked | Boats with the same step count carry for each other |
| One clear frame shows how far out you are | One lucky wave, and a boat counted itself closer than it is | Two in 3 cycles |
| Carriers all choose the same rows | The few boats that link far ones to land all left out the same ones | What few have carried first, then what land lacks, then each carrier in an order of its own |
| Someone always hears an SOS | With the antenna behind the wheelhouse nobody did for up to 5 minutes | The same call again every 4 s until another boat is heard passing it on. Boats that have it don't repeat it twice |
| 14 dBm is enough | It is for 13.8 km, not for an antenna 1 m up | 17 dBm |

No message format changed. The listener now lets answers go as far as the call was allowed to come, and
hands the backend no more than the 6 repeats it accepts. **The backend needs no change.** The first and the
second version accept at most 6 repeats, so update every boat.

**A fault it brought to light:** RadioLib leaves the RFM95's current limit at 60 mA, but 17 dBm takes about
87 mA (SX1276 datasheet). The limit is now 120 mA.

### Measured

Aether, 100 boats up to 25 km out, 1 m waves, land's antenna 15 m up, 20 minutes, the 8 worst placed boats
call SOS, 10 boats sail. Positions that reach land, of boats that have some way to it at that moment:

| | Second version | Third version |
|---|---|---|
| Mixed boats, three fleets | 90 / 83 / 81% | 97 / 96 / 96% |
| All boats alike (1.5 m, nothing in the way), same places | 90 / 90 / 90% | 98 / 98 / 99% |
| Mixed, half the boards mounted badly | 81% | 96% |
| 200 mixed boats | 91% | 97% |
| 50 mixed boats up to 18 km out | 97% | 98% |
| Mixed, random mesh ids | 81% | 93% |
| Mixed, one boat in ten still without slots | 78% | 92% |
| Slowest answer to an SOS, 100 boats | 24 s | 10 s |
| Slowest answer, 200 boats | 50 s | 9 s |

By kind, over many more fleets in a faster simulation that agrees with Aether within 1% (12 mixed fleets):

| | Second version | Third version |
|---|---|---|
| Plank boat without engine | 74% | 93% |
| Fibreglass boat | 84% | 97% |
| Plank boat with inboard engine | 87% | 98% |
| Wooden trawler | 93% | 98% |
| Steel trawler | 89% | 96% |
| Any of them, board mounted badly | 78% | 94% |
| All | 84.7% | 96.7% |
| All, 2 m waves | 81.7% | 95.6% |

So the gap between the best and the worst kind of boat went from 19 points to 5.

SOS from 384 of the worst placed boats: 9% waited longer than 15 s for the answer or got none (3 never, 2 of
them never reached land); now 2%, and all are answered. With half the boards mounted badly, 192 calls: 15%
and 6 never; now 3% and none.

**What did it.** The second version with nothing changed but 17 dBm gets 93.7%; everything else without the
extra power 89.8%; both 96.7%. At 20 dBm it would be 98.7%, but that takes 120 mA.

On air: the busiest boat 1.0% of the time with 100 boats and 1.3% with 50, land 2.6%.

Tried and left out: one named carrier per row (worse), step counts per neighbour (worse), more sends for the
busiest carriers (more collisions, no gain), counting what a boat as far out has carried as done (worse).
A shorter row with 10 to a frame would give about one point more, but needs a new message format.

Five boards ran as the real ESP32 image, 300 s with two SOS calls: 77 packets sent and 230 received, against
75 and 227 in the build the fleets use.

### What to check on real boards

- **The board's supply.** The radio now draws about 87 mA while it sends, for up to 0.5 s. The v1 board has
  one AMS1117 for everything. Send at 17 dBm with a nearly empty battery and Bluetooth on, and see that the
  ESP32 doesn't restart. If it does, `MESH_TX_DBM` 14 costs about 7 points.
- **Battery life.** Three times the sending current, but a boat sends for about 1% of the time.
- **Reach.** Two boards at 1 m and 1.5 m over open water. The formula agrees within 5 dB with measurements
  from a kayak, but not one figure here comes from a BoatNode at sea.

## 10. What no firmware can do

The firmware needs no setting for the kind of boat. Where the board and its antenna sit still decides how far
it is heard. In the simulation, for a fleet up to 25 km out:

| | Boats' positions that reach land, of all sent |
|---|---|
| Every board mounted well | 97% |
| One in seven mounted badly | 94% |
| Half of them mounted badly | 78% |
| Land's antenna 10 m up | 90% |
| 15 m | 94% |
| 25 m | 97% |
| 40 m | 97% |

"Badly" is half the height, in a box or the cabin. Each one also takes a link away from the boats behind it.

1. **Land's antenna first:** one mast, 25 m above the water, does more than anything on a boat.
2. **Height on the boat:** the top of a pole, the wheelhouse roof or the mast. 2 m reaches another boat twice
   as far as 1 m. On a small boat a 1 m pole at the stern does that.
3. **Upright, and clear of metal, mast and crew.** Not lying in a locker.
4. **Never inside a steel wheelhouse or below deck.** The antenna goes outside and up, on a short cable.
   Steel stops radio and GPS alike.
5. **GPS with a clear sky,** away from the engine, its electronics and other antennas. Without GPS there is
   no position to send, and an SOS tells land who calls but not where.
6. **Spacing of the fleet:** a boat with nobody within reach and land over the horizon is alone. About one
   position in ten in these fleets came from such a boat at that moment. Their SOS goes on calling until
   someone comes within reach. Only another kind of radio (satellite) would change that.

## 11. What the fourth version changed: many SOS calls at once

A squall seldom hits one boat. With 5 or 10 of 200 boats calling within 5 seconds the third version lost no
call, but the answer took up to 4 minutes. One call sets off about 225 packets. Ten fill the channel, calls and
answers drown, and the next try comes only 12, 42 and 102 s after the press.

| Change | Where |
|---|---|
| A boat that has heard land answer a call doesn't repeat it any more | `BoatNode::note_answer`, `call_answered` |
| A repeat waits for a quiet channel up to 10 s, not about 3 s | `LBT_MAX_TRIES_REPEAT`, `REPEAT_WAIT_MAX_MS` |
| Room for 16 repeats, not 8. A call that found no room was never repeated by that boat | `MAX_INFLIGHT_FWD`, `TxQueue::CAP` |
| The third call without an answer may travel 10 steps, as the comment said. It was the fourth | `SOS_WIDE_FROM` |

No message format changed, and land's software needs no change. It works beside boats with older firmware.

**A forged answer can't silence a caller.** Boats can't check land's signature. So an answer never stops the
third call without an answer or a later one, a call from a boat without the time, one from a boat whose clock
is 12 s or more behind, or one from a boat with firmware older than the third version. In the host test
someone answers every second in land's name: the call still reaches land within 50 s of the press.

### Measured

All pressing within 5 s; how it was run is in Aether's `docs/examples/boatnode-fleet/BOATS.md`, "Many SOS calls at once".

| 10 of 200 boats at once | Third version: at land, median / slowest | answered, median / slowest | over a minute | Fourth version: at land | answered | over a minute |
|---|---|---|---|---|---|---|
| Aether, neighbours, 3 layouts, 30 calls | 33 s / 125 s | 62 s / 227 s | 15 | 25 s / 76 s | 38 s / 107 s | 7 |
| Aether, worst-placed, 3 layouts, 30 calls | 26 s / 105 s | 31 s / 109 s | 5 | 18 s / 56 s | 25 s / 61 s | 1 |
| Quick version, neighbours, 24 layouts three times, 720 calls | | 49 s / 1 never in 8 min | 35% | | 39 s / 122 s | 24% |
| Quick version, worst-placed, 24 layouts, 240 calls | 21 s / 111 s | 31 s / 118 s | 8% | 16 s / 103 s | 23 s / 105 s | 3% |

With 5 neighbours at once the median answer comes after 18 s instead of 23, all within a minute with both. (Quick version, 120 calls.)

One SOS at a time is as before (median 3 s, 960 calls), and so are positions: 98.2% of 200 boats' against 97.9%.

**What it costs.** Of 960 calls one at a time 21 took longer than 15 s to answer, against 17 before.
That is within chance, but it isn't better.

**Still rare, and not looked into further:** 1 of the 720 calls with the third version never got to land in 8 minutes. Only 3 or 4
boats heard that caller; it heard them repeat, took its call as passed on and waited up to 5 minutes for the next
one, while their repeats died out. It got through with the fourth version, but the same can happen there.

Five boards ran as the real ESP32 image, 300 s with two SOS calls: 74 packets sent and 212 received, against
75 and 225 in the build the fleets use. Both calls were answered.

Tried and left out: counting an answer as one repeat heard, spreading the caller's later calls, and answers before
calls in the send queue (none gained anything). Letting an answer stop the third call too would bring the 24% to
about 13%, but someone with a radio could then hold a call back for 102 s, or almost 6 minutes with a low battery.
A caller with the third version still has that longer limit: its wide calls start with the fourth.
