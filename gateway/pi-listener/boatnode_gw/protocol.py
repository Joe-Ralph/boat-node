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

POS, SOS, ACK, CANCEL, RELAY, BEACON, HAVE, PACK = 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x09
TYPE_NAMES = {POS: "pos", SOS: "sos", ACK: "ack", CANCEL: "cancel", RELAY: "relay", BEACON: "beacon", HAVE: "have", PACK: "pack"}

FLAG_IN_RANGE = 0x01
FLAG_RELAY_REQ = 0x02
FLAG_JOURNEY = 0x04
FLAG_GPS_FIX = 0x08
FLAG_LOW_BATT = 0x10
FLAG_LAND_OFFLINE = 0x10              # the same bit in a frame from land: this Pi can't pass on what it hears
CYCLE_SHIFT = 5                      # bits 5-7: length of the fleet's send cycle, see CYCLE_BLOCKS

# The slot clock (firmware/src/mesh/constants.h, "Slots"): UTC in 30 s blocks. Each begins with land's window.
BLOCK_S = 30.0
LAND_WINDOW_S = 1.5
BEACON_AT_S = 0.3
SLOT_S = 0.5
SLOTS_PER_BLOCK = 57
# Several Pis take turns (constants.h, LAND_TURNS): the first has the window at the start of the block, the others a second
# each at its end, taken from the boats' last slots: at 29, 28 and 27 s.
LAND_TURNS = 4
LAND_TURN_S = 1.0
TURN_BEACON_AT_S = 0.1
CYCLE_BLOCKS = (0, 1, 2, 3, 4, 6, 8, 0)   # by code: 30, 60, 90, 120, 180, 240 s
CYCLE_MAX = 6
BOATS_PER_BLOCK = 54                 # up to so many boats for each block of the cycle


def turn_of(gw_src: int) -> int:
    return (gw_src - GATEWAY_MIN) % LAND_TURNS


def beacon_at_s(turn: int) -> float:
    """Where in the block the Pi with this turn starts its beacon."""
    return BLOCK_S - turn * LAND_TURN_S + TURN_BEACON_AT_S if turn else BEACON_AT_S


def turn_end_s(turn: int) -> float:
    return BLOCK_S - (turn - 1) * LAND_TURN_S if turn else LAND_WINDOW_S


def cycle_for(boats: int, now: int, turns: int = 0) -> int:
    """The cycle code for this many boats. `now` keeps it from flapping at the edges. `turns`: how many Pis about have
    one of the turns at the end of the block. Each takes two of the boats' slots."""
    per_block = min(BOATS_PER_BLOCK, SLOTS_PER_BLOCK - 2 * turns - 1)
    # With one block and hardly a free slot in it, the boats whose own slot is in a Pi's turn never get through, so land
    # can't count them either: go to two blocks while some room is left.
    def fits(code: int) -> int:
        return CYCLE_BLOCKS[code] * per_block - (2 * turns if code == 1 else 0)
    c = 1
    while c < CYCLE_MAX and boats > fits(c):
        c += 1
    if c < now and boats > fits(now - 1) * 9 // 10:
        c = now
    return c


def cycle_code(flags: int) -> int:
    code = flags >> CYCLE_SHIFT & 7
    return code if code <= CYCLE_MAX else 0


def home_slot_s(src: int, code: int) -> tuple[float, float]:
    """(where in its cycle a boat's own slot starts, length of the cycle), unless a clash made it move."""
    slot = src % (SLOTS_PER_BLOCK * CYCLE_BLOCKS[code])
    return slot // SLOTS_PER_BLOCK * BLOCK_S + LAND_WINDOW_S + slot % SLOTS_PER_BLOCK * SLOT_S, BLOCK_S * CYCLE_BLOCKS[code]


