"""Pi listener tests. Run from gateway/pi-listener:  python3 -m unittest -v"""
from __future__ import annotations

import asyncio
import base64
import io
import json
import os
import shutil
import socket
import struct
import tempfile
import threading
import unittest
import urllib.error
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

    def test_pack_becomes_a_relay_frame(self):
        f = p.decode(F["pack_two"])
        self.assertEqual((f.type, [(e.src, e.seq, e.age_4s, e.batt_pc) for e in f.entries]), (p.PACK, [(102, f.seq - 1, 4, 5), (103, f.seq, 0, 0xFF)]))
        self.assertAlmostEqual(f.entries[0].lat1e7, 95100000, delta=800)
        self.assertAlmostEqual(f.entries[1].lon1e7, 792300000, delta=800)
        (raw,) = p.as_relay(f)
        r = p.decode(raw)
        self.assertEqual((r.type, r.src, r.seq, r.ts, r.flags, r.loc, r.entries), (p.RELAY, f.src, f.seq, f.ts, f.flags, f.loc, f.entries))

    def test_seven_entries_become_two_relay_frames(self):
        body = F["pack_two"][:-2]
        seven = body[:27] + body[27:33] * 7
        f = p.decode(seven + struct.pack("<H", p.crc16_ccitt(seven)))
        self.assertEqual([len(p.decode(r).entries) for r in p.as_relay(f)], [6, 1])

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

    def test_have_encoding_matches_firmware_byte_for_byte(self):
        self.assertEqual(p.encode_have(0xFFF0, 1766220030 // 30, 1766220060, {12, 240}, 1 << p.CYCLE_SHIFT), F["have"])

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
    def test_lists_direct_then_relayed(self):
        g = GatewayLogic()
        f, up = g.on_frame(F["relay_two"], 0)
        self.assertTrue(up)
        b1 = p.decode(g.make_beacon(0, 1766220000.35))
        self.assertEqual(b1.acks_direct, [(100, 41)])
        self.assertEqual(sorted(b1.acks_relayed), [(102, 11), (103, 3)])
        b2 = p.decode(g.make_beacon(30, 1766220030.3))
        self.assertEqual(b2.acks_direct, [(100, 41)])          # heard directly: listed again in its turn
        self.assertEqual(b2.acks_relayed, [])                  # nothing new
        self.assertEqual(p.decode(g.make_beacon(400, 1766220400.3)).acks_direct, [])   # not heard for 5 min

    def test_lists_boats_in_turn(self):
        g = GatewayLogic()
        for s in range(20):
            g._note(200 + s, 1, True, 0)
        seen = [src for k in range(3) for src, _ in p.decode(g.make_beacon(30 * k, 30 * k + 0.3)).acks_direct]
        self.assertEqual(len(seen), 24)
        self.assertEqual(set(seen[:20]), set(range(200, 220)))  # everyone once before anyone twice

    def test_beacon_only_in_lands_window(self):
        g = GatewayLogic()
        self.assertFalse(g.beacon_due(1766220000.1))
        self.assertTrue(g.beacon_due(1766220000.35))
        g.make_beacon(0, 1766220000.3)
        self.assertFalse(g.beacon_due(1766220000.4))
        self.assertFalse(g.beacon_due(1766220031.5))
        self.assertTrue(g.beacon_due(1766220060.9))

    def test_each_pi_sends_in_its_own_turn(self):
        t0 = 1766220000
        for src, first, last in ((0xFFF0, 0.3, 1.45), (0xFFF1, 29.1, 29.55), (0xFFF2, 28.1, 28.55), (0xFFF3, 27.1, 27.55),
                                 (0xFFF4, 0.3, 1.45), (0xFFFE, 28.1, 28.55)):
            g = GatewayLogic(src)
            due = [x / 100 for x in range(3000) if g.beacon_due(t0 + x / 100)]
            self.assertAlmostEqual(due[0], first, delta=0.02)
            self.assertLess(due[-1], last + 0.06)
            g.make_beacon(0, t0 + first)
            self.assertFalse(g.beacon_due(t0 + last))
            self.assertTrue(g.beacon_due(t0 + 30 + first + 0.01))

    def test_turns_match_the_firmware(self):
        import re
        text = (Path(__file__).resolve().parents[3] / "firmware/src/mesh/constants.h").read_text()
        const = {k: int(v) for k, v in re.findall(r"constexpr \w+\s+(\w+)\s*= (\d+);", text)}
        self.assertEqual((p.LAND_TURNS, p.LAND_TURN_S * 1000, p.TURN_BEACON_AT_S * 1000, p.BEACON_AT_S * 1000),
                         (const["LAND_TURNS"], const["LAND_TURN_MS"], const["TURN_BEACON_AT_MS"], const["BEACON_AT_MS"]))

    def test_at_the_end_of_a_block_its_map_covers_that_block(self):
        g = GatewayLogic(0xFFF1)
        g.cycle = 2
        block = 1766220060 // 30 & 0xFFFF
        g._note(12, block, True, 0)
        g._note(13, block - 1, True, 0)
        g._note(14, block - 2, True, 0)
        f = p.decode(g.make_have(1766220060 + 29.1))
        self.assertEqual(f.seq, block)
        self.assertEqual([i for i in range(p.HAVE_BITS) if f.have[i // 8] >> (i % 8) & 1], [12, 13])

    def test_says_whose_locations_of_the_last_cycle_it_has(self):
        g = GatewayLogic()
        g.cycle = 2                                            # 60 s, two blocks
        block = 1766220030 // 30 & 0xFFFF
        g._note(12, block, True, 0)
        g._note(240, block, False, 0)                          # 240 % 232 = 8
        g._note(13, block - 1, True, 0)
        g._note(14, block - 2, True, 0)                        # from the cycle before: a new one is due
        g._note(15, 7, True, 0)                                # older firmware
        f = p.decode(g.make_have(1766220060.6))
        self.assertEqual((f.type, f.seq), (p.HAVE, block))
        self.assertEqual([i for i in range(p.HAVE_BITS) if f.have[i // 8] >> (i % 8) & 1], [8, 12, 13])

    def test_boats_that_share_a_bit_must_both_have_come(self):
        g = GatewayLogic()
        g.cycle = 2                                            # 60 s, two blocks
        block = 1766220030 // 30 & 0xFFFF
        g._note(12, block, True, 0)
        g._note(12 + p.HAVE_BITS, block - 2, True, 0)          # the same bit, sends every second block, and this one is missing
        g._note(13, block, True, 0)
        bits = lambda: [i for i in range(p.HAVE_BITS) if p.decode(g.make_have(1766220060.6)).have[i // 8] >> (i % 8) & 1]
        self.assertEqual(bits(), [13])
        g._note(12 + p.HAVE_BITS, block, False, 0)
        self.assertEqual(bits(), [12, 13])

    def test_after_a_restart_land_goes_by_the_boats_cycle(self):
        g = GatewayLogic()
        self.assertEqual(p.decode(g.make_beacon(0, 0.3)).flags, 0)      # nobody heard: names none
        raw = bytearray(F["pos_relay_req"])
        raw[3] |= 3 << p.CYCLE_SHIFT
        raw[-2:] = struct.pack("<H", p.crc16_ccitt(bytes(raw[:-2])))
        g.on_frame(bytes(raw), 1)
        self.assertEqual(p.decode(g.make_beacon(30, 30.3)).flags >> p.CYCLE_SHIFT, 3)
        g._note(101, 9, True, 400)
        self.assertEqual(p.decode(g.make_beacon(420, 420.3)).flags >> p.CYCLE_SHIFT, 1)

    def test_cycle_follows_the_number_of_boats(self):
        g = GatewayLogic()
        code = lambda now: p.decode(g.make_beacon(now, now + 0.3)).flags >> p.CYCLE_SHIFT
        for s in range(108):
            g._note(200 + s, 1, False, 0)
        self.assertEqual(code(0), 2)                           # 60 s
        g._note(500, 1, False, 0)
        self.assertEqual(code(30), 3)                          # 90 s
        for s in range(103):
            g._note(200 + s, 2, False, 500)
        self.assertEqual(code(700), 3)                         # 103 left: still close to the edge
        for s in range(90):
            g._note(200 + s, 3, False, 1000)
        self.assertEqual(code(1200), 2)
        for s in range(20):
            g._note(200 + s, 4, False, 2000)
        self.assertEqual(code(2010), 1)                        # 30 s

    def test_other_pis_turns_leave_room_for_fewer_boats(self):
        most = lambda k, code: max(n for n in range(400) if p.cycle_for(n, 1, k) <= code)
        self.assertEqual([most(k, 1) for k in range(4)], [54, 52, 48, 44])     # with no room left some boats could never get through
        self.assertEqual([most(k, 4) for k in range(4)], [216, 216, 208, 200])
        g = GatewayLogic(0xFFF0)
        for s in range(52):
            g._note(s + 1, 1, True, 0)
        g.make_beacon(0, 0.3)
        self.assertEqual(g.cycle, 1)
        for turn in (1, 2, 3):
            g.on_frame(p.encode_beacon(0xFFF4 + turn, 1, 29, [], []), 10)          # the numbers of Pis farther up the coast
        g.make_beacon(30, 30.3)
        self.assertEqual(g.cycle, 2)

    def test_duplicate_not_uploaded_twice(self):
        g = GatewayLogic()
        self.assertTrue(g.on_frame(F["pos_relay_req"], 0)[1])
        self.assertFalse(g.on_frame(F["pos_relay_req"], 1)[1])

    def test_sos_reforwarded_at_most_every_8s(self):
        g = GatewayLogic()
        self.assertTrue(g.on_frame(F["sos"], 0)[1])
        self.assertFalse(g.on_frame(F["sos_hop1"], 5)[1])     # a repeat, too soon
        self.assertFalse(g.on_frame(F["sos_hop1"], 9)[1])    # the very same call: it has its answer
        self.assertTrue(g.on_frame(F["sos_hop1"], 31)[1])
        again = bytearray(F["sos_hop1"])                     # a new call: another time in it
        again[8] ^= 1
        again[-2:] = p.crc16_ccitt(bytes(again[:-2])).to_bytes(2, "little")
        self.assertTrue(g.on_frame(bytes(again), 40)[1])

    def test_ignores_other_gateways(self):
        g = GatewayLogic()
        self.assertFalse(g.on_frame(F["beacon"], 0)[1])
        self.assertFalse(g.on_frame(F["ack"], 0)[1])

    def test_beacon_caps_at_eight(self):
        g = GatewayLogic()
        for s in range(20):
            g._note(200 + s, 1, True, 0)
        b = p.decode(g.make_beacon(0, 0.3))
        self.assertEqual(len(b.acks_direct), 8)


class ClockTests(unittest.TestCase):
    """The Pi's own clock can be wrong after a start without internet; the boats' GPS time isn't."""

    t = 0.0

    def service(self, wrong_by):
        svc = Service(Config({"BOATNODE_LOG_FRAMES": "0"}), clock=lambda: self.t, wall=lambda: self.t + wrong_by)
        return svc

    def hear(self, svc, n):
        import dataclasses
        base = p.decode(F["pos_relay_req"])
        for k in range(n):
            sent = 1766220000 + 60 * k + (k % 7) * 0.5         # slots start at full and half seconds
            self.t = sent + p.airtime_ms(p.POS_LEN) / 1000
            svc.check_clock(dataclasses.replace(base, ts=int(sent), hops=0))

    def test_right_clock_is_left_alone(self):
        svc = self.service(0.2)
        self.hear(svc, 40)
        self.assertEqual(svc.clock_shift, 0.0)

    def test_wrong_clock_follows_the_boats(self):
        svc = self.service(-3600)
        self.hear(svc, 40)
        self.assertAlmostEqual(svc.clock_shift, 3600, delta=0.5)

    def test_small_error_is_found_from_boats_in_their_own_slots(self):
        import dataclasses
        base = p.decode(F["pos_relay_req"])
        for wrong_by in (0.4, -0.7, 0.0):
            svc = self.service(wrong_by)
            for k in range(30):
                src = 12 + 7 * k
                at, cycle = p.home_slot_s(src, 2)
                began = 1766220000 + 60 * k + at + 0.1 + (k % 5) * 0.02
                self.t = began + p.airtime_ms(p.POS_LEN) / 1000
                svc.check_clock(dataclasses.replace(base, src=src, flags=2 << p.CYCLE_SHIFT, ts=int(began), hops=0))
            self.assertAlmostEqual(svc.clock_shift, -wrong_by, delta=0.1)


class AnswerTests(unittest.TestCase):
    def test_answer_goes_out_again_after_the_repeats_and_in_the_next_window(self):
        t = [1766220003.0]
        svc = Service(Config({"BOATNODE_LOG_FRAMES": "0"}), clock=lambda: t[0], wall=lambda: t[0])
        sent = []

        class Wire:
            def sendto(self, data, addr):
                sent.append((round(t[0] - 1766220000, 1), p.decode(base64.b64decode(json.loads(data[4:])["txpk"]["data"])).type))
        svc.transport, svc.downlink_addr = Wire(), ("127.0.0.1", 1)
        svc.queue_tx(F["ack"], front=True)
        while t[0] < 1766220092:
            svc.tick()
            t[0] += 0.05
        self.assertEqual([round(x) for x, ty in sent if ty == p.ACK], [3, 8, 31])
        self.assertEqual([ty for x, ty in sent if 30 <= x < 31.5], [p.BEACON, p.HAVE, p.ACK])

    def sends(self, src, until, answer_at=3.0, step=0.01, answers=(F["ack"],), full=False):
        """What a Pi with this address sends, as (start, end, type), when an answer comes from the backend."""
        t = [1766220000.0]
        svc = Service(Config({"BOATNODE_LOG_FRAMES": "0", "BOATNODE_GATEWAY_SRC": hex(src)}), clock=lambda: t[0], wall=lambda: t[0])
        sent, given = [], []

        class Wire:
            def sendto(self, data, addr):
                raw = base64.b64decode(json.loads(data[4:])["txpk"]["data"])
                at = t[0] - 1766220000
                sent.append((at, at + p.airtime_ms(len(raw)) / 1000, raw if full else p.decode(raw).type))
        svc.transport, svc.downlink_addr = Wire(), ("127.0.0.1", 1)
        svc.on_frame(F["pos_relay_req"], 5.0, -80)
        while t[0] - 1766220000 < until:
            if not given and t[0] - 1766220000 >= answer_at:
                given += [svc.queue_tx(a, front=True) for a in answers]
            svc.tick()
            t[0] += step
        return sent

    def test_pis_that_get_one_answer_do_not_send_over_each_other(self):
        sent = {turn: self.sends(0xFFF0 + turn, 62) for turn in range(p.LAND_TURNS)}
        for turn, s in sent.items():
            self.assertEqual(sum(ty == p.ACK for *_, ty in s), 3, turn)       # at once, after the repeats, in its next turn
            self.assertEqual(sum(ty == p.BEACON for *_, ty in s), 3 if turn == 0 else 2)
        flat = sorted((a, b, turn) for turn, s in sent.items() for a, b, _ in s)
        for (_, end, x), (start, _, y) in zip(flat, flat[1:]):
            self.assertLessEqual(end, start + 0.02, (x, y, start))

    def test_an_answer_in_the_way_costs_the_beacon_not_the_boats_slots(self):
        for turn in range(1, p.LAND_TURNS):
            begin = 30 - turn
            for late in (-0.3, 0.0, 0.05, 0.3, 0.6):
                for start, end, ty in self.sends(0xFFF0 + turn, 32, answer_at=begin + late):
                    if ty in (p.BEACON, p.HAVE):
                        self.assertGreaterEqual(start, begin)
                        self.assertLessEqual(end, begin + 1.01)

    def test_several_answers_at_once_from_two_pis(self):
        """A boat that hears both must get every answer clean at least once, whichever Pi hears from the backend first."""
        acks = []
        for src in range(101, 104):
            b = bytearray(F["ack"])
            b[14:16] = src.to_bytes(2, "little")
            b[-2:] = p.crc16_ccitt(bytes(b[:-2])).to_bytes(2, "little")
            acks.append(bytes(b))
        for other in (1, 2, 3):
            for late in range(-5, 6):
                air = []
                for turn, at in ((0, 3.0), (other, 3.0 + late / 10)):
                    air += [x for x in self.sends(0xFFF0 + turn, 13, at, answers=acks, full=True) if x[2][2] == p.ACK]
                clean = {f[14:16] for i, (a, b, f) in enumerate(air)
                         if all(b <= c or a >= d for j, (c, d, _) in enumerate(air) if j != i)}
                self.assertEqual(len(clean), 3, (other, late))

    def test_a_beacon_that_waited_for_the_forwarder_is_dropped(self):
        for src in (0xFFF0, 0xFFF1, 0xFFF3):
            t = [1766220000.0]
            svc = Service(Config({"BOATNODE_LOG_FRAMES": "0", "BOATNODE_GATEWAY_SRC": hex(src)}), clock=lambda: t[0], wall=lambda: t[0])
            sent = []

            class Wire:
                def sendto(self, data, addr):
                    f = p.decode(base64.b64decode(json.loads(data[4:])["txpk"]["data"]))
                    sent.append((t[0] - 1766220000, f.ts - 1766220000))
            svc.transport = Wire()
            while t[0] < 1766220000 + 640:
                if t[0] >= 1766220000 + 605:
                    svc.downlink_addr = ("127.0.0.1", 1)
                svc.tick()
                t[0] += 0.05
            self.assertTrue(sent)
            for at, ts in sent:
                self.assertLess(abs(at - ts), 1.5, hex(src))

    def test_a_call_from_far_out_gets_its_answer_back_and_into_the_backend(self):
        up, sent = [], []
        svc = Service(Config({"BOATNODE_LOG_FRAMES": "0"}), clock=lambda: 0.0, wall=lambda: 1766220011.0)
        svc.uplink.enqueue = lambda raw, *a: up.append(p.decode(raw))
        sos = p.with_ttl(F["sos_hop1"], p.TTL_MAX)
        svc.on_frame(sos, 5.0, -80)
        self.assertEqual((up[0].type, up[0].ttl), (p.SOS, p.TTL_USUAL))       # all the backend accepts
        self.assertEqual(up[0].raw[14:-2], sos[14:-2])
        ack = bytearray(F["ack"])
        ack[14:16] = sos[4:6]
        ack[-2:] = p.crc16_ccitt(bytes(ack[:-2])).to_bytes(2, "little")
        svc.queue_tx(bytes(ack), front=True)
        self.assertEqual(p.decode(svc.tx_queue[0]).ttl, p.TTL_MAX)
        svc.queue_tx(F["ack"], front=True)
        self.assertEqual(p.decode(svc.tx_queue[0]).ttl, p.TTL_MAX if F["ack"][14:16] == sos[4:6] else p.TTL_USUAL)

    def test_answer_may_be_repeated_all_the_way_out(self):
        f = p.decode(p.with_ttl(F["ack"], p.TTL_MAX))
        self.assertEqual((f.type, f.hops, f.ttl), (p.ACK, 0, p.TTL_MAX))
        self.assertEqual(f.raw[14:-2], F["ack"][14:-2])       # signature and all


class UploadTests(unittest.TestCase):
    def test_backend_gets_pack_frames_as_relay(self):
        sent = []
        svc = Service(Config({"BOATNODE_LOG_FRAMES": "0"}), clock=lambda: 0.0, wall=lambda: 1766220011.0)
        svc.uplink.enqueue = lambda raw, *a: sent.append(p.decode(raw).type)
        svc.on_frame(F["pack_two"], 5.0, -80)
        self.assertEqual(sent, [p.RELAY])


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


class OfflineTests(unittest.TestCase):
    """Boats tell their crew that land has their position. A Pi without internet has it for itself only."""
    def service(self, answers):
        def post(req, timeout=None):
            if not answers["up"]:
                raise urllib.error.URLError("no route")
            return io.BytesIO(b'{"results":[],"tx":[]}')
        self.now = 1766220060.6
        tmp = tempfile.mkdtemp()
        cfg = Config({"BOATNODE_BACKEND_URL": "http://b.invalid", "BOATNODE_SPOOL": tmp + "/spool"})
        svc = Service(cfg, uplink=Uplink(cfg.backend_url, "t", "g", cfg.gateway_src, cfg.spool, opener=post),
                      clock=lambda: self.now, wall=lambda: self.now)
        svc.on_frame(F["pos_relay_req"], 5.0, -80.0)
        return svc

    def beacons(self, svc):
        """The next block's beacon and map: does either say that this Pi is on its own?"""
        svc.tx_queue.clear()
        self.now += 28
        svc.uplink.flush(self.now)
        self.now += 2
        svc.tick()
        frames = [p.decode(f) for f in svc.tx_queue]
        self.assertEqual([f.type for f in frames], [p.BEACON, p.HAVE])
        self.assertEqual({p.cycle_code(f.flags) for f in frames}, {svc.logic.cycle})     # the cycle is still in there
        said = {bool(f.flags & p.FLAG_LAND_OFFLINE) for f in frames}
        self.assertEqual(len(said), 1)
        return said.pop()

    def test_says_so_until_the_first_upload(self):
        up = {"up": False}
        svc = self.service(up)
        svc.uplink.flush(self.now)
        self.assertTrue(self.beacons(svc))
        up["up"] = True
        svc.uplink.flush(self.now + 60)
        self.assertFalse(self.beacons(svc))

    def test_says_so_without_internet_and_takes_it_back(self):
        up = {"up": True}
        svc = self.service(up)
        svc.uplink.flush(self.now)
        self.assertFalse(self.beacons(svc))
        up["up"] = False
        said = []
        for _ in range(8):
            svc.on_frame(F["pos_relay_req"], 5.0, -80.0)
            svc.uplink.enqueue(F["pos_relay_req"], 5.0, -80.0, self.now)
            svc.uplink.flush(self.now)
            said.append(self.beacons(svc))
        self.assertEqual(said, [True] * 8)
        up["up"] = True
        svc.uplink.backoff_until = 0
        svc.uplink.flush(self.now)
        self.assertEqual(svc.uplink.pending(), 0)              # what waited has gone up
        self.assertFalse(self.beacons(svc))

    def test_a_quiet_sea_is_not_offline(self):
        svc = self.service({"up": True})
        for _ in range(1800):                                  # an hour of tries with nothing to send
            svc.uplink.flush(self.now)
            self.now += 2
        self.assertFalse(svc.uplink.offline())

    def test_while_the_backlog_goes_up_what_is_new_still_waits(self):
        up = {"up": True}
        svc = self.service(up)
        svc.uplink.flush(self.now)
        up["up"] = False
        for _ in range(120):
            svc.uplink.enqueue(F["pos_relay_req"], 5.0, -80.0, self.now)
        svc.uplink.flush(self.now)
        self.now += 300
        up["up"] = True
        svc.uplink._after_post = lambda ok, now, n=iter([True, False]), do=svc.uplink._after_post: do(next(n), now)   # cut again after one batch
        svc.uplink.flush(self.now)
        self.assertEqual(svc.uplink.pending(), 70)
        self.assertTrue(svc.uplink.offline())
class OutageTests(unittest.TestCase):
    """The way to the backend is cut for a while."""
    def setUp(self):
        self.now, self.up, self.posts = 1766220060.6, True, []
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d)
        cfg = Config({"BOATNODE_LOG_FRAMES": "0", "BOATNODE_BACKEND_URL": "http://b.invalid", "BOATNODE_SPOOL": d + "/spool"})
        self.svc = Service(cfg, uplink=Uplink(cfg.backend_url, "t", "g", cfg.gateway_src, cfg.spool, opener=self.post),
                           clock=lambda: self.now, wall=lambda: self.now)

    def post(self, req, timeout=None):
        if not self.up:
            raise OSError("no route")
        self.posts.append([f["raw"] for f in json.loads(req.data)["frames"]])
        return _Resp({"tx": ["abcd"] if any(r[4:6] == "02" for r in self.posts[-1]) else []})

    def flush(self):
        return self.svc.uplink.flush(self.now)

    def test_an_sos_goes_at_once_and_first_and_its_answer_waits_for_nothing(self):
        u, pos, sos = self.svc.uplink, F["pos_relay_req"], F["sos"]
        self.up = False
        for _ in range(200):
            u.enqueue(pos, 5.0, -80, self.now)
        for _ in range(20):                                      # ten minutes of trying
            self.flush()
            self.now += 30
        self.flush()
        self.assertLessEqual(u.backoff_until - self.now, 60)
        self.up = True
        self.now += 0.5
        self.assertEqual((self.flush(), self.posts), ([], []))   # not its turn to try yet
        self.svc.on_frame(sos, 4.0, -90.0)
        self.assertTrue(self.svc.flush_now.is_set())
        self.assertEqual(self.flush(), [bytes.fromhex("abcd")])
        self.assertEqual(self.posts, [[sos.hex()]])
        self.assertTrue(u.more)
        self.assertEqual(u.pending(), 200)
        self.assertEqual(self.flush(), [])
        self.assertEqual((u.more, u.pending(), len(self.posts)), (False, 0, 5))

    def test_while_an_sos_waits_it_tries_every_few_seconds(self):
        u = self.svc.uplink
        self.up = False
        self.svc.on_frame(F["sos"], 4.0, -90.0)
        for _ in range(30):
            self.flush()
            self.assertLessEqual(u.backoff_until - self.now, 5)
            self.now += 5
        self.svc.on_frame(F["cancel"], 4.0, -90.0)
        self.up = True
        self.flush()
        self.assertEqual(self.posts, [[F["sos"].hex(), F["cancel"].hex()]])

    def test_an_sos_that_the_backend_could_not_store_is_sent_again(self):
        u, trouble = self.svc.uplink, {"on": True}

        def post(req, timeout=None):
            self.posts.append([f["raw"] for f in json.loads(req.data)["frames"]])
            return _Resp({"results": [{"i": i, "result": "error" if trouble["on"] and r == F["sos"].hex() else "ok"}
                                      for i, r in enumerate(self.posts[-1])], "tx": []})
        u._open = post
        self.svc.on_frame(F["cancel"], 4.0, -90.0)
        self.svc.on_frame(F["sos"], 4.0, -90.0)
        u.enqueue(F["pos_relay_req"], 5.0, -80, self.now)
        self.flush()                                             # the rest goes on meanwhile
        self.assertEqual(self.posts, [[F["cancel"].hex(), F["sos"].hex()], [F["pos_relay_req"].hex()]])
        self.assertEqual(u.pending(), 1)
        self.svc.uplink.enqueue(F["cancel"], 4.0, -90, self.now, True)
        self.flush()
        self.assertEqual(self.posts[2:], [[F["sos"].hex(), F["cancel"].hex()]])
        trouble["on"] = False
        self.flush()
        self.assertEqual((u.pending(), self.posts[3:]), (0, [[F["sos"].hex()]]))
        trouble["on"] = True
        self.svc.uplink.enqueue(F["sos"], 4.0, -90, self.now, True)
        with self.assertLogs("boatnode_gw", "ERROR"):
            for _ in range(100):
                self.flush()
        self.assertEqual(u.pending(), 0)                         # not for ever

    def test_a_clock_set_back_does_not_stop_the_uploads(self):
        u = self.svc.uplink
        u.backoff_until = self.now + 86400
        self.flush()
        self.assertEqual(len(self.posts), 1)

    def test_a_call_is_stamped_with_the_boats_time(self):
        self.svc.clock_shift = 7200.0                            # the Pi started without the time
        self.svc.on_frame(F["sos"], 4.0, -90.0)
        with open(self.svc.uplink.urgent_path, encoding="utf-8") as fh:
            self.assertEqual(json.loads(fh.read())["rx_at"], self.now + 7200)


class SpoolTests(unittest.TestCase):
    def test_half_a_line_does_not_hold_up_what_comes_after(self):
        posts = []

        def opener(req, timeout):
            posts.append([f["raw"] for f in json.loads(req.data)["frames"]])
            return _Resp({"tx": ["abcd"] if F["sos"].hex() in posts[-1] else []})
        with tempfile.TemporaryDirectory() as d:
            spool = Path(d, "s.jsonl")
            u = Uplink("https://example.invalid/", "t", "gw", 0xFFF0, str(spool), opener=opener)
            u.enqueue(F["pos_relay_req"], 5.0, -80, 1.0)
            with spool.open("ab") as fh:
                fh.write(b'{"raw": "ba03\xff\n\n[1]\n{"raw": "ba0301')           # the power went, twice
            u.enqueue(F["sos"], 4.0, -90, 2.0)                                # lands on the end of half a line
            u.enqueue(F["cancel"], 4.0, -90, 3.0)
            with self.assertLogs("boatnode_gw", "WARNING"):
                self.assertEqual(u.flush(now=1000), [bytes.fromhex("abcd")])
            self.assertEqual(posts, [[F["pos_relay_req"].hex(), F["sos"].hex(), F["cancel"].hex()]])
            self.assertEqual(u.pending(), 0)


class _Resp:
    def __init__(self, body): self.body = json.dumps(body).encode()
    def read(self): return self.body
    def __enter__(self): return self
    def __exit__(self, *a): return False


class NumberTests(unittest.TestCase):
    """The admin console can choose a Pi's number, and with it its turn on the radio."""

    def service(self, d, answers, src="0xFFF0"):
        cfg = Config({"BOATNODE_LOG_FRAMES": "0", "BOATNODE_SPOOL": os.path.join(d, "s.jsonl"), "BOATNODE_GATEWAY_SRC": src,
                      "BOATNODE_BACKEND_URL": "https://example.invalid/"})
        svc = Service(cfg, clock=lambda: 0.0, wall=lambda: 1766220010.0)
        svc.uplink._open = lambda req, timeout: _Resp(answers.pop(0))
        return svc

    def test_takes_the_number_the_console_chose_and_keeps_it(self):
        with tempfile.TemporaryDirectory() as d:
            svc = self.service(d, [{"tx": [], "gateway": {"id": "kovalam-1", "src": 0xFFF1}}])
            self.assertEqual(svc.logic.turn, 0)
            svc.uplink.flush(now=1000)
            svc.tick()
            self.assertEqual((svc.logic.gw_src, svc.logic.turn, svc.uplink.gateway_src), (0xFFF1, 1, 0xFFF1))
            self.assertEqual(p.decode(svc.logic.make_beacon(0, 1766220029.2)).src, 0xFFF1)
            self.assertEqual(svc.stats()["config"]["gateway_src"], 0xFFF1)
            self.assertEqual(self.service(d, []).logic.gw_src, 0xFFF1)                       # after a start without internet
            self.assertEqual(self.service(d, [], src="0xFFF3").logic.gw_src, 0xFFF3)         # someone changed the settings file

    def test_odd_answers_change_nothing(self):
        for g in (None, 5, {}, {"src": None}, {"src": "0xFFF1"}, {"src": 0xFFFF}, {"src": 12}, {"src": True}):
            with tempfile.TemporaryDirectory() as d:
                svc = self.service(d, [{"tx": [], "gateway": g}])
                svc.uplink.flush(now=1000)
                svc.tick()
                self.assertEqual((svc.logic.gw_src, svc.uplink.failures), (0xFFF0, 0))
                Path(svc.number_file()).write_text("not json")
                self.assertEqual(self.service(d, []).logic.gw_src, 0xFFF0)

    def test_a_broken_answer_is_a_failed_upload_not_the_end(self):
        for body in ([], {"tx": ["xyz"]}):
            with tempfile.TemporaryDirectory() as d:
                svc = self.service(d, [body])
                svc.uplink.enqueue(F["sos"], 1.0, -90, 1.0)
                with self.assertLogs("boatnode_gw", "WARNING"):
                    self.assertEqual(svc.uplink.flush(now=1000), [])
                self.assertEqual((svc.uplink.pending(), svc.uplink.failures), (1, 1))

    def test_a_refused_key_says_so(self):
        def opener(req, timeout):
            raise urllib.error.HTTPError(req.full_url, 401, "Unauthorized", {}, None)
        with tempfile.TemporaryDirectory() as d:
            svc = self.service(d, [])
            svc.uplink._open = opener
            with self.assertLogs("boatnode_gw", "WARNING"):
                svc.uplink.flush(now=1000)
            self.assertIn("refuses this gateway's key", svc.uplink.last_error)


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
        self.assertEqual(st["version"], "0.5.0")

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
        svc = Service(cfg, wall=lambda: 1766220000.5)       # in land's window, where beacons go out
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
        beacons = svc.logic.stats["beacons"]
        svc.logic.beacon_due = lambda utc: svc.logic.stats["beacons"] < beacons + 1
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
