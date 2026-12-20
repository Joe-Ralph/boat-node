"""Land-gateway behaviour, hardware-free. Mirrors firmware/src/node/gateway_node.cpp.

- Every new frame goes to the backend (POS, RELAY, SOS, CANCEL).
- Every 30 s a beacon lists what land heard: locations heard directly first
  (they decide whether a boat counts as "in range"), then locations carried
  inside RELAY frames. Each listing goes out in two beacons.
- SOS copies are forwarded to the backend at most every 20 s per (boat, seq);
  the backend checks the signature and returns the signed answer to transmit.
"""
from __future__ import annotations

from collections import OrderedDict
from dataclasses import dataclass

from . import protocol as p

BEACON_INTERVAL_S = 30.0
SOS_REFORWARD_S = 20.0
PENDING_CAP = 32
DEDUP_CAP = 256


@dataclass
class _Pending:
    direct: bool
    announced: int = 0


class GatewayLogic:
    def __init__(self, gw_src: int = p.GATEWAY_MIN):
        self.gw_src = gw_src
        self.beacon_seq = 0
        self.next_beacon_at = 0.0
        self._pending: "OrderedDict[tuple[int, int], _Pending]" = OrderedDict()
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
        if p.is_gateway(f.src):
            return f, False                       # another gateway's beacon/ack
        self.stats["rx"] += 1

        key = (f.src, f.seq, f.type)
        first = key not in self._seen
        if first:
            self._seen[key] = None
            while len(self._seen) > DEDUP_CAP:
                self._seen.popitem(last=False)
        else:
            self.stats["rx_dup"] += 1

        if f.type in (p.POS, p.RELAY):
            self._note(f.src, f.seq, direct=f.hops == 0)
            for e in f.entries:
                self._note(e.src, e.seq, direct=False)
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

    def _note(self, src: int, seq: int, direct: bool) -> None:
        k = (src, seq)
        if k in self._pending:
            self._pending[k].direct |= direct
            return
        if len(self._pending) >= PENDING_CAP:
            # drop the most-announced, else the oldest
            victim = max(self._pending, key=lambda x: self._pending[x].announced)
            del self._pending[victim]
        self._pending[k] = _Pending(direct=direct)

    # ------------------------------------------------------------------ beacon
    def beacon_due(self, now: float) -> bool:
        return now >= self.next_beacon_at

    def make_beacon(self, now: float, unix_now: int) -> bytes:
        self.next_beacon_at = now + BEACON_INTERVAL_S
        direct: list[tuple[int, int]] = []
        relayed: list[tuple[int, int]] = []
        for want_direct in (True, False):
            for k, v in list(self._pending.items()):
                if v.direct != want_direct or len(direct) + len(relayed) >= p.BEACON_MAX_ACKS:
                    continue
                (direct if v.direct else relayed).append(k)
                v.announced += 1
                if v.announced >= 2:
                    del self._pending[k]
        self.beacon_seq = (self.beacon_seq + 1) & 0xFFFF
        self.stats["beacons"] += 1
        return p.encode_beacon(self.gw_src, self.beacon_seq, unix_now, direct, relayed)
