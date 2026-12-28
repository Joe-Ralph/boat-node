"""BoatNode mesh protocol v3: decode frames, encode beacons.

Mirrors firmware/src/mesh/codec.cpp byte for byte (little-endian). Tests decode
frames produced by the firmware's own encoder (protocol/fixtures/v3_frames.json).
The Pi never holds boat secrets: SOS signatures are checked and answered by the
backend, so there is no HMAC code here.
"""
from __future__ import annotations

import struct
from dataclasses import dataclass, field

MAGIC = 0xBA
VER = 0x03

POS, SOS, ACK, CANCEL, RELAY, BEACON, HAVE, PACK = 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08
TYPE_NAMES = {POS: "pos", SOS: "sos", ACK: "ack", CANCEL: "cancel", RELAY: "relay", BEACON: "beacon", HAVE: "have", PACK: "pack"}

FLAG_IN_RANGE = 0x01
FLAG_RELAY_REQ = 0x02
FLAG_JOURNEY = 0x04
FLAG_GPS_FIX = 0x08
FLAG_LOW_BATT = 0x10
CYCLE_SHIFT = 5                      # bits 5-6: length of the fleet's send cycle, 1 = 60 s, 2 = 120 s, 3 = 240 s

# The slot clock (firmware/src/mesh/constants.h, "Slots"): UTC in 30 s blocks. Each begins with land's window.
BLOCK_S = 30.0
LAND_WINDOW_S = 1.5
BEACON_AT_S = 0.3
SLOT_S = 0.5
SLOTS_PER_BLOCK = 57
CYCLE_BOATS = (108, 216)             # up to this many boats: cycle 1, cycle 2; more: cycle 3


def cycle_for(boats: int, now: int) -> int:
    """The cycle code for this many boats. `now` keeps it from flapping at the edges."""
    c = 1 if boats <= CYCLE_BOATS[0] else 2 if boats <= CYCLE_BOATS[1] else 3
    if c < now and boats > CYCLE_BOATS[now - 2] * 0.9:
        c = now
    return c


def cycle_code(flags: int) -> int:
    return flags >> CYCLE_SHIFT & 3


def home_slot_s(src: int, code: int) -> tuple[float, float]:
    """(where in its cycle a boat's own slot starts, length of the cycle), unless a clash made it move."""
    slot = src % (SLOTS_PER_BLOCK * 2 << code - 1)
    return slot // SLOTS_PER_BLOCK * BLOCK_S + LAND_WINDOW_S + slot % SLOTS_PER_BLOCK * SLOT_S, BLOCK_S * (2 << code - 1)


HDR_LEN = 14
LOC_LEN = 14
ENTRY_LEN = 14
POS_LEN = HDR_LEN + LOC_LEN + 2
SOS_LEN = HDR_LEN + 16 + 4 + 2
ACK_LEN = HDR_LEN + 5 + 4 + 2
CANCEL_LEN = HDR_LEN + 4 + 4 + 2
RELAY_MAX = 6
PACK_MAX = 5
PACK_UNIT = 200                      # 1e-7 deg
BEACON_MAX_ACKS = 8
HAVE_BITS = 232
HAVE_LEN = HDR_LEN + HAVE_BITS // 8 + 2
TTL_MAX = 6
MAX_FRAME = 128
GATEWAY_MIN = 0xFFF0


def relay_len(n: int) -> int:
    return HDR_LEN + LOC_LEN + 1 + n * ENTRY_LEN + 2


def beacon_len(n: int) -> int:
    return HDR_LEN + 2 + n * 4 + 2


def is_gateway(src: int) -> bool:
    return GATEWAY_MIN <= src < 0xFFFF


def crc16_ccitt(data: bytes, init: int = 0xFFFF) -> int:
    crc = init
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


class DecodeError(ValueError):
    pass


