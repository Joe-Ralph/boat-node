"""Land-gateway behaviour, hardware-free. Mirrors firmware/src/node/gateway_node.cpp.

- Every new frame goes to the backend (POS, RELAY, SOS, CANCEL).
- Every 30 s, in land's window of the slot clock, a beacon says how long the
  fleet's send cycle is and lists 8 boats: those heard directly in turn, the
  longest unlisted first (it decides whether a boat counts as "in range"), then
  with room left those that arrived inside RELAY frames. A HAVE frame after it
  says whose locations of the last 30 s arrived at all, so that boats carry
  again what is missing and nothing else.
- SOS copies are forwarded to the backend at most every 8 s per (boat, seq);
  the backend checks the signature and returns the signed answer to transmit.
"""
from __future__ import annotations

from collections import OrderedDict
from dataclasses import dataclass

from . import protocol as p

SOS_REFORWARD_S = 8.0
KNOWS_FLEET_S = 300.0                # after a start: every boat has sent by then
BOAT_KEPT_S = 600.0
DEDUP_CAP = 256


@dataclass
class _Boat:
    seq: int                         # of its newest location
    heard_at: float
    direct_at: float | None = None
    carried: bool = False
    listed_at: float = -1.0
    fresh: bool = True               # not listed with this seq yet


class GatewayLogic:
    def __init__(self, gw_src: int = p.GATEWAY_MIN):
        self.gw_src = gw_src
        self.beacon_seq = 0
        self.beacon_block = -1       # the 30 s block the last beacon went out in
        self.cycle = 1
        self._told = 0               # the longest cycle boats named: after a restart land doesn't know all boats yet
        self._first_at: float | None = None
        self._boats: dict[int, _Boat] = {}
        self._have: "OrderedDict[int, set[int]]" = OrderedDict()   # seq (time / 30 s) -> boats
        self._seen: "OrderedDict[tuple[int, int, int], None]" = OrderedDict()
        self._sos_forwarded: dict[tuple[int, int], float] = {}
        self.stats = {"rx": 0, "rx_bad": 0, "rx_dup": 0, "beacons": 0}

    # ------------------------------------------------------------------ receive
    def on_frame(self, raw: bytes, now: float) -> tuple[p.Frame | None, bool]:
        """Returns (frame, upload). upload=True if the backend should get it."""
        try:
            f = p.decode(raw)
        except p.DecodeError:
            self.stats["rx_bad"] += 1
            return None, False
        if p.is_gateway(f.src):
            return f, False                       # another gateway's beacon/ack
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
            last = self._sos_forwarded.get((f.src, f.seq))
            if last is None or now - last >= SOS_REFORWARD_S:
                self._sos_forwarded[(f.src, f.seq)] = now
                if len(self._sos_forwarded) > 64:
                    self._sos_forwarded.pop(next(iter(self._sos_forwarded)))
                return f, True
            return f, False
        if f.type == p.CANCEL:
            return f, first
        return f, False                           # ACK copies from boats: nothing to do

    def _note(self, src: int, seq: int, direct: bool, now: float) -> None:
        self._have.setdefault(seq, set()).add(src)
        b = self._boats.get(src)
        if b is None:
            b = self._boats[src] = _Boat(seq, now)
        elif 0 < (seq - b.seq) & 0xFFFF < 0x8000:
            b.seq, b.fresh = seq, True
        b.heard_at = now
        if direct:
            b.direct_at = now
        else:
            b.carried = True

    # ------------------------------------------------------------------ beacon
    def beacon_due(self, utc: float) -> bool:
        """utc: unix time of the slot clock. Once in every block, inside land's window."""
        return int(utc // p.BLOCK_S) != self.beacon_block and p.BEACON_AT_S <= utc % p.BLOCK_S < p.LAND_WINDOW_S

    def make_beacon(self, now: float, utc: float) -> bytes:
        self.beacon_block = int(utc // p.BLOCK_S)
        self._boats = {s: b for s, b in self._boats.items() if now - b.heard_at <= BOAT_KEPT_S}
        self.cycle = p.cycle_for(len(self._boats), self.cycle)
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
        while len(self._have) > 200:                 # older firmware counts its seqs from 1: they come and go
            self._have.popitem(last=False)
        code = self.cycle if self._boats else 0      # nobody heard yet: boats keep the cycle they have
        return p.encode_beacon(self.gw_src, self.beacon_seq, int(utc), direct, relayed, code << p.CYCLE_SHIFT)

    def make_have(self, utc: float) -> bytes:
        block = int(utc // p.BLOCK_S) - 1 & 0xFFFF
        have = self._have.get(block, set())
        # Two boats can share a bit: it has to be true of both. A boat sends in every 2nd, 4th or 8th block, so its
        # last number tells if one is due.
        due = {s % p.HAVE_BITS for s, b in self._boats.items()
               if 1 <= (block - b.seq) & 0xFFFF <= 40 and ((block - b.seq) & 0xFFFF) % (2 << (self.cycle - 1)) == 0}
        return p.encode_have(self.gw_src, block, int(utc), {s for s in have if s % p.HAVE_BITS not in due},
                             self.cycle << p.CYCLE_SHIFT)
