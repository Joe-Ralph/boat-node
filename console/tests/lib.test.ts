// node --test tests/      (Node 22.18+ strips the types)
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { diagnose, headline } from '../lib/diagnose.ts';
import { boatState, gatewayUp, ago } from '../lib/status.ts';
import { resultLabel, isRejected, flagNames, meshId, dropCause } from '../lib/frames.ts';
import { parseStatus, readId, readStatus, writeProvision, newSecretHex } from '../lib/serial.ts';
import { DemoFleet, demoSource, demoBoard } from '../lib/data/demo.ts';
import { friendlyError } from '../lib/data/source.ts';
import { distanceKm, envLines, freeNumbers, gatewayNotes, idFor, keyHash, newGatewayKey, sendsAt, turnOf } from '../lib/gateways.ts';
import { lateBy, sentAt } from '../lib/sos.ts';
import { inVillage, NO_VILLAGE } from '../lib/village.ts';
import { readFileSync } from 'node:fs';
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
  assert.deepEqual(fleet.unknown(24, NOW).map((u) => u.src), [200]);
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

// one harbour every 8 km up the coast
const coast = (n: number, p: Partial<Gateway> = {}) => gw({ id: `h${n}`, name: `Harbour ${n}`, mesh_src: 0xfff0 + n, src_reported: 0xfff0 + n, lat: 8 + n * 0.072, lon: 77.5, village_id: 'v1', ...p });

test('gateway numbers: turns as on the radio, and the best one for a new Pi', () => {
  assert.deepEqual([0xfff0, 0xfff1, 0xfff3, 0xfff4, 0xfffe].map(turnOf), [0, 1, 3, 0, 2]);
  const consts = readFileSync(new URL('../../firmware/src/mesh/constants.h', import.meta.url), 'utf8');
  assert.match(consts, /LAND_TURNS\s+= 4;/);
  assert.equal(sendsAt(0xfff0), 'the first second');
  assert.equal(sendsAt(0xfff1), 'second 29');
  assert.ok(Math.abs(distanceKm(coast(0), coast(1))! - 8) < 0.05);
  assert.equal(freeNumbers([], { lat: null, lon: null }, NOW)[0], 0xfff0);
  assert.equal(freeNumbers([coast(0), coast(1)], { lat: 8.1, lon: 77.5 }, NOW)[0], 0xfff2);          // an unused turn first
  const four = [0, 1, 2, 3].map((n) => coast(n));
  assert.equal(freeNumbers(four, { lat: 8 + 4 * 0.072, lon: 77.5 }, NOW)[0], 0xfff4);               // beside harbour 3: turn of harbour 0, the farthest
  assert.equal(freeNumbers(four, { lat: 8 - 0.072, lon: 77.5 }, NOW)[0], 0xfff7);                   // at the other end: harbour 3's
  assert.equal(freeNumbers([coast(0, { lat: null }), ...four.slice(1)], { lat: 8.5, lon: 77.5 }, NOW)[0], 0xfff5);  // no position counts as near
  assert.ok(freeNumbers(four, { ...four[2] }, NOW).includes(0xfff2));                               // its own number is free for itself
  assert.ok(freeNumbers(four.map((g) => ({ ...g, last_seen: at(8 * 24 * 60) })), { lat: 8, lon: 77.5 }, NOW).includes(0xfff1));                          // gone a week
  assert.ok(!freeNumbers(four.map((g) => ({ ...g, src_assigned: true, last_seen: null })), { lat: 8, lon: 77.5 }, NOW).includes(0xfff1));                // chosen for a Pi not yet running
  assert.equal(freeNumbers(Array.from({ length: 15 }, (_, n) => coast(n)), { lat: 8, lon: 77 }, NOW).length, 0);
});

