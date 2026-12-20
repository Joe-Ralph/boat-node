# v3 bench test (3 boats + bench gateway)

Flash 3 boards with `boatnode_v1_bench` and 1 board with `bench_gateway`.
Watch the gateway's USB serial: one JSON line per frame heard.

| # | Setup | Pass |
|---|---|---|
| V-01 | All 4 boards on the desk | within ~2 min every boat light is green; gateway prints `pos` from all 3 |
| V-02 | Boat B behind a 50 ohm dummy load instead of its antenna, next to boat A | B goes amber then blue blink; gateway prints `relay` from A with B in `carried` |
| V-03 | Turn B's antenna back on | B back to green within a few minutes |
| V-04 | Move A away from the gateway (or dummy-load it) | A's light leaves green within ~95 s |
| V-05 | Hold B's button 3 s while B is only reachable through A | gateway prints `sos` (hops 1); B's light turns to green pulse |
| V-06 | Hold B's button 3 s again during an SOS | gateway prints `cancel` |
| V-07 | Two in-range boats hearing B | B's location is carried, but not by both every time |
| V-08 | Leave running 1 hour | no resets (watchdog), no stuck lights |
