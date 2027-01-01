"""BoatNode land gateway service.

  lora_pkt_fwd (SX1302 HAL)  <-- UDP 127.0.0.1:1700 -->  this service  -- HTTPS -->  mesh-ingest

Run:  python3 -m boatnode_gw.main        (settings from environment, see README)
"""
from __future__ import annotations

import asyncio
import json
import logging
import os
import signal
import statistics
import time
from collections import deque

from . import protocol as p
from . import semtech
from .logic import GatewayLogic
from .uplink import Uplink

log = logging.getLogger("boatnode_gw")
VERSION = "0.5.0"
DROPS_KEPT = 24


SEND_DELAY_S = 0.15         # a boat's send starts this long after its slot does: lead, late GPS sentence, channel check
ANSWER_AGAIN_S = 4.5        # a call's repeats last about 4 s and can drown the first answer
ANSWER_TURN_S = 0.25        # other Pis get the same answer at the same moment: each sends it this much after the one before,
ANSWER_AGAIN_TURN_S = 1.0   # and the second time so much more, so that two copies that met don't meet again


class Config:
    def __init__(self, env=os.environ):
        self.bind_host = env.get("BOATNODE_UDP_HOST", "127.0.0.1")
        self.bind_port = int(env.get("BOATNODE_UDP_PORT", "1700"))
        self.backend_url = env.get("BOATNODE_BACKEND_URL", "")
        self.token = env.get("BOATNODE_GATEWAY_TOKEN", "")
        self.gateway_id = env.get("BOATNODE_GATEWAY_ID", "harbour-1")
        self.gateway_src = int(env.get("BOATNODE_GATEWAY_SRC", str(p.GATEWAY_MIN)), 0)
        self.freq_mhz = float(env.get("BOATNODE_FREQ_MHZ", "865.2"))
        self.datr = env.get("BOATNODE_DATR", "SF9BW125")
        self.codr = env.get("BOATNODE_CODR", "4/5")
        self.tx_power = int(env.get("BOATNODE_TX_POWER_DBM", "17"))
        self.spool = env.get("BOATNODE_SPOOL", "/var/lib/boatnode-gateway/spool.jsonl")
        self.flush_every_s = float(env.get("BOATNODE_FLUSH_EVERY_S", "2"))
        self.log_frames = env.get("BOATNODE_LOG_FRAMES", "1") == "1"


class GatewayProtocol(asyncio.DatagramProtocol):
    def __init__(self, svc: "Service"):
        self.svc = svc

    def connection_made(self, transport):
        self.svc.transport = transport

    def datagram_received(self, data, addr):
        self.svc.on_udp(data, addr)