@dataclass
class Location:
    lat1e7: int = 0
    lon1e7: int = 0
    spd_cms: int = 0
    hdg_cdeg: int = 0
    batt_pc: int = 0xFF
    gw_hops: int = 0xFF

    @property
    def has_position(self) -> bool:
        return not (self.lat1e7 == 0 and self.lon1e7 == 0)


@dataclass
class RelayEntry:
    src: int
    seq: int
    lat1e7: int
    lon1e7: int
    age_4s: int
    batt_pc: int


@dataclass
class Frame:
    type: int
    flags: int
    src: int
    seq: int
    ts: int
    hops: int
    ttl: int
    raw: bytes
    loc: Location | None = None
    entries: list[RelayEntry] = field(default_factory=list)
    acks_direct: list[tuple[int, int]] = field(default_factory=list)
    acks_relayed: list[tuple[int, int]] = field(default_factory=list)
    reason: int = 0
    trigger_user: int = 0
    cancel_seq: int = 0
    ack_src: int = 0
    ack_seq: int = 0
    status: int = 0
    have: bytes = b""

    @property
    def type_name(self) -> str:
        return TYPE_NAMES.get(self.type, "?")


_HDR = struct.Struct("<BBBBHHIBB")
_LOC = struct.Struct("<iiHHBB")
_ENTRY = struct.Struct("<HHiiBB")


def _expected_len(buf: bytes) -> int:
    t = buf[2]
    if t == POS:
        return POS_LEN
    if t == SOS:
        return SOS_LEN
    if t == ACK:
        return ACK_LEN
    if t == CANCEL:
        return CANCEL_LEN
    if t == HAVE:
        return HAVE_LEN
    if t == RELAY:
        if len(buf) < relay_len(0):
            raise DecodeError("too short for relay")
        n = buf[HDR_LEN + LOC_LEN]
        if n > RELAY_MAX:
            raise DecodeError("too many relay entries")
        return relay_len(n)
    if t == PACK:
        if len(buf) < HDR_LEN + LOC_LEN + 3 or buf[HDR_LEN + LOC_LEN] > PACK_MAX:
            raise DecodeError("bad pack")
        return HDR_LEN + LOC_LEN + 3 + 8 * buf[HDR_LEN + LOC_LEN]
    if t == BEACON:
        if len(buf) < beacon_len(0):
            raise DecodeError("too short for beacon")
        n = buf[HDR_LEN] + buf[HDR_LEN + 1]
        if n > BEACON_MAX_ACKS:
            raise DecodeError("too many acks")
        return beacon_len(n)
    raise DecodeError(f"unknown type {t:#x}")


def decode(buf: bytes) -> Frame:
    buf = bytes(buf)
    if len(buf) < HDR_LEN + 2:
        raise DecodeError("too short")
    if len(buf) > MAX_FRAME:
        raise DecodeError("too long")
    if buf[0] != MAGIC or buf[1] != VER:
        raise DecodeError("not a v3 BoatNode frame")
    if len(buf) != _expected_len(buf):
        raise DecodeError("bad length")
    if crc16_ccitt(buf[:-2]) != struct.unpack_from("<H", buf, len(buf) - 2)[0]:
        raise DecodeError("bad crc")

    _, _, t, flags, src, seq, ts, hops, ttl = _HDR.unpack_from(buf, 0)
    if ttl == 0 or ttl > TTL_MAX or hops > ttl:
        raise DecodeError("bad hops/ttl")
    f = Frame(type=t, flags=flags, src=src, seq=seq, ts=ts, hops=hops, ttl=ttl, raw=buf)
    o = HDR_LEN
    if t in (POS, RELAY, PACK):
        f.loc = Location(*_LOC.unpack_from(buf, o))
        o += LOC_LEN
        if t == PACK:
            for k in range(buf[o]):
                s, dlat, dlon, age, x = struct.unpack_from("<HhhBB", buf, o + 1 + 8 * k)
                f.entries.append(RelayEntry(s, (seq - (x & 15)) & 0xFFFF, f.loc.lat1e7 + dlat * PACK_UNIT, f.loc.lon1e7 + dlon * PACK_UNIT,
                                            age, 0xFF if x >> 4 == 15 else (x >> 4) * 7))
        if t == RELAY:
            n = buf[o]
            o += 1
            for _ in range(n):
                f.entries.append(RelayEntry(*_ENTRY.unpack_from(buf, o)))
                o += ENTRY_LEN
    elif t == BEACON:
        nd, nr = buf[o], buf[o + 1]
        o += 2
        for i in range(nd + nr):
            pair = struct.unpack_from("<HH", buf, o)
            o += 4
            (f.acks_direct if i < nd else f.acks_relayed).append(pair)
    elif t == HAVE:
        f.have = buf[o:-2]
    elif t == SOS:
        lat, lon, spd, hdg, batt, reason, user = struct.unpack_from("<iiHHBBH", buf, o)
        f.loc = Location(lat, lon, spd, hdg, batt, 0xFF)
        f.reason, f.trigger_user = reason, user
    elif t == ACK:
        f.ack_src, f.ack_seq, f.status = struct.unpack_from("<HHB", buf, o)
    elif t == CANCEL:
        f.cancel_seq, f.trigger_user = struct.unpack_from("<HH", buf, o)
    return f