test('a village admin is not told that no gateway hears a boat that another village\'s hears', () => {
  const f = (b: FleetBoat, g: Gateway[], own: boolean) => ids(diagnose(b, [frame({})], g, S, NOW, String, own)).filter((x) => x.startsWith('gateways'));
  const theirs = 'another-village';
  assert.deepEqual(f(boat({ last_gateway: theirs }), [], true), ['gateways:info']);
  assert.deepEqual(f(boat({ last_gateway: theirs }), [gw({ last_seen: at(200) })], true), ['gateways:info']);
  assert.deepEqual(f(boat({ last_gateway: gw({}).id }), [gw({ last_seen: at(12) })], true), ['gateways:fix']);        // its own Pi heard it and has died since
  assert.deepEqual(f(boat({ last_gateway: theirs, last_frame_at: at(300) }), [], true), ['gateways:check']);
  assert.deepEqual(f(boat({ last_gateway: theirs, last_frame_at: at(300) }), [gw({ last_seen: at(200) })], true), ['gateways:fix']);
  assert.deepEqual(f(boat({ last_gateway: theirs }), [], false), ['gateways:fix']);
});

test('gateway notes: same number, same moment, wrong number, turned away', () => {
  const n = (g: Gateway, all: Gateway[]) => gatewayNotes(g, all, S, NOW).map((x) => x.id);
  const a = coast(0), b = coast(1);
  assert.deepEqual(n(a, [a, b]), []);
  assert.deepEqual(n(a, [a, coast(1, { src_reported: 0xfff0 })]), ['twin']);
  assert.deepEqual(n(a, [a, coast(1, { src_reported: 0xfff0, last_seen: at(3000) })]), []);    // long gone
  assert.deepEqual(n(a, [a, coast(1, { mesh_src: 0xfff4, src_reported: 0xfff4 })]), ['turn']);
  assert.deepEqual(n(a, [a, coast(9, { mesh_src: 0xfff4, src_reported: 0xfff4 })]), []);       // 72 km away
  assert.deepEqual(n(coast(0, { src_assigned: true, src_reported: 0xfff2 }), [b]), ['number']);
  assert.deepEqual(n(coast(0, { village_id: null }), []), ['village']);
  const away = coast(0, { last_seen: at(30), refused_at: at(1), refused_why: 'key_cancelled' });
  assert.deepEqual(n(away, []), ['refused']);
  assert.match(gatewayNotes(away, [], S, NOW)[0].text, /cancelled or replaced/);
  // cancelled a minute ago: still counts as up, and it is the Pi itself that is turned away
  assert.deepEqual(n(coast(0, { last_seen: at(1.5), last_auth: 'own', refused_at: at(0.5), refused_why: 'key_cancelled' }), []), ['refused']);
  assert.deepEqual(n(coast(0, { last_seen: at(3000), src_reported: 0xfff1 }), [b]), []);        // gone, and its number in use elsewhere
  assert.deepEqual(n(coast(0, { last_auth: 'own', refused_at: at(1), refused_why: 'has_own_key' }), []), ['impostor']);
  assert.deepEqual(n(gw({ src_reported: undefined, village_id: 'v1' }), [gw({ id: 'x', mesh_src: 0xfff1 })]), []);   // rows from before v13
});

test('gateway keys: shape the server knows, its hash, the lines for the Pi, ids', async () => {
  const k = newGatewayKey();
  assert.match(k, /^bng_[0-9a-f]{48}$/);
  assert.notEqual(k, newGatewayKey());
  assert.equal(await keyHash('abc'), 'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad');
  assert.equal(envLines('kovalam-1', 'bng_x', 0xfff1), 'BOATNODE_GATEWAY_ID=kovalam-1\nBOATNODE_GATEWAY_TOKEN=bng_x\nBOATNODE_GATEWAY_SRC=0xFFF1');
  assert.equal(idFor('Kovalam harbour!', []), 'kovalam-harbour');
  assert.equal(idFor('Kovalam harbour', ['kovalam-harbour', 'kovalam-harbour-2']), 'kovalam-harbour-3');
  assert.equal(idFor('கோவளம்', []), 'gateway');
});

