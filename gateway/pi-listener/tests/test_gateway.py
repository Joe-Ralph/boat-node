"""Pi listener tests. Run from gateway/pi-listener:  python3 -m unittest -v"""
from __future__ import annotations

import asyncio
import base64
import json
import os
import socket
import struct
import tempfile
import threading
import unittest
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path

from boatnode_gw import protocol as p
from boatnode_gw import semtech
from boatnode_gw.logic import GatewayLogic
from boatnode_gw.main import Config, Service
from boatnode_gw.uplink import Uplink

FIX = json.loads((Path(__file__).resolve().parents[3] / "protocol/fixtures/v3_frames.json").read_text())
F = {k: bytes.fromhex(v) for k, v in FIX["frames"].items()}


class ProtocolTests(unittest.TestCase):
    def test_decodes_firmware_pos(self):
        f = p.decode(F["pos_relay_req"])
        self.assertEqual((f.type, f.src, f.seq, f.ts), (p.POS, 101, 7, 1766220000))
        self.assertTrue(f.flags & p.FLAG_RELAY_REQ)
        self.assertEqual(f.loc.lat1e7, 95012345)
        self.assertEqual(f.loc.batt_pc, 77)

    def test_decodes_firmware_relay(self):
        f = p.decode(F["relay_two"])
        self.assertEqual(f.type, p.RELAY)
        self.assertEqual([(e.src, e.seq) for e in f.entries], [(102, 11), (103, 3)])
        self.assertEqual(f.entries[1].lat1e7, -337000000)
        self.assertEqual(f.entries[0].age_4s, 5)

    def test_decodes_sos_cancel_ack(self):
        s = p.decode(F["sos_hop1"])
        self.assertEqual((s.type, s.src, s.seq, s.hops, s.reason, s.trigger_user), (p.SOS, 101, 4, 1, 1, 555))
        c = p.decode(F["cancel"])
        self.assertEqual((c.cancel_seq, c.trigger_user), (4, 555))
        a = p.decode(F["ack"])
        self.assertEqual((a.ack_src, a.ack_seq, a.status), (101, 4, 0))

    def test_beacon_encoding_matches_firmware_byte_for_byte(self):
        b = p.encode_beacon(0xFFF0, 12, 1766220040, [(100, 41)], [(102, 11), (103, 3)])
        self.assertEqual(b, F["beacon"])
        f = p.decode(b)
        self.assertEqual(f.acks_direct, [(100, 41)])
        self.assertEqual(f.acks_relayed, [(102, 11), (103, 3)])

    def test_rejects_corruption(self):
        bad = bytearray(F["pos_relay_req"])
        bad[20] ^= 1
        with self.assertRaises(p.DecodeError):
            p.decode(bytes(bad))
        with self.assertRaises(p.DecodeError):
            p.decode(F["pos_relay_req"][:-1])

    def test_airtime_matches_plan(self):
        self.assertAlmostEqual(p.airtime_ms(30), 226, delta=2)
        self.assertAlmostEqual(p.airtime_ms(115), 615, delta=2)


class LogicTests(unittest.TestCase):
    def test_lists_direct_then_relayed_twice_each(self):
        g = GatewayLogic()
        f, up = g.on_frame(F["relay_two"], 0)
        self.assertTrue(up)
        b1 = p.decode(g.make_beacon(0, 1766220000))
        self.assertEqual(b1.acks_direct, [(100, 41)])
        self.assertEqual(sorted(b1.acks_relayed), [(102, 11), (103, 3)])
        b2 = p.decode(g.make_beacon(30, 1766220030))
        self.assertEqual(b2.acks_direct, [(100, 41)])
        b3 = p.decode(g.make_beacon(60, 1766220060))
        self.assertEqual(b3.acks_direct + b3.acks_relayed, [])

    def test_duplicate_not_uploaded_twice(self):
        g = GatewayLogic()
        self.assertTrue(g.on_frame(F["pos_relay_req"], 0)[1])
        self.assertFalse(g.on_frame(F["pos_relay_req"], 1)[1])

    def test_sos_reforwarded_at_most_every_20s(self):
        g = GatewayLogic()
        self.assertTrue(g.on_frame(F["sos"], 0)[1])
        self.assertFalse(g.on_frame(F["sos_hop1"], 5)[1])     # a repeat, too soon
        self.assertTrue(g.on_frame(F["sos_hop1"], 21)[1])     # boat still asking

    def test_ignores_other_gateways(self):
        g = GatewayLogic()
        self.assertFalse(g.on_frame(F["beacon"], 0)[1])
        self.assertFalse(g.on_frame(F["ack"], 0)[1])

    def test_beacon_caps_at_eight(self):
        g = GatewayLogic()
        for s in range(20):
            g._note(200 + s, 1, direct=True)
        b = p.decode(g.make_beacon(0, 0))
        self.assertEqual(len(b.acks_direct), 8)


