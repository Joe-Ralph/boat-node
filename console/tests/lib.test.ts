// node --test tests/      (Node 22.18+ strips the types)
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { diagnose, headline } from '../lib/diagnose.ts';
import { boatState, gatewayUp, ago } from '../lib/status.ts';
import { resultLabel, isRejected, flagNames, meshId, dropCause } from '../lib/frames.ts';
import { parseStatus, readId, readStatus, writeProvision, newSecretHex } from '../lib/serial.ts';
import { DemoFleet, demoSource, demoBoard } from '../lib/data/demo.ts';
import { friendlyError } from '../lib/data/source.ts';
import { DEFAULT_SETTINGS } from '../lib/types.ts';
import type { FleetBoat, Gateway, MeshFrame } from '../lib/types.ts';

const NOW = Date.parse('2026-12-20T16:35:00Z');
const at = (minAgo: number) => new Date(NOW - minAgo * 60000).toISOString();
const S = DEFAULT_SETTINGS;

function boat(p: Partial<FleetBoat> = {}): FleetBoat {
  return {
    id: 'b1', name: 'Arul Matha', registration_number: 'IND-TN-15-MM-2307', device_id: 'BN-52D9', village_id: 'v1',
    village_name: 'Chinnamuttam', owner_id: null, owner_name: null, mesh_src_id: 115, has_secret: true, unpaired_at: null,
    provisioned_at: at(3000), provisioned_by_name: 'Joe', board_serial: null, hw_revision: null, firmware_version: null,
    notes: null, created_at: null, live_lat: null, live_lon: null, live_battery: 77, live_at: null,
    last_frame_at: at(1), last_kind: 'pos', last_result: 'ok', last_snr: 3, last_rssi: -100, last_hops: 0, last_via_src: null,
    last_gateway: 'harbour-1', last_flags: 13, last_battery: 77, last_ok_at: at(1), frames_24h: 10, rejected_24h: 0, carried_24h: 0,
    ...p,
  };
}
let nid = 1;
function frame(p: Partial<MeshFrame>): MeshFrame {
  return { id: nid++, received_at: at(1), rx_at: null, gateway_id: 'harbour-1', kind: 'pos', src: 115, seq: 1, hops: 0, ttl: 4,
           flags: 13, ts_device: null, lat: 8, lon: 77, battery: 77, snr: 3, rssi: -100, size: 30, raw: 'ba03', result: 'ok',
           via_src: null, boat_id: 'b1', detail: null, ...p };
}
const gw = (p: Partial<Gateway> = {}): Gateway => ({
  id: 'harbour-1', mesh_src: 0xfff0, name: 'harbour-1', last_seen: at(0.2), frames_total: 1, lat: null, lon: null, village_id: null,
  notes: null, listener_version: '0.3.0', config: null, stats: { drops: [] }, stats_at: null, spool_pending: 0, uplink_failures: 0,
  last_error: null, ...p });
const ids = (fs: ReturnType<typeof diagnose>) => fs.map((f) => `${f.id}:${f.level}`);

test('healthy boat: everything ok, no headline', () => {
  const f = diagnose(boat(), [frame({}), frame({ received_at: at(3) })], [gw()], S, NOW);
  assert.deepEqual(ids(f), ['provision:ok', 'heard:ok', 'gps:ok', 'battery:ok']);
  assert.equal(headline(f), null);
});

test('journey off is the fix, weak link a check', () => {
  const fr = [frame({ flags: 9, result: 'own_position_private', snr: -8.2 }), frame({ received_at: at(3), flags: 9, snr: -9, result: 'own_position_private' }),
              frame({ received_at: at(500), flags: 13, snr: -8 })];
  const f = diagnose(boat({ last_result: 'own_position_private' }), fr, [gw()], S, NOW);
  assert.ok(ids(f).includes('journey:fix'));
  assert.ok(ids(f).includes('link:check'));
  assert.equal(headline(f)!.id, 'journey');
  assert.match(f.find((x) => x.id === 'journey')!.detail, /since/);
});