test('village picker: one, every one, or none set; the demo fleet follows it', async () => {
  assert.deepEqual([inVillage(null, 'a'), inVillage('a', 'a'), inVillage('a', 'b'), inVillage('a', null), inVillage(NO_VILLAGE, null), inVillage(NO_VILLAGE, 'a')],
    [true, true, false, false, true, false]);
  const fleet = new DemoFleet(NOW), src = demoSource(fleet);
  const [v1, v2] = await src.villages();
  const kovalam = await src.frames({ village: v2.id, limit: 4000 });
  assert.ok(kovalam.length > 20 && kovalam.every((f) => f.village_id === v2.id));
  assert.ok(kovalam.some((f) => f.gateway_id === 'harbour-1'));                    // its boat, heard by the other village's Pi
  assert.deepEqual(fleet.unknown(24, NOW, v1.id).map((u) => u.src), [200]);
  assert.deepEqual(fleet.unknown(24, NOW, v2.id), []);
  assert.equal((await src.sosFeed(50)).filter((e) => e.status === 'active').length, 1);      // the picker is not asked
});

test('demo gateways: add, keys, cancel', async () => {
  const fleet = new DemoFleet(NOW), src = demoSource(fleet);
  await src.addGateway('muttom', { name: 'Muttom', mesh_src: 0xfff2 });
  await assert.rejects(src.addGateway('muttom', {}), /gateway_exists/);
  await assert.rejects(src.saveGateway('harbour-2', { mesh_src: 0xfff2 }), /gateway_number_in_use/);
  assert.equal(friendlyError(new Error('gateway_number_in_use:muttom')), 'Another gateway has that number.');
  await src.addGatewayKey('muttom', await keyHash('one'), 'aaaa');
  await src.addGatewayKey('muttom', await keyHash('two'), 'bbbb');
  let keys = (await src.gatewayKeys()).filter((k) => k.gateway_id === 'muttom');
  assert.deepEqual(keys.map((k) => [k.hint, !!k.revoked_at]), [['bbbb', false], ['aaaa', true]]);
  assert.ok(!('hash' in keys[0]));
  await src.cancelGatewayKeys('muttom');
  keys = (await src.gatewayKeys()).filter((k) => k.gateway_id === 'muttom');
  assert.ok(keys.every((k) => k.revoked_at));
  const next = await src.nextMeshSrc();
  assert.ok(next < 232 && next % 57 < 51 && !fleet.boats.some((b) => b.mesh_src_id === next));
});

test('demo admins: appoint, move, remove', async () => {
  const src = demoSource(new DemoFleet(NOW));
  const [v1, v2] = await src.villages();
  const of = async (email: string) => (await src.admins()).find((a) => a.email === email);
  assert.deepEqual((await src.admins()).map((a) => a.village_name), [null, v1.name, v2.name]);
  await src.appointAdmin(' Owner1@example.com', v1.id);
  assert.equal((await of('owner1@example.com'))?.village_name, v1.name);
  await src.appointAdmin('owner1@example.com', v2.id);
  const a = (await of('owner1@example.com'))!;
  assert.equal(a.village_name, v2.name);
  await src.removeAdmin(a.id);
  assert.equal(await of('owner1@example.com'), undefined);
  await assert.rejects(src.appointAdmin('nobody@example.com', v1.id), /no_such_person/);
  await assert.rejects(src.appointAdmin('joe@example.com', v1.id), /is_super_admin/);
  assert.match(friendlyError(new Error('no_such_person')), /signed up/);
});

test('an SOS that a gateway without internet brought later says so', () => {
  const e = (sent: string | null) => ({ created_at: at(0), sent_at: sent });
  assert.equal(lateBy(e(at(40))), 40);
  assert.equal(sentAt(e(at(40))), at(40));
  assert.equal(lateBy(e(at(1))), null);
  assert.equal(lateBy(e(null)), null);
  assert.equal(lateBy({ created_at: at(0) }), null);        // schema before v15
  assert.equal(lateBy(e(at(-2))), null);                    // the boat's clock is a little ahead
});