def encode_beacon(src: int, seq: int, ts: int, direct: list[tuple[int, int]],
                  relayed: list[tuple[int, int]], flags: int = 0) -> bytes:
    direct = direct[:BEACON_MAX_ACKS]
    relayed = relayed[: BEACON_MAX_ACKS - len(direct)]
    body = bytearray(_HDR.pack(MAGIC, VER, BEACON, flags, src, seq & 0xFFFF, ts & 0xFFFFFFFF, 0, 1))
    body += bytes([len(direct), len(relayed)])
    for s, q in direct + relayed:
        body += struct.pack("<HH", s, q)
    body += struct.pack("<H", crc16_ccitt(bytes(body)))
    return bytes(body)


def encode_have(src: int, seq: int, ts: int, boats: set[int], flags: int = 0) -> bytes:
    """Whose locations with this seq (a 30 s block of time) land has. Boats carry again what is missing."""
    bits = bytearray(HAVE_BITS // 8)
    for b in boats:
        bits[b % HAVE_BITS // 8] |= 1 << (b % HAVE_BITS % 8)
    body = _HDR.pack(MAGIC, VER, HAVE, flags, src, seq & 0xFFFF, ts & 0xFFFFFFFF, 0, 1) + bytes(bits)
    return body + struct.pack("<H", crc16_ccitt(body))


def as_relay(f: Frame) -> bytes:
    """A PACK frame written out as the RELAY frame it stands for: the backend knows only that form."""
    body = _HDR.pack(MAGIC, VER, RELAY, f.flags, f.src, f.seq, f.ts, f.hops, f.ttl)
    loc = f.loc
    body += _LOC.pack(loc.lat1e7, loc.lon1e7, loc.spd_cms, loc.hdg_cdeg, loc.batt_pc, loc.gw_hops) + bytes([len(f.entries)])
    for e in f.entries:
        body += _ENTRY.pack(e.src, e.seq, e.lat1e7, e.lon1e7, e.age_4s, e.batt_pc)
    return body + struct.pack("<H", crc16_ccitt(body))


def airtime_ms(payload_len: int, sf: int = 9, bw_hz: int = 125_000, cr: int = 1, preamble: int = 8) -> float:
    """LoRa time on air (explicit header, CRC on), as in the Semtech calculator."""
    import math
    ts = (2 ** sf) / bw_hz
    de = 1 if ts > 0.016 else 0
    n = 8 + max(math.ceil((8 * payload_len - 4 * sf + 28 + 16) / (4 * (sf - 2 * de))) * (cr + 4), 0)
    return (preamble + 4.25 + n) * ts * 1000
