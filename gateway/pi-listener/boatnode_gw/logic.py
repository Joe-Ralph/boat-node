"""Land-gateway behaviour, hardware-free. Mirrors firmware/src/node/gateway_node.cpp.

- Every new frame goes to the backend (POS, RELAY, SOS, CANCEL).
- Every 30 s, in this Pi's turn on the slot clock, a beacon says how long the
  fleet's send cycle is and lists 8 boats: those heard directly in turn, the
  longest unlisted first (it decides whether a boat counts as "in range"), then
  with room left those that arrived inside RELAY frames. A HAVE frame after it
  says whose locations of the last cycle arrived at all, so that boats carry
  again what is missing and nothing else. Both frames say so when this Pi has
  no way to the backend: then boats near it, with room left in their frames,
  say what it has once more for another Pi to hear, and their light stops
  saying that they are tracked.
- SOS copies are forwarded to the backend at most every 8 s per (boat, seq);
  the backend checks the signature and returns the signed answer to transmit.
"""
from __future__ import annotations

from collections import OrderedDict
from dataclasses import dataclass

from . import protocol as p

SOS_REFORWARD_S = 8.0
SOS_SAME_CALL_S = 30.0               # the very same frame: the caller only makes sure that someone hears it
KNOWS_FLEET_S = 300.0                # after a start: every boat has sent by then
BOAT_KEPT_S = 600.0
TURN_KEPT_S = 600.0                  # another Pi not heard for this long: its turn is free for boats
DEDUP_CAP = 256


@dataclass
class _Boat:
    seq: int                         # of its newest location
    heard_at: float
    direct_at: float | None = None
    carried: bool = False
    listed_at: float = -1.0
    fresh: bool = True               # not listed with this seq yet
    seq_at: float = 0.0


