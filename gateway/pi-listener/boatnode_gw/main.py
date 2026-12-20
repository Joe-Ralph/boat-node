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
import time

from . import protocol as p
from . import semtech
from .logic import GatewayLogic
from .uplink import Uplink

log = logging.getLogger("boatnode_gw")
VERSION = "0.3.0"
DROPS_KEPT = 24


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
        self.tx_power = int(env.get("BOATNODE_TX_POWER_DBM", "14"))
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
        self.logic = GatewayLogic(cfg.gateway_src)
        self.uplink = uplink or Uplink(cfg.backend_url, cfg.token, cfg.gateway_id, cfg.gateway_src, cfg.spool)
        self.uplink.stats = self.stats
        self.clock, self.wall = clock, wall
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
                       "tx_power_dbm": self.cfg.tx_power, "gateway_src": self.cfg.gateway_src},
        }

    def on_frame(self, raw: bytes, snr: float, rssi: float) -> None:
        frame, upload = self.logic.on_frame(raw, self.clock())
        if frame is None:
            return
        if self.cfg.log_frames:
            log.info(json.dumps({"type": frame.type_name, "src": frame.src, "seq": frame.seq,
                                 "hops": frame.hops, "snr": snr, "rssi": rssi,
                                 "carried": [e.src for e in frame.entries]}))
        if upload:
            self.uplink.enqueue(raw, snr, rssi, self.wall())
            if frame.type in (p.SOS, p.CANCEL):
                self.flush_now.set()

    # ---------------------------------------------------------------- TX out
    def queue_tx(self, frame: bytes, front: bool = False) -> None:
        if front:
            self.tx_queue.insert(0, frame)
        else:
            self.tx_queue.append(frame)

    def pump_tx(self) -> None:
        now = self.clock()
        if not self.tx_queue or now < self.next_tx_at or not (self.transport and self.downlink_addr):
            return
        frame = self.tx_queue.pop(0)
        self.transport.sendto(semtech.pull_resp(frame, self.cfg.freq_mhz, self.cfg.datr,
                                                self.cfg.codr, self.cfg.tx_power), self.downlink_addr)
        self.tx_sent += 1
        # one frame on air at a time, plus a small gap
        self.next_tx_at = now + p.airtime_ms(len(frame)) / 1000 + 0.15

    def tick(self) -> None:
        now = self.clock()
        if self.logic.beacon_due(now):
            self.queue_tx(self.logic.make_beacon(now, int(self.wall())))
        self.pump_tx()

    async def flush_loop(self) -> None:
        loop = asyncio.get_running_loop()
        while True:
            try:
                await asyncio.wait_for(self.flush_now.wait(), timeout=self.cfg.flush_every_s)
            except asyncio.TimeoutError:
                pass
            self.flush_now.clear()
            for frame in await loop.run_in_executor(None, self.uplink.flush):
                self.queue_tx(frame, front=True)     # signed SOS answers jump the queue

    async def run(self) -> None:
        loop = asyncio.get_running_loop()
        await loop.create_datagram_endpoint(lambda: GatewayProtocol(self),
                                            local_addr=(self.cfg.bind_host, self.cfg.bind_port))
        log.info("listening on %s:%d, mesh %.3f MHz %s, gateway src %#06x",
                 self.cfg.bind_host, self.cfg.bind_port, self.cfg.freq_mhz, self.cfg.datr,
                 self.cfg.gateway_src)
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