test('not provisioned stops early; unpaired says so', () => {
  assert.deepEqual(ids(diagnose(boat({ mesh_src_id: null, has_secret: false }), [], [gw()], S, NOW)), ['provision:fix']);
  assert.equal(headline(diagnose(boat({ unpaired_at: at(10) }), [], [gw()], S, NOW))!.id, 'unpaired');
});

test('never heard points at wrong-channel packets the gateway saw', () => {
  const drops = [{ reason: 'wrong_freq', freq: 865.4, datr: 'SF7BW125', count: 23, last_at: NOW / 1000 - 120, snr: 7, rssi: -71 }];
  const f = diagnose(boat({ last_frame_at: null }), [], [gw({ stats: { drops } })], S, NOW);
  const heard = f.find((x) => x.id === 'heard')!;
  assert.equal(heard.level, 'fix');
  assert.match(heard.detail, /865.4 MHz SF7BW125/);
  assert.match(heard.detail, /LoRaWAN/i);
});

test('key mismatch is a fix until a later SOS verifies', () => {
  const bad = frame({ kind: 'sos', result: 'bad_signature', received_at: at(17) });
  assert.equal(diagnose(boat(), [frame({}), bad], [gw()], S, NOW).find((x) => x.id === 'signature')!.level, 'fix');
  const good = frame({ kind: 'sos', result: 'ok', received_at: at(5) });
  assert.equal(diagnose(boat(), [frame({}), good, bad], [gw()], S, NOW).find((x) => x.id === 'signature')!.level, 'ok');
});

test('gateways down, backlog, offline, stale, low battery, no GPS, only carried', () => {
  let f = diagnose(boat(), [frame({})], [gw({ last_seen: at(200) })], S, NOW);
  assert.ok(ids(f).includes('gateways:fix'));
  f = diagnose(boat(), [frame({})], [gw({ spool_pending: 140 })], S, NOW);
  assert.ok(ids(f).includes('backlog:check'));
  f = diagnose(boat({ last_frame_at: at(130), last_battery: 8 }), [frame({ received_at: at(130), flags: 13 | 16, battery: 8 })], [gw()], S, NOW);
  assert.ok(ids(f).includes('heard:fix') && ids(f).includes('battery:check'));
  f = diagnose(boat({ last_frame_at: at(11) }), [frame({ received_at: at(11), flags: 5, result: 'no_position' })], [gw()], S, NOW);
  assert.ok(ids(f).includes('heard:check') && ids(f).includes('gps:fix'));
  f = diagnose(boat({ last_kind: 'carried', last_via_src: 109 }), [frame({ kind: 'carried', via_src: 109, snr: null })], [gw()], S, NOW, () => 'Sea Queen');
  assert.match(f.find((x) => x.id === 'carried')!.detail, /Sea Queen carries/);
  // a carried copy with no fix still says the boat has no GPS
  f = diagnose(boat({ last_kind: 'carried', last_via_src: 109 }), [frame({ kind: 'carried', via_src: 109, snr: null, flags: 5, result: 'no_position' })], [gw()], S, NOW);
  assert.ok(ids(f).includes('gps:fix'));
});

test('boat state and gateway up/down follow the settings', () => {
  assert.equal(boatState(boat({ last_frame_at: at(2) }), S, NOW), 'online');
  assert.equal(boatState(boat({ last_frame_at: at(11) }), S, NOW), 'stale');
  assert.equal(boatState(boat({ last_frame_at: at(31) }), S, NOW), 'offline');
  assert.equal(boatState(boat({ last_frame_at: null }), S, NOW), 'never');
  assert.equal(boatState(boat({ has_secret: false }), S, NOW), 'not_provisioned');
  assert.equal(boatState(boat(), S, NOW, new Set(['b1'])), 'sos');
  assert.equal(boatState(boat({ last_frame_at: at(11) }), { ...S, console_online_minutes: 15 }, NOW), 'online');
  assert.equal(gatewayUp(gw(), S, NOW), true);
  assert.equal(gatewayUp(gw({ last_seen: at(3) }), S, NOW), false);
  assert.equal(ago(at(130), NOW), '2 h 10 min ago');
});