class GatewayLogic:
    def __init__(self, gw_src: int = p.GATEWAY_MIN):
        self.set_number(gw_src)
        self.offline = False         # what boats say stays on this Pi: they must not tell their crew that they are tracked
        self.beacon_seq = 0
        self.beacon_block = -1       # the 30 s block the last beacon went out in
        self.cycle = 1               # code, see protocol.CYCLE_BLOCKS
        self._told = 0               # the longest cycle boats named: after a restart land doesn't know all boats yet
        self._first_at: float | None = None
        self._boats: dict[int, _Boat] = {}
        self._turns: dict[int, float] = {}        # when another Pi with this turn was last heard
        self.sos_ttl: dict[int, int] = {}         # how many repeats each caller's last SOS was allowed,
        self._sos_ts: dict[int, int] = {}         # and the time in the last one that went to the backend
        self._seen: "OrderedDict[tuple[int, int, int], None]" = OrderedDict()
        self._sos_forwarded: dict[tuple[int, int], float] = {}
        self.stats = {"rx": 0, "rx_bad": 0, "rx_dup": 0, "beacons": 0, "rx_bad_reasons": {}}

    # ------------------------------------------------------------------ receive
    def on_frame(self, raw: bytes, now: float) -> tuple[p.Frame | None, bool]:
        """Returns (frame, upload). upload=True if the backend should get it."""
        try:
            f = p.decode(raw)
        except p.DecodeError as e:
            self.stats["rx_bad"] += 1
            reasons = self.stats["rx_bad_reasons"]
            key = str(e)[:40]
            if key in reasons or len(reasons) < 16:
                reasons[key] = reasons.get(key, 0) + 1
            return None, False
        if p.is_gateway(f.src):                   # another gateway's beacon/ack
            if f.type in (p.BEACON, p.HAVE):
                self._turns[p.turn_of(f.src)] = now
            return f, False
        self.stats["rx"] += 1
        self._told = max(self._told, p.cycle_code(f.flags))
        if self._first_at is None:
            self._first_at = now

        key = (f.src, f.seq, f.type)
        first = key not in self._seen
        if first:
            self._seen[key] = None
            while len(self._seen) > DEDUP_CAP:
                self._seen.popitem(last=False)
        else:
            self.stats["rx_dup"] += 1

        if f.type in (p.POS, p.RELAY, p.PACK):
            self._note(f.src, f.seq, f.hops == 0, now)
            for e in f.entries:
                self._note(e.src, e.seq, False, now)
            return f, first
        if f.type == p.SOS:
            self.sos_ttl[f.src] = f.ttl
            last = self._sos_forwarded.get((f.src, f.seq))
            same = f.ts != 0 and self._sos_ts.get(f.src) == f.ts
            if last is None or now - last >= (SOS_SAME_CALL_S if same else SOS_REFORWARD_S):
                self._sos_forwarded[(f.src, f.seq)] = now
                self._sos_ts[f.src] = f.ts
                if len(self._sos_forwarded) > 64:
                    self._sos_forwarded.pop(next(iter(self._sos_forwarded)))
                return f, True
            return f, False
        if f.type == p.CANCEL:
            return f, first
        return f, False                           # ACK copies from boats: nothing to do

    def _note(self, src: int, seq: int, direct: bool, now: float) -> None:
        b = self._boats.get(src)
        if b is None:
            b = self._boats[src] = _Boat(seq, now, seq_at=now)
        # Nothing newer for minutes: a boat that numbered from 1 until it knew the time.
        elif 0 < (seq - b.seq) & 0xFFFF < 0x8000 or (seq != b.seq and now - b.seq_at > 240):
            b.seq, b.fresh, b.seq_at = seq, True, now
        b.heard_at = now
        if direct:
            b.direct_at = now
        else:
            b.carried = True

    def set_number(self, gw_src: int) -> None:
        """The address decides when this Pi sends its beacon."""
        self.gw_src = gw_src
        self.turn = p.turn_of(gw_src)

    # ------------------------------------------------------------------ beacon
    def beacon_due(self, utc: float) -> bool:
        """utc: unix time of the slot clock. Once in every block, in this Pi's turn and early enough to end in it."""
        at = p.beacon_at_s(self.turn)
        until = p.LAND_WINDOW_S if self.turn == 0 else p.turn_end_s(self.turn) - 0.4
        return int(utc // p.BLOCK_S) != self.beacon_block and at <= utc % p.BLOCK_S < until

    def make_beacon(self, now: float, utc: float) -> bytes:
        self.beacon_block = int(utc // p.BLOCK_S)
        self._boats = {s: b for s, b in self._boats.items() if now - b.heard_at <= BOAT_KEPT_S}
        turns = sum(t == self.turn or now - self._turns.get(t, -1e9) <= TURN_KEPT_S for t in range(1, p.LAND_TURNS))
        self.cycle = p.cycle_for(len(self._boats), self.cycle, turns)
        if self._first_at is not None and now - self._first_at < KNOWS_FLEET_S:
            self.cycle = max(self.cycle, self._told)
        direct: list[tuple[int, int]] = []
        relayed: list[tuple[int, int]] = []
        for src, b in sorted(self._boats.items(), key=lambda kv: kv[1].listed_at):
            if b.direct_at is not None and now - b.direct_at <= BOAT_KEPT_S / 2:
                direct.append((src, b.seq))
            elif b.carried and b.fresh and now - b.heard_at <= BOAT_KEPT_S / 2:
                relayed.append((src, b.seq))
        direct = direct[:p.BEACON_MAX_ACKS]
        relayed = relayed[:p.BEACON_MAX_ACKS - len(direct)]
        for src, _ in direct + relayed:
            self._boats[src].listed_at, self._boats[src].fresh = now, False
        self.beacon_seq = (self.beacon_seq + 1) & 0xFFFF
        self.stats["beacons"] += 1
        code = self.cycle if self._boats else 0      # nobody heard yet: boats keep the cycle they have
        return p.encode_beacon(self.gw_src, self.beacon_seq, int(utc), direct, relayed, code << p.CYCLE_SHIFT | self._state())

    def _state(self) -> int:
        return p.FLAG_LAND_OFFLINE if self.offline else 0

    def make_have(self, utc: float) -> bytes:
        # At the end of a block that block's boats have all sent. At its start the one before is the last.
        block = int(utc // p.BLOCK_S) - (0 if self.turn else 1) & 0xFFFF
        have, lacks = set(), set()
        for src, b in self._boats.items():
            since = (block - b.seq + 1 & 0xFFFF) - 1     # -1: a boat that sent twice in a block is one ahead
            if since <= 40:                              # older firmware counts its seqs from 1: not these
                (have if since < p.CYCLE_BLOCKS[self.cycle] else lacks).add(src)
        # Two boats can share a bit: it has to be true of both.
        lacks = {s % p.HAVE_BITS for s in lacks}
        return p.encode_have(self.gw_src, block, int(utc), {s for s in have if s % p.HAVE_BITS not in lacks},
                             self.cycle << p.CYCLE_SHIFT | self._state())
