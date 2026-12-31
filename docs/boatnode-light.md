# The status light

Date: 31 Dec 2026. Board: v1 (one WS2812B). Codes: `firmware/src/node/status_light.cpp`. When which shows: `BoatNode::light`.
For the crew: [light-guide.pdf](light-guide.pdf), one page to print. This replaces the 16 codes of May.
Tested on the host and in simulated fleets. No real board has shown it yet: see the last part.

## The codes

| Light | Rhythm | Meaning |
|---|---|---|
| **Green, one flash** | 40 ms every 4 s | Tracked: a Pi on land said that it has a position we sent in the last 5 minutes |
| **Blue, two flashes** | 40 ms, 300 ms apart, every 4 s | Passed on: a boat nearer land was heard carrying our position. Land hasn't confirmed it |
| **Orange, three flashes** | the same, three | Nobody has confirmed our position |
| **then one long red** | 200 ms, 2 s after the first flash | Battery under 20%. Follows any of the three above |
| **Red, fast** | 50 ms, 4 times a second | SOS calling, no answer yet |
| **Green, stays on** | 1.8 s of every 2 s | Land answered our SOS. For an hour |
| **White, fast** | 60 ms, 5 times a second, for 5 s | A phone has just connected to this box |
| **Red, slow** | 1 s on, 1 s off, three times, then a restart | The radio doesn't work |

White for about a second is the start. Dark for 10 s means off or empty.

An SOS hides everything else, then comes its answer, then the phone, then green, blue or orange. Low battery hides nothing.
A new code starts after a second of darkness, so its flashes can be counted. An SOS starts at once.
Each code has a rhythm of its own, for people who don't tell red from green and for bright sun.

## When may it say "tracked"?

Before, green meant "in range": land heard this boat in the last 10 minutes. It showed the same with no journey started, with no GPS fix
and on a board that isn't registered, when nobody could see where the boat was.

Now the boat keeps the numbers of its last 16 positions (`PositionProof`). One counts only if it was sent on a journey with a GPS fix.

| Proof | Light |
|---|---|
| A beacon names the number (heard directly or carried), or the Pi's map has our bit | green |
| A neighbour nearer land has the number in its own frame | blue |

- **It ends by itself.** Proof counts from when the position was made and lasts 5 minutes; 10 in fleets of more than 162 boats, where each
  sends every 2 minutes or less often. Ending the journey ends it at once.
- **A Pi without internet doesn't count.** Such a Pi hears a boat, but nobody on land sees it. After 2 minutes without the backend the listener
  (0.5.0) sets bit 0x10 in its beacon and map. Older boats ignore the bit. A Pi with an older listener never sets it.
- **A board that isn't registered is never tracked.** Its number means nothing to land.
- **The map only counts while its bit can be nobody else's.** It has 232 bits. With a mesh id of 232 or more about, only the beacon's list counts.

### How true is it?

Simulated fleets of 50, 100 and 200 boats with one Pi, 200 and 400 with three; 4 layouts each, 20 minutes, the light read every 30 s. The firmware's
own mesh code and the real listener ran over the modelled channel of `boatnode-v3-slots.md`, part 12.

| Light | Land really had a position that new |
|---|---|
| Green | always |
| Blue | 98.9 to 99.9% |
| Orange | 10 to 98%: in a crowded fleet land often has the position and the boat hasn't heard so |

So orange can be too careful. Green isn't too hopeful. With the Pi's internet off, no boat showed green.
What boats send is the same as before, byte for byte, in two fleets of 200.

### What it can't know

- **Whether anyone is watching.** Green means that land's system has the position.
- **With blue, whether land's internet works.** Only boats that hear the Pi are told.
- **Whether a beacon is genuine.** Beacons aren't signed. Someone with a radio could fake one, and with it green.

## Pairing

There is no pairing step: any phone can connect. White shows for 5 s when one does, so the owner sees which box it is. When the planned sign-in
(`src/ble/auth`) is built, call `light.phone()` when a phone has signed in, not when it connects.

## Battery

Light only, from the maker's figures: 12 mA for a colour at full, 0.6 mA always, even when dark (101 mAh a week). Nothing was measured.

| Code | Average | In a week | The firmware before |
|---|---|---|---|
| Green | 0.12 mA | 20 mAh | steady, 198 mAh |
| Blue | 0.24 mA | 40 mAh | blinking, 158 mAh |
| Orange | 0.38 mA | 64 mAh | steady, 459 mAh |
| Low battery, on top | 0.28 mA | 47 mAh | had none |
| SOS calling | 2.4 mA | 2.4 mAh an hour | 1.9 mA |
| SOS answered | 3.4 mA | 3.4 mAh, once | 1.6 mA for 5 min |

The whole board uses about 19,000 mAh a week today and about 8,900 with the planned savings. A flash as bright as it goes costs no more
than a longer dim one, and up to about 50 ms the eye sees them alike.

**With the savings** (chip waits, GPS sleeps, Bluetooth calls out once a second; a trial, in no branch) every code looks the same. The whole boat
program ran a trip of an hour and a half both ways: no journey, tracked, no GPS, out of reach, SOS, answered. Two things come a little later:
orange after a lost GPS fix (6 minutes, not 5), because a fix then counts for 60 s, and a phone's white, because it takes a second or two longer
to connect.
The chip asks `StatusLight::next_change_in()` how long it may sleep. If it sleeps deeply between flashes, waking adds about 0.04 mA for each flash
of a round (estimate).

What is left is the 0.6 mA that the part draws when dark. A plain LED or a switch in its supply would save 100 mAh a week on the next board.

## On the v1 board

- **Low battery can't be measured.** There is no divider (`HAS_BATT_SENSE` is 0). The long red then only shows for an hour after a weak supply has
  restarted the board. With the divider of the next board it shows under 20% and clears at 25%. The app warns at 20% too.
- **There is no buzzer.**
- **The light hangs on the 3.3 V rail.** Green and blue need about 3 V. With the AMS1117 that rail sinks as the cell empties, so they get dim or
  go dark while red still shows. Orange then looks red: count the flashes. Another reason for the low-dropout regulator.

## What only a real board can show

1. Is a 40 ms flash seen at arm's length in full sun, and through the lid of the box? If not, change the 40s in `status_light.cpp`.
2. Can people who never saw the guide's codes tell one, two and three flashes apart, at night too?
3. How dim do green and blue get as the cell empties?
4. The current of the light, dark and flashing.
5. Does the board really report a brownout when the cell can't carry a send?

## What became of the 16 codes

| Was | Now |
|---|---|
| Cyan breathing (healthy), cyan flick (sending) | green, blue or orange |
| Blue solid / slow (owner / crew phone) | white for 5 s. A light that stayed blue would hide whether the boat is tracked |
| Amber slow (no GPS) | orange once the last good position is 5 minutes old |
| Amber double (LoRaWAN sending) | gone with LoRaWAN |
| Magenta breathing (pairing) | gone: there is no such mode |
| Red fast, green slow (SOS, answered) | red fast, green stays on |
| Green solid (SOS resolved) | gone: land's answer doesn't say so |
| Red solid (battery under 10% in an SOS), red double (under 5%) | one long red under 20%, not during an SOS |
| Red triple (radio fault) | red slow |
| Amber triple (storage fault) | gone: the firmware doesn't check for it |
| White heartbeat (self-test) | white for about a second at the start |