class Service:
    def __init__(self, cfg: Config, uplink: Uplink | None = None, clock=time.monotonic, wall=time.time):
        self.cfg = cfg
        self.logic = GatewayLogic(self.kept_number() or cfg.gateway_src)
        self.uplink = uplink or Uplink(cfg.backend_url, cfg.token, cfg.gateway_id, cfg.gateway_src, cfg.spool)
        self.uplink.gateway_src = self.logic.gw_src
        self.uplink.stats = self.stats
        self.clock, self.wall = clock, wall
        self.uplink.clock, self.uplink.through = clock, clock()
        self.started = wall()
        self.tx_sent = 0
        self.tx_refused = 0
        self.last_tx_error = ""
        # packets heard but not ours: (reason, freq, datr) -> {count, last_at, snr, rssi}
        self.drops: dict[tuple[str, float, str], dict] = {}
        self.transport = None
        self.downlink_addr = None
        self.tx_queue: list[bytes] = []
        self.next_tx_at = 0.0
        self.flush_now = asyncio.Event()
        self.answers_soon: list[tuple[float, bytes]] = []   # (when, answer) to send a second time
        self.answers_again: list[bytes] = []          # SOS answers to repeat in land's next window
        self.clock_shift = 0.0                        # added to this computer's clock to get the boats' (GPS) time
        self._clock_diffs: deque[float] = deque(maxlen=40)
        self._fine_diffs: deque[float] = deque(maxlen=40)

    # ---------------------------------------------------------------- UDP in
    def on_udp(self, data: bytes, addr) -> None:
        pkt = semtech.parse(data)
        if pkt is None:
            return
        reply = semtech.ack(pkt)
        if reply and self.transport:
            self.transport.sendto(reply, addr)
        if pkt.ident == semtech.PULL_DATA:
            self.downlink_addr = addr
        elif pkt.ident == semtech.TX_ACK and pkt.payload:
            err = (pkt.payload.get("txpk_ack") or {}).get("error", "NONE")
            if err not in ("NONE", ""):
                self.tx_refused += 1
                self.last_tx_error = str(err)[:60]
                log.warning("forwarder refused a send: %s", err)
        elif pkt.ident == semtech.PUSH_DATA:
            good, drops = semtech.classify(pkt, self.cfg.freq_mhz, self.cfg.datr)
            for d in drops:
                self.note_drop(d)
            for raw, snr, rssi in good:
                self.on_frame(raw, snr, rssi)

    def note_drop(self, d: "semtech.Drop") -> None:
        key = (d.reason, round(d.freq, 4), d.datr)
        e = self.drops.get(key)
        if e is None:
            if len(self.drops) >= DROPS_KEPT:            # forget the stalest kind
                del self.drops[min(self.drops, key=lambda k: self.drops[k]["last_at"])]
            e = self.drops[key] = {"count": 0}
        e.update(count=e["count"] + 1, last_at=int(self.wall()), snr=d.snr, rssi=d.rssi)

    def stats(self) -> dict:
        s = self.logic.stats
        return {
            "version": VERSION,
            "uptime_s": int(self.wall() - self.started),
            "rx": s["rx"], "rx_dup": s["rx_dup"], "rx_bad": s["rx_bad"],
            "rx_bad_reasons": dict(s.get("rx_bad_reasons", {})),
            "beacons": s["beacons"], "tx_sent": self.tx_sent, "tx_refused": self.tx_refused,
            "last_tx_error": self.last_tx_error,
            "drops": [{"reason": k[0], "freq": k[1], "datr": k[2], **v}
                      for k, v in sorted(self.drops.items(), key=lambda kv: -kv[1]["last_at"])],
            "config": {"freq_mhz": self.cfg.freq_mhz, "datr": self.cfg.datr, "codr": self.cfg.codr,
                       "tx_power_dbm": self.cfg.tx_power, "gateway_src": self.logic.gw_src},
        }

    # ---------------------------------------------------------------- number
    # The console can choose this Pi's number, and with it its turn on the radio. It is kept beside the spool for a
    # start without internet, but only as long as the number in the settings file is still the one it replaced.
    def number_file(self) -> str:
        return os.path.join(os.path.dirname(self.cfg.spool) or ".", "number.json")

    def kept_number(self) -> int | None:
        try:
            with open(self.number_file(), encoding="utf-8") as fh:
                kept = json.load(fh)
            if kept["instead_of"] == self.cfg.gateway_src and p.GATEWAY_MIN <= kept["src"] <= p.GATEWAY_MAX:
                return int(kept["src"])
        except (OSError, ValueError, KeyError, TypeError):
            pass
        return None

    def take_number(self, src: int) -> None:
        log.info("the console gave this gateway the number %#06x (it had %#06x)", src, self.logic.gw_src)
        self.logic.set_number(src)
        self.uplink.gateway_src = src
        try:
            with open(self.number_file(), "w", encoding="utf-8") as fh:
                json.dump({"instead_of": self.cfg.gateway_src, "src": src}, fh)
        except OSError as e:
            log.warning("could not keep the number: %s", e)

    def on_frame(self, raw: bytes, snr: float, rssi: float) -> None:
        frame, upload = self.logic.on_frame(raw, self.clock())
        if frame is None:
            return
        self.check_clock(frame)
        if self.cfg.log_frames:
            log.info(json.dumps({"type": frame.type_name, "src": frame.src, "seq": frame.seq,
                                 "hops": frame.hops, "snr": snr, "rssi": rssi,
                                 "carried": [e.src for e in frame.entries]}))
        urgent = frame.type in (p.SOS, p.CANCEL)
        if upload:
            if frame.ttl > p.TTL_USUAL:
                raw = p.with_ttl(raw, p.TTL_USUAL)
            for r in p.as_relay(frame) if frame.type == p.PACK else [raw]:
                self.uplink.enqueue(r, snr, rssi, self.wall() + self.clock_shift, urgent)
            if urgent:
                self.flush_now.set()

    # ---------------------------------------------------------------- TX out
    def queue_tx(self, frame: bytes, front: bool = False) -> None:
        if front:
            # The backend allows 4 repeats: too few for a boat with a low antenna, six boats away from land.
            to = int.from_bytes(frame[14:16], "little")
            frame = p.with_ttl(frame, max(p.TTL_USUAL, self.logic.sos_ttl.get(to, 0)))
            now, wait = self.clock(), ANSWER_TURN_S * self.logic.turn
            if wait:
                self.answers_soon.append((now + wait, frame))
            else:
                self.tx_queue.insert(0, frame)
            self.answers_soon.append((now + wait + ANSWER_AGAIN_S + ANSWER_AGAIN_TURN_S * self.logic.turn, frame))
            self.answers_soon.sort(key=lambda a: a[0])
            self.answers_again.append(frame)
        else:
            self.tx_queue.append(frame)

    def pump_tx(self) -> None:
        now = self.clock()
        if not self.tx_queue or now < self.next_tx_at or not (self.transport and self.downlink_addr):
            return
        frame = self.tx_queue.pop(0)
        if frame[2] in (p.BEACON, p.HAVE) and not self.in_turn(frame):
            return                                   # waited too long for the forwarder: it would run into boats' slots
        self.transport.sendto(semtech.pull_resp(frame, self.cfg.freq_mhz, self.cfg.datr,
                                                self.cfg.codr, self.cfg.tx_power), self.downlink_addr)
        self.tx_sent += 1
        # one frame on air at a time, plus a small gap
        self.next_tx_at = now + p.airtime_ms(len(frame)) / 1000 + 0.15

    def in_turn(self, frame: bytes) -> bool:
        """Is it still this beacon's or map's own moment? Its time says which block it was made in: boats set their clocks by it."""
        utc = self.wall() + self.clock_shift
        at, turn = utc % p.BLOCK_S, self.logic.turn
        if int.from_bytes(frame[8:12], "little") // p.BLOCK_S != utc // p.BLOCK_S:
            return False
        if turn == 0:
            return at <= p.LAND_WINDOW_S
        return p.beacon_at_s(turn) - 0.05 <= at and at + p.airtime_ms(len(frame)) / 1000 <= p.turn_end_s(turn)

    def tick(self) -> None:
        if self.uplink.assigned not in (None, self.logic.gw_src):
            self.take_number(self.uplink.assigned)
        now, utc = self.clock(), self.wall() + self.clock_shift
        self.logic.offline = self.uplink.offline()
        # A turn at the end of the block is short: no beacon is made that would then come too late to be sent.
        ready = self.logic.turn == 0 or (not self.tx_queue and now >= self.next_tx_at)
        if ready and self.logic.beacon_due(utc):
            self.queue_tx(self.logic.make_beacon(now, utc))
            # no boat sends a location now, so an answer that drowned the first time gets through
            again = self.answers_again[-1:]
            self.answers_again.clear()
            if self.logic.turn == 0 or not again:    # a turn at the end of the block has no room for both
                self.queue_tx(self.logic.make_have(utc))
            for frame in again:
                self.queue_tx(frame)
        while self.answers_soon and now >= self.answers_soon[0][0]:
            self.tx_queue.insert(0, self.answers_soon.pop(0)[1])   # boats that have it already don't repeat it again
        self.pump_tx()

    def check_clock(self, frame: p.Frame) -> None:
        """The boats' slots hang on GPS time, land's window on this computer's clock. Without internet or a battery
        for the clock, a Pi can start with a wrong time: then go by what the boats' frames say."""
        if frame.type not in (p.POS, p.RELAY, p.PACK) or frame.hops or not frame.ts:
            return
        began = self.wall() - p.airtime_ms(len(frame.raw)) / 1000
        code = p.cycle_code(frame.flags)
        if code:
            # Sent in the slot that its id gives it? Then we know to some tens of ms when that was.
            at, cycle = p.home_slot_s(frame.src, code)
            start = frame.ts - frame.ts % cycle + at
            if int(start) == frame.ts:
                self._fine_diffs.append(start + SEND_DELAY_S - began)
        # else: ts has whole seconds, and a location starts at a full or half second
        self._clock_diffs.append(frame.ts + 0.4 - began)
        diffs, least = (self._fine_diffs, 0.1) if len(self._fine_diffs) >= 12 else (self._clock_diffs, 1.0)
        if len(diffs) < 12:
            return
        shift = statistics.median(diffs)
        if abs(shift - self.clock_shift) > least:
            log.warning("this computer's clock is %.2f s off the boats' GPS time: going by theirs", -shift)
            self.clock_shift = shift

    async def flush_loop(self) -> None:
        loop = asyncio.get_running_loop()
        while True:
            try:
                await asyncio.wait_for(self.flush_now.wait(), timeout=self.cfg.flush_every_s)
            except asyncio.TimeoutError:
                pass
            self.flush_now.clear()
            try:
                for frame in await loop.run_in_executor(None, self.uplink.flush):
                    self.queue_tx(frame, front=True)     # signed SOS answers jump the queue
                if self.uplink.more:
                    self.flush_now.set()
            except Exception:                            # one odd line or answer must not end all uploads
                log.exception("upload failed")
                await asyncio.sleep(1)

    async def run(self) -> None:
        loop = asyncio.get_running_loop()
        await loop.create_datagram_endpoint(lambda: GatewayProtocol(self),
                                            local_addr=(self.cfg.bind_host, self.cfg.bind_port))
        log.info("listening on %s:%d, mesh %.3f MHz %s, gateway src %#06x",
                 self.cfg.bind_host, self.cfg.bind_port, self.cfg.freq_mhz, self.cfg.datr,
                 self.logic.gw_src)
        flusher = asyncio.create_task(self.flush_loop())
        try:
            while True:
                self.tick()
                await asyncio.sleep(0.05)
        finally:
            flusher.cancel()
            if self.transport:
                self.transport.close()


def main() -> None:
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
    cfg = Config()
    if not cfg.backend_url or not cfg.token:
        log.warning("BOATNODE_BACKEND_URL / BOATNODE_GATEWAY_TOKEN not set: frames will only be spooled")
    svc = Service(cfg)
    loop = asyncio.new_event_loop()
    for sig in (signal.SIGINT, signal.SIGTERM):
        loop.add_signal_handler(sig, loop.stop)
    loop.create_task(svc.run())
    loop.run_forever()


if __name__ == "__main__":
    main()
