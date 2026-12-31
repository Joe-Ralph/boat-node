# v3 bench test (3 boats + bench gateway)

Flash 3 boards with `boatnode_v1_bench` and 1 board with `bench_gateway`.
Watch the gateway's USB serial: one JSON line per frame heard.

| # | Setup | Pass |
|---|---|---|
| V-01 | All 4 boards on the desk | within ~5 min every boat light flashes green once every 4 s; gateway prints `pos` from all 3 |
| V-02 | Boat B behind a 50 ohm dummy load instead of its antenna, next to boat A | B flashes orange (3), then blue (2); gateway prints `relay` from A with B in `carried` |
| V-03 | Turn B's antenna back on | B back to green (1) within a few minutes |
| V-04 | Move A away from the gateway (or dummy-load it) | A's light leaves green within 5 min; `STATUS?` says `link` is no longer `InRange` within ~95 s |
| V-05 | Hold B's button 3 s while B is only reachable through A | gateway prints `sos` (hops 1); B's light flashes red fast, then stays green |
| V-06 | Hold B's button 3 s again during an SOS | gateway prints `cancel` |
| V-07 | Two in-range boats hearing B | B's location is carried, but not by both every time |
| V-08 | Leave running 1 hour | no resets (watchdog), no stuck lights |
| V-09 | Cover one boat's GPS antenna with metal | green ends 5 min after its last fix, then orange |
| V-10 | Unplug the bench gateway | every light leaves green within 5 min |
| V-11 | Connect a phone to one boat | only that box flashes white for 5 s |
| V-12 | Take a boat out at noon, and into a dark room | one, two and three flashes can be counted at arm's length |
| V-13 | Run a cell down to the end | note the voltage at which green, then blue, can't be seen any more; then what the light does |
| V-14 | Meter in the battery lead of one boat, 5 min after its first GPS fix, no phone near | about 60 to 80 mA on average, not over 100; it changes as the GPS sleeps and wakes |
| V-15 | `STATUS?` every few seconds for 15 min on a boat with a clear sky, for **each kind of GPS module you buy** | `gps=` goes from `on` to `asleep` and back. `wont-sleep`: the module doesn't do as told, it works but costs about 20 mA |
| V-16 | The same boat: press the button briefly while `gps=asleep` | `gps=on` at once |
| V-17 | Note `fix=` and `sats=` over an hour under a clear sky | a position at every send. Often late: raise `GPS_AHEAD_MS` |
| V-18 | Phone app, ten tries from 5 m | the box is found and connects every time, a second or two later than before |
| V-19 | Hold the button 3 s while `gps=asleep` | SOS answered as before; the position on land is where the boat is |