test('result labels, flags and ids', () => {
  assert.deepEqual(resultLabel('own_position_private'), { text: 'Journey off', tone: 'warn' });
  assert.deepEqual(resultLabel('bad_frame:bad crc'), { text: 'Bad CRC', tone: 'bad' });
  assert.equal(resultLabel('canceled:2').text, 'SOS canceled');
  assert.equal(isRejected('canceled:2'), false);
  assert.equal(isRejected('unknown_boat'), true);
  assert.deepEqual(flagNames(13), ['in range', 'journey', 'GPS fix']);
  assert.equal(meshId(115), '115 · 0x0073');
  assert.match(dropCause('wrong_freq', 'SF7BW125'), /LoRaWAN/);
});

function fakeBoard(answers: Record<string, string[]>) {
  const q: string[] = []; const written: string[] = [];
  return { written, async writeLine(l: string) { written.push(l); q.push(...(answers[l.split(' ')[0]] ?? ['ERR unknown command'])); },
           async readLine() { return q.shift() ?? null; }, async close() {} };
}

test('USB: ID, STATUS (and old firmware), PROVISION', async () => {
  const b = fakeBoard({ 'ID?': ['[boat] booting', 'ID 1'], 'STATUS?': ['STATUS id=1 fw=3.0.1 provisioned=0 fix=1 sats=9 bat=96 link=Alone journey=0'], PROVISION: ['OK'] });
  assert.equal(await readId(b), 1);
  const st = await readStatus(b);
  assert.deepEqual(st, { id: 1, fw: '3.0.1', provisioned: false, fix: true, sats: 9, battery: 96, link: 'Alone', journey: false, supported: true });
  const key = newSecretHex();
  assert.match(key, /^[0-9a-f]{32}$/);
  assert.equal(await writeProvision(b, 119, key), 'ok');
  assert.equal(b.written[2], `PROVISION 119 ${key}`);
  const old = fakeBoard({ 'STATUS?': ['ERR unknown command'] });
  assert.equal((await readStatus(old))!.supported, false);
  await assert.rejects(writeProvision(b, 70000, key));
  await assert.rejects(writeProvision(b, 5, 'xyz'));
  assert.equal(parseStatus('STATUS id=7 link=SOS-ACK').link, 'SOS-ACK');
});

test('demo fleet: realistic problems are present and the simulated board provisions', async () => {
  const fleet = new DemoFleet(NOW);
  const src = demoSource(fleet);
  const rows = await src.fleet();
  const by = (n: string) => rows.find((r) => r.name === n)!;
  assert.equal(by('Arul Matha').last_result, 'own_position_private');
  assert.equal(by('Pearl').mesh_src_id, null);
  assert.equal(by('St. Antony').last_kind, 'carried');
  const antonyFrames = await src.frames({ boatId: by('St. Antony').id, limit: 300 });
  assert.equal(headline(diagnose(by('St. Antony'), antonyFrames, await src.gateways(), S, NOW))?.id, 'gps');
  const seaQueen = await src.frames({ boatId: by('Sea Queen').id, limit: 300 });
  assert.equal(headline(diagnose(by('Sea Queen'), seaQueen, await src.gateways(), S, NOW))?.id, 'signature');
  assert.equal(boatState(by('Annai Velankanni'), S, NOW), 'offline');
  assert.deepEqual((await src.unknownSources(24)).map((u) => u.src), [200]);
  const sos = await src.sosFeed(10);
  assert.equal(sos[0].status, 'active');
  await src.setSosAck(sos[0].event_key, 2);
  assert.equal((await src.sosFeed(10))[0].status, 'resolved');
  const id = by('Pearl').id;
  const board = demoBoard();
  const key = newSecretHex();
  const meshSrc = await src.provisionBoat(id, null, key);
  assert.equal(await writeProvision(board, meshSrc, key), 'ok');
  assert.equal((await readStatus(board))!.id, meshSrc);
  assert.equal((await src.fleet()).find((r) => r.id === id)!.has_secret, true);
  await assert.rejects(src.provisionBoat(id, 101, key), /mesh_src_in_use/);
  assert.equal(friendlyError(new Error('mesh_src_in_use')), 'Another boat already has that mesh id.');
  const track = await src.boatLogs(null, new Date(NOW - 86400000), new Date(NOW));
  assert.ok(track.length > 500);
});