HDR_LEN = 14
LOC_LEN = 14
ENTRY_LEN = 14
POS_LEN = HDR_LEN + LOC_LEN + 2
SOS_LEN = HDR_LEN + 16 + 4 + 2
ACK_LEN = HDR_LEN + 5 + 4 + 2
CANCEL_LEN = HDR_LEN + 4 + 4 + 2
RELAY_MAX = 6
PACK_MAX = 7
PACK_UNIT = 1600                     # 1e-7 deg, about 18 m
PACK_ENTRY_LEN = 6
BEACON_MAX_ACKS = 8
LOW_BATT_PC = 5                      # a carried boat with a low battery: under 10 %, more isn't said
HAVE_BITS = 232
HAVE_LEN = HDR_LEN + HAVE_BITS // 8 + 2
PACK_LEN_0 = HDR_LEN + LOC_LEN - 1 + 2
TTL_USUAL = 6                        # older boats and the backend take no more
TTL_MAX = 10
MAX_FRAME = 128
GATEWAY_MIN, GATEWAY_MAX = 0xFFF0, 0xFFFE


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


def _signed(v: int, bits: int) -> int:
    return v - (1 << bits) if v >> bits - 1 else v


def _batt(steps: int) -> int:
    return 0xFF if steps == 15 else steps * 7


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
        n = max(0, len(buf) - PACK_LEN_0) // PACK_ENTRY_LEN
        if n > PACK_MAX:
            raise DecodeError("too many pack entries")
        return PACK_LEN_0 + PACK_ENTRY_LEN * n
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
    if t == PACK:
        lat, lon, spd, hdg, y = struct.unpack_from("<iiHHB", buf, o)
        f.loc = Location(lat, lon, spd, hdg, _batt(y >> 4), 0xFF if y & 15 == 15 else y & 15)
        for k in range(o + 13, len(buf) - 2, PACK_ENTRY_LEN):
            s, d, x = struct.unpack_from("<H", buf, k)[0], int.from_bytes(buf[k + 2:k + 5], "little"), buf[k + 5]
            q = (seq - (x & 15)) & 0xFFFF
            age = _signed((ts // 30 - q) & 0xFFFF, 16) * 30 + ts % 30 - ((x >> 4 & 7) * 4 + 1)
            f.entries.append(RelayEntry(s, q, lat + _signed(d & 0xFFF, 12) * PACK_UNIT, lon + _signed(d >> 12, 12) * PACK_UNIT,
                                        min(max(age, 0) // 4, 255), LOW_BATT_PC if x & 0x80 else 0xFF))
    if t in (POS, RELAY):
        f.loc = Location(*_LOC.unpack_from(buf, o))
        o += LOC_LEN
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


def with_ttl(frame: bytes, ttl: int) -> bytes:
    """The same frame, allowed that many repeats. The signature doesn't cover the count."""
    b = bytearray(frame)
    b[12], b[13] = min(b[12], ttl), ttl
    b[-2:] = struct.pack("<H", crc16_ccitt(bytes(b[:-2])))
    return bytes(b)


def as_relay(f: Frame) -> list[bytes]:
    """A PACK frame written out as the RELAY frames it stands for (a RELAY holds 6): the backend knows only that form."""
    out = []
    for k in range(0, max(len(f.entries), 1), RELAY_MAX):
        part, loc = f.entries[k:k + RELAY_MAX], f.loc
        body = _HDR.pack(MAGIC, VER, RELAY, f.flags, f.src, f.seq, f.ts, f.hops, f.ttl)
        body += _LOC.pack(loc.lat1e7, loc.lon1e7, loc.spd_cms, loc.hdg_cdeg, loc.batt_pc, loc.gw_hops) + bytes([len(part)])
        for e in part:
            body += _ENTRY.pack(e.src, e.seq, e.lat1e7, e.lon1e7, e.age_4s, e.batt_pc)
        out.append(body + struct.pack("<H", crc16_ccitt(body)))
    return out


def airtime_ms(payload_len: int, sf: int = 9, bw_hz: int = 125_000, cr: int = 1, preamble: int = 8) -> float:
    """LoRa time on air (explicit header, CRC on), as in the Semtech calculator."""
    import math
    ts = (2 ** sf) / bw_hz
    de = 1 if ts > 0.016 else 0
    n = 8 + max(math.ceil((8 * payload_len - 4 * sf + 28 + 16) / (4 * (sf - 2 * de))) * (cr + 4), 0)
    return (preamble + 4.25 + n) * ts * 1000