class UplinkTests(unittest.TestCase):
    def test_spools_while_offline_then_sends_in_order(self):
        sent = []
        online = {"up": False}

        class Resp:
            def __init__(self, body): self.body = body
            def read(self): return self.body
            def __enter__(self): return self
            def __exit__(self, *a): return False

        def opener(req, timeout):
            if not online["up"]:
                raise OSError("no route")
            sent.extend(json.loads(req.data)["frames"])
            return Resp(json.dumps({"tx": ["abcd"]}).encode())

        with tempfile.TemporaryDirectory() as d:
            u = Uplink("https://example.invalid/mesh-ingest", "t", "gw", 0xFFF0, os.path.join(d, "s.jsonl"), opener=opener)
            u.enqueue(F["pos_relay_req"], 5.0, -80, 1.0)
            u.enqueue(F["sos"], 4.0, -90, 2.0)
            self.assertEqual(u.flush(now=0), [])
            self.assertEqual(u.pending(), 2)
            online["up"] = True
            self.assertEqual(u.flush(now=1), [])               # still backing off
            tx = u.flush(now=1000)
            self.assertEqual(tx, [bytes.fromhex("abcd")])
            self.assertEqual([f["raw"] for f in sent], [F["pos_relay_req"].hex(), F["sos"].hex()])
            self.assertEqual(u.pending(), 0)


class ConsoleStatsTests(unittest.TestCase):
    """What the listener reports for the admin console (v0.3)."""

    def test_classify_splits_ours_from_dropped(self):
        def rx(**kw):
            base = {"stat": 1, "modu": "LORA", "datr": "SF9BW125", "freq": 865.2, "rssi": -90, "lsnr": 5,
                    "data": base64.b64encode(F["pos_relay_req"]).decode()}
            base.update(kw)
            return base
        pkt = semtech.Packet(semtech.PUSH_DATA, 1, b"\0" * 8, {"rxpk": [
            rx(), rx(stat=-1), rx(freq=865.4, datr="SF7BW125", rssi=-71), rx(datr="SF12BW125"), rx(modu="FSK")]})
        good, drops = semtech.classify(pkt, 865.2, "SF9BW125")
        self.assertEqual([g[0] for g in good], [F["pos_relay_req"]])
        self.assertEqual([(d.reason, d.freq, d.datr) for d in drops], [
            ("crc_failed", 865.2, "SF9BW125"), ("wrong_freq", 865.4, "SF7BW125"),
            ("wrong_datr", 865.2, "SF12BW125"), ("not_lora", 865.2, "SF9BW125")])

    def test_stats_count_drops_and_bad_frames(self):
        with tempfile.TemporaryDirectory() as d:
            svc = Service(Config({"BOATNODE_SPOOL": os.path.join(d, "s.jsonl")}), wall=lambda: 1000.0)
            for _ in range(3):
                svc.note_drop(semtech.Drop("wrong_freq", 865.4, "SF7BW125", -2.0, -71.0))
            svc.on_frame(b"\xba\x02junk-from-v2-firmware", 1.0, -100.0)
            st = svc.stats()
        self.assertEqual(st["drops"], [{"reason": "wrong_freq", "freq": 865.4, "datr": "SF7BW125",
                                        "count": 3, "last_at": 1000, "snr": -2.0, "rssi": -71.0}])
        self.assertEqual(st["rx_bad"], 1)
        self.assertEqual(st["rx_bad_reasons"], {"not a v3 BoatNode frame": 1})
        self.assertEqual(st["config"]["datr"], "SF9BW125")
        self.assertEqual(st["version"], "0.3.0")

    def test_heartbeat_when_idle_and_stats_in_every_post(self):
        posts = []

        class Resp:
            def read(self): return b'{"tx": []}'
            def __enter__(self): return self
            def __exit__(self, *a): return False

        def opener(req, timeout):
            posts.append(json.loads(req.data))
            return Resp()

        with tempfile.TemporaryDirectory() as d:
            u = Uplink("https://example.invalid/", "t", "gw", 0xFFF0, os.path.join(d, "s.jsonl"),
                       opener=opener, stats=lambda: {"version": "0.3.0"}, heartbeat_s=60)
            u.flush(now=1000)                                   # idle: first heartbeat
            u.flush(now=1030)                                   # too soon for another
            u.enqueue(F["pos_relay_req"], 5.0, -80, 1.0)
            u.flush(now=1031)                                   # a real batch
            u.flush(now=1100)                                   # idle again, 69 s later
        self.assertEqual([len(p["frames"]) for p in posts], [0, 1, 0])
        self.assertEqual(posts[1]["stats"]["version"], "0.3.0")
        self.assertEqual(posts[1]["stats"]["spool_pending"], 1)
        self.assertEqual(posts[2]["stats"]["spool_pending"], 0)

    def test_upload_errors_are_reported(self):
        def opener(req, timeout):
            raise OSError("network is unreachable")
        with tempfile.TemporaryDirectory() as d:
            u = Uplink("https://example.invalid/", "t", "gw", 0xFFF0, os.path.join(d, "s.jsonl"),
                       opener=opener, stats=lambda: {})
            u.flush(now=1000)
            st = u._stats()
        self.assertEqual((st["uplink_failures"], st["uplink_failures_total"]), (1, 1))
        self.assertIn("network is unreachable", st["last_error"])


