"""Semtech UDP packet-forwarder protocol (v2), server side.

The SX1302 HAL's lora_pkt_fwd sends PUSH_DATA (received packets) and
PULL_DATA (keep-alive that opens the downlink path) to this server, and we
answer with PUSH_ACK / PULL_ACK. Downlinks go out as PULL_RESP; the forwarder
answers with TX_ACK.
"""
from __future__ import annotations

import base64
import json
import os
import struct

PROTOCOL_VERSION = 2
PUSH_DATA, PUSH_ACK, PULL_DATA, PULL_RESP, PULL_ACK, TX_ACK = 0, 1, 2, 3, 4, 5


class Packet:
    def __init__(self, ident: int, token: int, eui: bytes | None, payload: dict | None):
        self.ident, self.token, self.eui, self.payload = ident, token, eui, payload


def parse(data: bytes) -> Packet | None:
    if len(data) < 4 or data[0] != PROTOCOL_VERSION:
        return None
    token = struct.unpack_from(">H", data, 1)[0]
    ident = data[3]
    eui = None
    body = b""
    if ident in (PUSH_DATA, PULL_DATA, TX_ACK):
        if len(data) < 12:
            return None
        eui, body = data[4:12], data[12:]
    payload = None
    if body:
        try:
            payload = json.loads(body.decode("utf-8", "replace").rstrip("\x00"))
        except ValueError:
            payload = None
    return Packet(ident, token, eui, payload)


def ack(packet: Packet) -> bytes | None:
    if packet.ident == PUSH_DATA:
        return bytes([PROTOCOL_VERSION]) + struct.pack(">H", packet.token) + bytes([PUSH_ACK])
    if packet.ident == PULL_DATA:
        return bytes([PROTOCOL_VERSION]) + struct.pack(">H", packet.token) + bytes([PULL_ACK])
    return None


class Drop:
    """A packet the radio heard that is not ours to pass on (kept for the console's debug view)."""
    __slots__ = ("reason", "freq", "datr", "snr", "rssi")

    def __init__(self, reason: str, freq: float, datr: str, snr: float, rssi: float):
        self.reason, self.freq, self.datr, self.snr, self.rssi = reason, freq, datr, snr, rssi


def classify(packet: Packet, freq_mhz: float, datr: str):
    """Split a PUSH_DATA into ([(raw, snr, rssi)] on our channel and CRC-good, [Drop])."""
    good, drops = [], []
    if packet.ident != PUSH_DATA or not packet.payload:
        return good, drops
    for rx in packet.payload.get("rxpk", []) or []:
        try:
            freq = float(rx.get("freq", 0))
            snr, rssi = float(rx.get("lsnr", 0.0)), float(rx.get("rssi", 0.0))
        except (TypeError, ValueError):
            continue
        rx_datr = str(rx.get("datr", ""))
        if rx.get("modu") != "LORA":
            drops.append(Drop("not_lora", freq, rx_datr, snr, rssi))
        elif abs(freq - freq_mhz) > 0.01:
            drops.append(Drop("wrong_freq", freq, rx_datr, snr, rssi))
        elif rx_datr != datr:
            drops.append(Drop("wrong_datr", freq, rx_datr, snr, rssi))
        elif rx.get("stat") != 1:
            drops.append(Drop("crc_failed" if rx.get("stat") == -1 else "no_crc", freq, rx_datr, snr, rssi))
        else:
            try:
                good.append((base64.b64decode(rx.get("data", "")), snr, rssi))
            except ValueError:
                drops.append(Drop("bad_base64", freq, rx_datr, snr, rssi))
    return good, drops


def rx_frames(packet: Packet, freq_mhz: float, datr: str):
    """Yield (raw bytes, snr, rssi) for CRC-good LoRa packets on our channel."""
    yield from classify(packet, freq_mhz, datr)[0]


def pull_resp(frame: bytes, freq_mhz: float, datr: str, codr: str, power_dbm: int, rfch: int = 0) -> bytes:
    txpk = {
        "imme": True,              # send now: boats listen all the time
        "freq": freq_mhz,
        "rfch": rfch,
        "powe": power_dbm,
        "modu": "LORA",
        "datr": datr,
        "codr": codr,
        "ipol": False,             # boats receive normal (not inverted) chirps
        "prea": 8,
        "size": len(frame),
        "data": base64.b64encode(frame).decode(),
    }
    token = struct.unpack(">H", os.urandom(2))[0]
    return (bytes([PROTOCOL_VERSION]) + struct.pack(">H", token) + bytes([PULL_RESP]) +
            json.dumps({"txpk": txpk}, separators=(",", ":")).encode())