class _Backend(BaseHTTPRequestHandler):
    frames: list = []
    tokens: list = []
    stats: list = []

    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers["content-length"])))
        _Backend.tokens.append(self.headers.get("x-gateway-token"))
        if body.get("stats"):
            _Backend.stats.append(body["stats"])
        _Backend.frames.extend(body["frames"])
        tx = [F["ack"].hex()] if any(bytes.fromhex(f["raw"])[2] == p.SOS for f in body["frames"]) else []
        out = json.dumps({"results": [], "tx": tx}).encode()
        self.send_response(200)
        self.send_header("content-type", "application/json")
        self.send_header("content-length", str(len(out)))
        self.end_headers()
        self.wfile.write(out)

    def log_message(self, *a):
        pass


class EndToEndTests(unittest.TestCase):
    """Fake packet forwarder <-UDP-> Service <-HTTP-> fake backend."""

    def test_forwarder_to_backend_and_back(self):
        http = HTTPServer(("127.0.0.1", 0), _Backend)
        threading.Thread(target=http.serve_forever, daemon=True).start()
        _Backend.frames, _Backend.tokens, _Backend.stats = [], [], []
        with tempfile.TemporaryDirectory() as d:
            env = {"BOATNODE_UDP_PORT": "0", "BOATNODE_BACKEND_URL": f"http://127.0.0.1:{http.server_port}/",
                   "BOATNODE_GATEWAY_TOKEN": "secret-token", "BOATNODE_SPOOL": os.path.join(d, "spool.jsonl"),
                   "BOATNODE_FLUSH_EVERY_S": "0.2", "BOATNODE_LOG_FRAMES": "0"}
            received = asyncio.run(self._run(Config(env)))
        http.shutdown()
        http.server_close()

        raws = [bytes.fromhex(f["raw"]) for f in _Backend.frames]
        self.assertIn(F["relay_two"], raws)
        self.assertIn(F["sos"], raws)
        self.assertEqual(set(_Backend.tokens), {"secret-token"})
        frames = [p.decode(base64.b64decode(json.loads(r[4:])["txpk"]["data"])) for r in received if r[3] == semtech.PULL_RESP]
        types = [f.type for f in frames]
        self.assertIn(p.ACK, types)                      # signed SOS answer went out
        beacons = [f for f in frames if f.type == p.BEACON]
        self.assertTrue(any((100, 41) in b.acks_direct for b in beacons))
        txpk = json.loads(next(r for r in received if r[3] == semtech.PULL_RESP)[4:])["txpk"]
        self.assertEqual((txpk["freq"], txpk["datr"], txpk["ipol"], txpk["imme"]), (865.2, "SF9BW125", False, True))
        # the console hears about the two packets the listener dropped
        drops = {(d["reason"], d["freq"]) for d in _Backend.stats[-1]["drops"]}
        self.assertEqual(drops, {("crc_failed", 865.2), ("wrong_freq", 865.0625)})

    async def _run(self, cfg):
        svc = Service(cfg)
        task = asyncio.create_task(svc.run())
        await asyncio.sleep(0.1)
        port = svc.transport.get_extra_info("sockname")[1]
        fwd = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        fwd.setblocking(False)
        eui = bytes.fromhex("0016c001f1d2c841")
        fwd.sendto(bytes([2, 0, 1, semtech.PULL_DATA]) + eui, ("127.0.0.1", port))

        def rxpk(raw, snr=6.5):
            return {"stat": 1, "modu": "LORA", "datr": "SF9BW125", "freq": 865.2, "codr": "4/5",
                    "rssi": -70, "lsnr": snr, "size": len(raw), "data": base64.b64encode(raw).decode()}

        push = {"rxpk": [rxpk(F["relay_two"]), rxpk(F["sos"]),
                         dict(rxpk(F["pos_relay_req"]), stat=-1),          # CRC-bad: ignored
                         dict(rxpk(F["pos_relay_req"]), freq=865.0625)]}   # other channel: ignored
        fwd.sendto(bytes([2, 0, 2, semtech.PUSH_DATA]) + eui + json.dumps(push).encode(), ("127.0.0.1", port))

        received = []
        loop = asyncio.get_running_loop()
        end = loop.time() + 2.0
        while loop.time() < end:
            try:
                received.append(fwd.recv(4096))
            except BlockingIOError:
                await asyncio.sleep(0.02)
        # force a beacon after the frames were heard, then collect it
        svc.logic.next_beacon_at = 0
        await asyncio.sleep(1.0)
        while True:
            try:
                received.append(fwd.recv(4096))
            except BlockingIOError:
                break
        task.cancel()
        try:
            await task
        except asyncio.CancelledError:
            pass
        fwd.close()
        idents = [r[3] for r in received]
        self.assertIn(semtech.PULL_ACK, idents)
        self.assertIn(semtech.PUSH_ACK, idents)
        return received


if __name__ == "__main__":
    unittest.main()
