// Demo mode: a simulated Chinnamuttam fleet, so the console can be tried and
// tested without a Supabase project. Every screen shows a "Demo data" banner.
import { inVillage } from '../village.ts';
import { GATEWAY_MAX, GATEWAY_MIN } from '../gateways.ts';
import type { Source } from './source.ts';
import type { LineTransport } from '../serial.ts';
import { DEFAULT_SETTINGS } from '../types.ts';
import type {
  Admin, BoatFields, FleetBoat, FrameKind, FrameQuery, Gateway, GatewayKey, LogPoint, MeshFrame, Person, Settings, SosEvent, Topic,
  UnknownSource, Village,
} from '../types.ts';
import { FLAG, isRejected } from '../frames.ts';

const V1 = 'a0000000-0000-0000-0000-000000000001';
const V2 = 'a0000000-0000-0000-0000-000000000002';
const JOE = 'b0000000-0000-0000-0000-00000000000a';

interface DemoBoat extends BoatFields {
  id: string; mesh_src_id: number | null; has_secret: boolean; unpaired_at: string | null;
  provisioned_at: string | null; provisioned_by_name: string | null; firmware_version: string | null;
  created_at: string; lat: number; lon: number; battery: number;
  // behaviour of the simulation
  mode: 'direct' | 'carried' | 'silent' | 'none'; via?: number; journey: boolean; gps: boolean; snr: number;
  lastHeardMinAgo?: number;
}

const iso = (t: number) => new Date(t).toISOString();

function seeded(seed: number) {
  let s = seed >>> 0;
  return () => { s = (s * 1664525 + 1013904223) >>> 0; return s / 2 ** 32; };
}

function makeBoats(now: number): DemoBoat[] {
  const day = 86400000;
  const p = (name: string, src: number | null, reg: string, device: string, vil: string, lat: number, lon: number,
             extra: Partial<DemoBoat>): DemoBoat => ({
    id: `c0000000-0000-0000-0000-${String(src ?? 999).padStart(12, '0')}`, name, registration_number: reg,
    device_id: device, village_id: vil, owner_id: `owner-${src ?? 'x'}`, mesh_src_id: src, has_secret: src != null,
    unpaired_at: null, provisioned_at: src != null ? iso(now - 2 * day) : null, provisioned_by_name: src != null ? 'Joe' : null,
    firmware_version: src != null ? '3.0.1' : null, created_at: iso(now - 30 * day), board_serial: src != null ? `BN3-24-0${src}` : 'BN3-24-0140',
    hw_revision: 'V3', notes: '', lat, lon, battery: 80, mode: 'direct', journey: true, gps: true, snr: 3, ...extra,
  });
  return [
    p('Kadal Raani', 101, 'IND-TN-15-MM-2214', 'BN-3A7F', V1, 7.985, 77.47, { mode: 'carried', via: 104, battery: 64, snr: -6.5 }),
    p('Velankanni Matha', 104, 'IND-TN-15-MM-1980', 'BN-41C2', V1, 8.03, 77.50, { battery: 91, snr: 4 }),
    p('Arul Matha', 115, 'IND-TN-15-MM-2307', 'BN-52D9', V1, 8.045, 77.47, { journey: false, snr: -8.4, battery: 77 }),
    p('Sea Queen', 109, 'IND-TN-15-MM-2051', 'BN-48A0', V1, 8.02, 77.56, { battery: 88, snr: 2.5 }),
    p('St. Antony', 112, 'IND-TN-15-MM-1874', 'BN-4F11', V1, 7.96, 77.60, { mode: 'carried', via: 109, gps: false, battery: 52, lastHeardMinAgo: 11 }),
    p('Pearl Star', 118, 'IND-TN-15-MM-2140', 'BN-55B3', V1, 8.06, 77.53, { battery: 95, snr: 6.5 }),
    p('Mary Matha', 125, 'IND-TN-15-MM-2266', 'BN-5C21', V1, 8.0, 77.52, { battery: 71, snr: 1 }),
    p('Annai Theresa', 128, 'IND-TN-15-MM-2281', 'BN-5D90', V1, 8.05, 77.58, { battery: 83, snr: 5 }),
    p('Jeeva', 122, 'IND-TN-17-KV-0390', 'BN-60AA', V2, 7.99, 77.56, { mode: 'carried', via: 109, battery: 69 }),
    p('Annai Velankanni', 131, 'IND-TN-17-KV-0412', 'BN-6B08', V2, 8.0, 77.42, { mode: 'silent', battery: 8, snr: -11, lastHeardMinAgo: 130 }),
    p('Pearl', null, 'IND-TN-15-MM-2399', 'BN-70E4', V1, 8.08, 77.55, { mode: 'none' }),
  ];
}

export class DemoFleet {
  boats: DemoBoat[];
  frames: MeshFrame[] = [];
  gateways: Gateway[];
  sos: Array<SosEvent & { rows: number }>;
  settings: Settings = { ...DEFAULT_SETTINGS };
  keys: (GatewayKey & { hash: string })[] = [];
  private nextId = 1;
  private seqs = new Map<number, number>();
  private rand = seeded(7);
  private listeners = new Set<(t: Topic) => void>();
  private timer: ReturnType<typeof setInterval> | null = null;
  readonly villages: Village[] = [
    { id: V1, name: 'Chinnamuttam', district: 'Kanyakumari' },
    { id: V2, name: 'Kovalam', district: 'Kanyakumari' },
  ];
  readonly people: Person[];
  readonly start: number;

  constructor(start = Date.now()) {
    this.start = start;
    const now = start;
    this.boats = makeBoats(now);
    this.people = [
      { id: JOE, display_name: 'Joe', email: 'joe@example.com', role: 'super_admin', village_id: null },
      { id: 'adm-1', display_name: 'K. Xavier', email: 'xavier@example.com', role: 'land_admin', village_id: V1 },
      { id: 'adm-2', display_name: 'M. Anthony', email: 'anthony@example.com', role: 'land_admin', village_id: V2 },
      ...this.boats.filter((b) => b.mesh_src_id).map((b, i) => ({
        id: b.owner_id!, display_name: ['S. Arulraj', 'J. Michael', 'P. Raja', 'A. Peter', 'R. Selvam', 'T. Arokiam',
          'V. Antony', 'M. Lourdes', 'C. Jesu', 'S. Dhas'][i % 10], email: `owner${i + 1}@example.com`, role: 'owner', village_id: b.village_id ?? null,
      })),
    ];
    this.gateways = [
      { id: 'harbour-1', mesh_src: 0xfff0, name: 'Chinnamuttam harbour', last_seen: iso(now - 12000), frames_total: 18240,
        lat: 8.0897, lon: 77.5536, village_id: V1, notes: 'Pi 5 + LR1302 on the net shed roof', listener_version: '0.4.0',
        src_assigned: true, src_reported: 0xfff0, own_key_only: true, last_auth: 'own', refused_at: null, refused_why: null,
        config: { freq_mhz: 865.2, datr: 'SF9BW125', codr: '4/5', tx_power_dbm: 14, gateway_src: 0xfff0 },
        stats: { version: '0.4.0', uptime_s: 6 * 86400 + 4000, rx: 18240, rx_dup: 118, rx_bad: 7,
          rx_bad_reasons: { 'bad crc': 5, 'not a v3 BoatNode frame': 2 }, beacons: 2640, tx_sent: 2702, tx_refused: 0,
          drops: [
            { reason: 'wrong_freq', freq: 865.4, datr: 'SF7BW125', count: 23, last_at: Math.floor(now / 1000) - 120, snr: 7.5, rssi: -71 },
            { reason: 'crc_failed', freq: 865.2, datr: 'SF9BW125', count: 5, last_at: Math.floor(now / 1000) - 2040, snr: -13, rssi: -123 },
          ], spool_pending: 0, uplink_failures: 0, uplink_failures_total: 3, last_error: '' },
        stats_at: iso(now - 12000), spool_pending: 0, uplink_failures: 0, last_error: null },
      { id: 'harbour-2', mesh_src: 0xfff1, name: 'Kovalam harbour', last_seen: iso(now - 184 * 60000), frames_total: 9120,
        lat: 8.0795, lon: 77.5165, village_id: V2, notes: null, listener_version: '0.3.0',
        src_assigned: false, src_reported: 0xfff1, own_key_only: false, last_auth: 'shared', refused_at: null, refused_why: null,
        config: { freq_mhz: 865.2, datr: 'SF9BW125', codr: '4/5', tx_power_dbm: 14, gateway_src: 0xfff1 },
        stats: { version: '0.3.0', uptime_s: 2 * 86400, rx: 9120, rx_dup: 40, rx_bad: 1, beacons: 1300, drops: [],
          spool_pending: 140, uplink_failures: 9, uplink_failures_total: 9, last_error: 'URLError: <urlopen error [Errno 101] Network is unreachable>' },
        stats_at: iso(now - 184 * 60000), spool_pending: 140, uplink_failures: 9, last_error: 'Network is unreachable' },
    ];
    this.keys = [{ id: 'key-1', gateway_id: 'harbour-1', hint: '7c1e', hash: '', created_at: iso(now - 6 * 86400000), created_by_name: 'Joe',
      first_used_at: iso(now - 6 * 86400000 + 900000), last_used_at: iso(now - 12000), revoked_at: null }];
    this.seedHistory(now);
    const k = this.boat(101)!;
    this.sos = [
      { event_key: `m:${k.id}:37`, origin: 'mesh', boat_id: k.id, boat_name: k.name, village_id: V1, mesh_seq: 37,
        created_at: iso(now - 4 * 60000), lat: k.lat, lon: k.lon, reason: 2, hops: 2, gateway_id: 'harbour-1',
        trigger_name: 'R. Selvam', receivers: 6, accepted: 2, status: 'active', ack_status: 0, acked_at: null, acked_by_name: null, rows: 6 },
      { event_key: `m:${this.boat(122)!.id}:12`, origin: 'mesh', boat_id: this.boat(122)!.id, boat_name: 'Jeeva', village_id: V2, mesh_seq: 12,
        created_at: iso(now - 41 * 3600000), sent_at: iso(now - 41 * 3600000 - 23 * 60000), lat: 7.99, lon: 77.56, reason: 1, hops: 1, gateway_id: 'harbour-1', trigger_name: null,
        receivers: 7, accepted: 3, status: 'resolved', ack_status: 2, acked_at: iso(now - 39.5 * 3600000), acked_by_name: 'Joe', rows: 7 },
      { event_key: `p:owner-118:${Math.floor((now - 3 * 86400000) / 1000)}`, origin: 'phone_direct', boat_id: this.boat(118)!.id, boat_name: 'Pearl Star',
        village_id: V1, mesh_seq: null, created_at: iso(now - 3 * 86400000), lat: 8.06, lon: 77.53, reason: null, hops: null,
        gateway_id: null, trigger_name: null, receivers: 5, accepted: 0, status: 'false_alarm', ack_status: 3,
        acked_at: iso(now - 3 * 86400000 + 360000), acked_by_name: 'M. Anthony', rows: 5 },
    ];
  }

  boat(src: number) { return this.boats.find((b) => b.mesh_src_id === src); }

  /** As admin_next_mesh_src: below 232 and clear of the slots other Pis send in, if one is left. */
  nextMeshId(): number {
    const used = this.boats.map((b) => b.mesh_src_id).filter((x): x is number => x != null), places = new Set(used.map((x) => x % 232));
    for (let s = 1; s < 232; s++) if (!places.has(s) && s % 57 < 51) return s;
    for (let s = 1; ; s++) if (!used.includes(s) && (s >= 232 || !places.has(s))) return s;
  }

  private nextSeq(src: number) { const s = (this.seqs.get(src) ?? 400 + src * 7) + 1; this.seqs.set(src, s); return s & 0xffff; }

  push(f: Omit<MeshFrame, 'id' | 'boat_id'>) {
    const b = f.src != null ? this.boat(f.src) : undefined;
    const village = b ? b.village_id ?? null : this.gateways.find((g) => g.id === f.gateway_id)?.village_id ?? null;
    this.frames.unshift({ ...f, id: this.nextId++, boat_id: b?.id ?? null, village_id: village });
    if (this.frames.length > 4000) this.frames.length = 4000;
  }

  /** One frame from a boat at time t, the way mesh-ingest would log it. */
  emit(b: DemoBoat, t: number) {
    if (b.mesh_src_id == null || b.mode === 'none' || b.mode === 'silent') return;
    this.rand();
    b.lat += (this.rand() - 0.5) * 0.002; b.lon += (this.rand() - 0.5) * 0.002;
    const flags = (b.mode === 'direct' ? FLAG.IN_RANGE : FLAG.RELAY_REQ) | (b.journey ? FLAG.JOURNEY : 0) |
      (b.gps ? FLAG.GPS_FIX : 0) | (b.battery < 10 ? FLAG.LOW_BATT : 0);
    const seq = this.nextSeq(b.mesh_src_id);
    const snr = Math.round((b.snr + (this.rand() - 0.5) * 3) * 10) / 10;
    const base = { received_at: iso(t), rx_at: iso(t - 400), gateway_id: 'harbour-1', ts_device: iso(t - 1000),
      battery: b.battery, detail: null } as const;
    if (b.mode === 'carried') {
      const carrier = this.boat(b.via!)!;
      const relaySeq = this.nextSeq(carrier.mesh_src_id!);
      const own = carrier.journey ? 'ok' : 'own_position_private';
      this.push({ ...base, kind: 'relay', src: carrier.mesh_src_id, seq: relaySeq, hops: 0, ttl: 4,
        flags: FLAG.IN_RANGE | FLAG.JOURNEY | FLAG.GPS_FIX, lat: carrier.lat, lon: carrier.lon, battery: carrier.battery,
        snr: carrier.snr, rssi: -97, size: 45, raw: rawHex(5, carrier.mesh_src_id!, relaySeq, 45), result: own,
        via_src: null, detail: { carried: 1 } });
      this.push({ ...base, kind: 'carried', src: b.mesh_src_id, seq, hops: 1, ttl: null, flags: null,
        lat: b.gps ? b.lat : null, lon: b.gps ? b.lon : null, snr: null, rssi: null, size: null, raw: null,
        result: b.gps ? 'ok' : 'no_position', via_src: carrier.mesh_src_id, detail: { age_s: 8 } });
      return;
    }
    const result = !b.journey ? 'own_position_private' : b.gps ? 'ok' : 'no_position';
    this.push({ ...base, kind: 'pos', src: b.mesh_src_id, seq, hops: 0, ttl: 4, flags, lat: b.gps ? b.lat : null,
      lon: b.gps ? b.lon : null, snr, rssi: Math.round(-100 + snr * 2), size: 30, raw: rawHex(1, b.mesh_src_id, seq, 30),
      result, via_src: null, detail: null });
  }

  private seedHistory(now: number) {
    const steps = 60;                                      // two hours at 2-minute positions
    for (let i = steps; i >= 1; i--) {
      const t = now - i * 120000;
      for (const b of this.boats) {
        if (b.lastHeardMinAgo && i * 2 < b.lastHeardMinAgo) continue;
        this.emit(b, t + Math.floor(this.rand() * 20000));
      }
      if (i === 20 || i === 47) {
        this.push({ received_at: iso(t + 7000), rx_at: null, gateway_id: 'harbour-1', kind: 'pos', src: 200, seq: 50 + i,
          hops: 0, ttl: 4, flags: FLAG.IN_RANGE | FLAG.JOURNEY | FLAG.GPS_FIX, ts_device: null, lat: 8.07, lon: 77.54,
          battery: 99, snr: -4, rssi: -109, size: 30, raw: rawHex(1, 200, 50 + i, 30), result: 'unknown_boat', via_src: null, detail: null });
      }
    }
    // Annai Velankanni: last heard 2 h 10 min ago, via the Kovalam gateway
    const av = this.boat(131)!;
    this.push({ received_at: iso(now - 130 * 60000), rx_at: null, gateway_id: 'harbour-2', kind: 'pos', src: 131, seq: 88, hops: 0,
      ttl: 4, flags: FLAG.IN_RANGE | FLAG.JOURNEY | FLAG.GPS_FIX | FLAG.LOW_BATT, ts_device: null, lat: av.lat, lon: av.lon,
      battery: 8, snr: -11, rssi: -121, size: 30, raw: rawHex(1, 131, 88, 30), result: 'ok', via_src: null, detail: null });
    // Sea Queen: SOS test rejected (key mismatch)
    this.push({ received_at: iso(now - 17 * 60000), rx_at: null, gateway_id: 'harbour-1', kind: 'sos', src: 109, seq: 3, hops: 0,
      ttl: 4, flags: FLAG.IN_RANGE, ts_device: null, lat: 8.02, lon: 77.56, battery: 88, snr: 2.5, rssi: -101, size: 36,
      raw: rawHex(2, 109, 3, 36), result: 'bad_signature', via_src: null, detail: { reason: 6 } });
    // Kadal Raani's SOS, carried two hops
    this.push({ received_at: iso(now - 4 * 60000), rx_at: null, gateway_id: 'harbour-1', kind: 'sos', src: 101, seq: 37, hops: 2,
      ttl: 4, flags: FLAG.RELAY_REQ | FLAG.GPS_FIX, ts_device: null, lat: 7.985, lon: 77.47, battery: 64, snr: 4, rssi: -97, size: 36,
      raw: rawHex(2, 101, 37, 36), result: 'ok', via_src: null, detail: { reason: 2, receivers: 6, ack_status: 0 } });
    this.push({ received_at: iso(now - 3 * 60000 - 5000), rx_at: null, gateway_id: 'harbour-1', kind: 'bad', src: null, seq: null,
      hops: null, ttl: null, flags: null, ts_device: null, lat: null, lon: null, battery: null, snr: -12, rssi: -124, size: 30,
      raw: 'ba030109ff00d512', result: 'bad_frame:bad crc', via_src: null, detail: null });
    this.frames.sort((a, b) => b.received_at.localeCompare(a.received_at));
  }

  /** Starts the live simulation (a frame every few seconds); idempotent. */
  run(everyMs = 4000) {
    if (this.timer) return;
    let i = 0;
    this.timer = setInterval(() => {
      const live = this.boats.filter((b) => b.mode === 'direct' || b.mode === 'carried').filter((b) => !b.lastHeardMinAgo);
      const b = live[i++ % live.length];
      this.emit(b, Date.now());
      const g = this.gateways[0];
      g.last_seen = iso(Date.now()); g.frames_total += 1;
      this.notify('frames'); this.notify('fleet'); this.notify('gateways');
    }, everyMs);
  }

  stop() { if (this.timer) clearInterval(this.timer); this.timer = null; }

  notify(t: Topic) { for (const l of this.listeners) l(t); }
  listen(cb: (t: Topic) => void) { this.listeners.add(cb); return () => { this.listeners.delete(cb); }; }

  fleetRows(now = Date.now()): FleetBoat[] {
    return this.boats.map((b) => {
      const mine = this.frames.filter((f) => f.boat_id === b.id);
      const last = mine[0];
      const ok = mine.find((f) => !isRejected(f.result));
      const day = mine.filter((f) => now - Date.parse(f.received_at) < 86400000);
      const vil = this.villages.find((v) => v.id === b.village_id);
      const owner = this.people.find((p) => p.id === b.owner_id);
      return {
        id: b.id, name: b.name, registration_number: b.registration_number ?? null, device_id: b.device_id ?? null,
        village_id: b.village_id ?? null, village_name: vil?.name ?? null, owner_id: b.owner_id ?? null,
        owner_name: owner?.display_name ?? null, mesh_src_id: b.mesh_src_id, has_secret: b.has_secret,
        unpaired_at: b.unpaired_at, provisioned_at: b.provisioned_at, provisioned_by_name: b.provisioned_by_name,
        board_serial: b.board_serial ?? null, hw_revision: b.hw_revision ?? null, firmware_version: b.firmware_version,
        notes: b.notes ?? null, created_at: b.created_at,
        live_lat: ok?.lat ?? null, live_lon: ok?.lon ?? null, live_battery: b.mesh_src_id ? b.battery : null,
        live_at: ok?.received_at ?? null,
        last_frame_at: last?.received_at ?? null, last_kind: (last?.kind as FrameKind) ?? null, last_result: last?.result ?? null,
        last_snr: last?.snr ?? null, last_rssi: last?.rssi ?? null, last_hops: last?.hops ?? null,
        last_via_src: last?.via_src ?? null, last_gateway: last?.gateway_id ?? null, last_flags: last?.flags ?? null,
        last_battery: last?.battery ?? null, last_ok_at: ok?.received_at ?? null,
        frames_24h: day.length, rejected_24h: day.filter((f) => isRejected(f.result)).length,
        carried_24h: day.filter((f) => f.kind === 'carried').length,
      };
    });
  }

  frameRows(q: FrameQuery): MeshFrame[] {
    return this.frames.filter((f) => (!q.boatId || f.boat_id === q.boatId) && (q.src == null || f.src === q.src) &&
      (!q.kind || f.kind === q.kind) && (!q.gateway || f.gateway_id === q.gateway) && inVillage(q.village ?? null, f.village_id) &&
      (!q.rejectedOnly || isRejected(f.result))).slice(0, q.limit ?? 100);
  }

  unknown(hours: number, now = Date.now(), village: string | null = null): UnknownSource[] {
    const by = new Map<number, MeshFrame[]>();
    for (const f of this.frames) {
      if (f.boat_id || f.src == null || f.src >= 0xfff0 || now - Date.parse(f.received_at) > hours * 3600000) continue;
      if (this.boat(f.src) || !inVillage(village, f.village_id)) continue;
      by.set(f.src, [...(by.get(f.src) ?? []), f]);
    }
    return [...by.entries()].map(([src, fs]) => ({
      src, frames: fs.length, first_at: fs[fs.length - 1].received_at, last_at: fs[0].received_at,
      last_gateway: fs[0].gateway_id, last_snr: fs[0].snr, last_rssi: fs[0].rssi, last_flags: fs[0].flags, last_result: fs[0].result,
    }));
  }

  track(ids: string[] | null, from: number, to: number): LogPoint[] {
    const out: LogPoint[] = [];
    for (const b of this.boats) {
      if (!b.mesh_src_id || b.mode === 'none' || (ids && !ids.includes(b.id))) continue;
      const r = seeded(b.mesh_src_id);
      const end = b.lastHeardMinAgo ? Math.min(to, this.start - b.lastHeardMinAgo * 60000) : to;
      for (let t = from; t <= end; t += 600000) {
        // out from the harbour in the early morning, back in the evening
        const h = ((t / 3600000 + 5.5) % 24);
        const away = h > 4 && h < 18 ? Math.sin(((h - 4) / 14) * Math.PI) : 0;
        out.push({ boat_id: b.id, lat: 8.085 - away * (8.085 - b.lat) + (r() - 0.5) * 0.002,
          lon: 77.553 + away * (b.lon - 77.553) + (r() - 0.5) * 0.002, recorded_at: iso(t), battery_level: b.battery,
          speed: 3 + r() * 3, heading: r() * 360, mesh_hops: b.mode === 'carried' ? 1 : 0,
          via_mesh_src: b.mode === 'carried' ? b.via! : null, source: 'mesh' });
      }
    }
    return out.sort((a, b) => a.recorded_at.localeCompare(b.recorded_at));
  }
}

function rawHex(type: number, src: number, seq: number, len: number): string {
  const b = new Uint8Array(len);
  b[0] = 0xba; b[1] = 3; b[2] = type; b[3] = 0x0d; b[4] = src & 0xff; b[5] = src >> 8; b[6] = seq & 0xff; b[7] = seq >> 8;
  for (let i = 8; i < len; i++) b[i] = (i * 37 + src * 11 + seq) & 0xff;
  return Array.from(b, (x) => x.toString(16).padStart(2, '0')).join('');
}

let shared: DemoFleet | null = null;
/** One fleet per browser tab. Pass the same start as the server render so both draw the same data. */
export function demoFleet(start?: number): DemoFleet { return (shared ??= new DemoFleet(start)); }
export const minuteNow = () => Math.floor(Date.now() / 60000) * 60000;

/** An SOS event without the demo's own bookkeeping. */
function publicSos(e: SosEvent & { rows?: number }): SosEvent { const c = { ...e }; delete c.rows; return c; }

const publicKeys = (fleet: DemoFleet): GatewayKey[] => fleet.keys.map((k) => { const c: Partial<typeof k> = { ...k }; delete c.hash; return c as GatewayKey; });

const later = <T,>(v: T) => new Promise<T>((r) => setTimeout(() => r(v), 60));

const demoAdmins = (fleet: DemoFleet): Admin[] => fleet.people
  .filter((p) => p.role === 'land_admin' || p.role === 'super_admin')
  .map((p) => ({ ...p, role: p.role as Admin['role'], village_name: fleet.villages.find((v) => v.id === p.village_id)?.name ?? null }));

export function demoSnapshot(fleet: DemoFleet, key: string): unknown {
  const [k, arg] = [key.split(':')[0], key.slice(key.indexOf(':') + 1)];
  const now = fleet.start;
  switch (k) {
    case 'fleet': return fleet.fleetRows(now);
    case 'gateways': return structuredClone(fleet.gateways);
    case 'sos': return fleet.sos.slice(0, Number(arg) || 50).map(publicSos);
    case 'unknown': { const [h, v] = arg.split(':'); return fleet.unknown(Number(h) || 24, now, v || null); }
    case 'gatewayKeys': return publicKeys(fleet);
    case 'villages': return fleet.villages;
    case 'people': return fleet.people;
    case 'admins': return demoAdmins(fleet);
    case 'settings': return { ...fleet.settings };
    case 'me': return DEMO_ME;
    case 'frames': return fleet.frameRows(JSON.parse(arg || '{}'));
  }
  return undefined;
}

const DEMO_ME = { id: JOE, display_name: 'Joe', email: null, role: 'super_admin', village_id: null, village_name: null, is_admin: true };

export function demoSource(fleet = demoFleet()): Source {
  return {
    kind: 'demo',
    snapshot: (key) => demoSnapshot(fleet, key),
    whoami: () => later(DEMO_ME),
    fleet: () => later(fleet.fleetRows()),
    gateways: () => later(structuredClone(fleet.gateways)),
    frames: (q) => later(fleet.frameRows(q)),
    unknownSources: (h, village) => later(fleet.unknown(h, Date.now(), village ?? null)),
    sosFeed: (n) => later(fleet.sos.slice(0, n).map(publicSos)),
    async setSosAck(key, ack) {
      const e = fleet.sos.find((s) => s.event_key === key);
      if (e) {
        e.ack_status = ack; e.acked_at = iso(Date.now()); e.acked_by_name = 'Joe';
        if (ack === 2) e.status = 'resolved'; if (ack === 3) e.status = 'false_alarm';
      }
      fleet.notify('sos');
    },
    villages: () => later(fleet.villages),
    people: () => later(fleet.people),
    admins: () => later(demoAdmins(fleet)),
    async appointAdmin(email, villageId) {
      const p = fleet.people.find((x) => x.email?.toLowerCase() === email.trim().toLowerCase());
      if (!fleet.villages.some((v) => v.id === villageId)) throw new Error('pick_a_village');
      if (!p) throw new Error('no_such_person');
      if (p.role === 'super_admin') throw new Error('is_super_admin');
      Object.assign(p, { role: 'land_admin', village_id: villageId });
      fleet.notify('people');
    },
    async removeAdmin(id) {
      const p = fleet.people.find((x) => x.id === id && x.role === 'land_admin');
      if (!p) throw new Error('no_such_person');
      p.role = 'land_user';
      fleet.notify('people');
    },
    settings: () => later({ ...fleet.settings }),
    async saveSettings(s) { Object.assign(fleet.settings, s); fleet.notify('settings'); },
    async saveBoat(id, f) {
      if (!f.name?.trim()) throw new Error('name_required');
      let b = id ? fleet.boats.find((x) => x.id === id) : undefined;
      if (!b) {
        b = { ...makeBoats(Date.now())[10], id: `demo-${Date.now()}`, mesh_src_id: null, has_secret: false, provisioned_at: null,
              provisioned_by_name: null, firmware_version: null, created_at: iso(Date.now()), mode: 'none' };
        fleet.boats.push(b);
      }
      Object.assign(b, { ...f, registration_number: f.registration_number || null, device_id: f.device_id || null });
      fleet.notify('fleet');
      return b.id;
    },
    nextMeshSrc: async () => fleet.nextMeshId(),
    async provisionBoat(id, src, secretHex) {
      if (!/^[0-9a-f]{32}$/i.test(secretHex)) throw new Error('secret_must_be_32_hex_chars');
      const b = fleet.boats.find((x) => x.id === id);
      if (!b) throw new Error('boat_not_found');
      const s = src ?? fleet.nextMeshId();
      if (fleet.boats.some((x) => x.mesh_src_id === s && x.id !== id)) throw new Error('mesh_src_in_use');
      Object.assign(b, { mesh_src_id: s, has_secret: true, unpaired_at: null, provisioned_at: iso(Date.now()),
        provisioned_by_name: 'Joe', mode: 'direct', journey: true, gps: true, lastHeardMinAgo: undefined });
      fleet.notify('fleet');
      return s;
    },
    async unpairBoat(id) {
      const b = fleet.boats.find((x) => x.id === id);
      if (b) { b.has_secret = false; b.unpaired_at = iso(Date.now()); }
      fleet.notify('fleet');
    },
    async addGateway(id, f) {
      if (fleet.gateways.some((x) => x.id === id)) throw new Error('gateway_exists');
      await this.saveGateway(id, f);
    },
    gatewayKeys: () => later(publicKeys(fleet)),
    async addGatewayKey(id, hash, hint) {
      if (!fleet.gateways.some((x) => x.id === id)) throw new Error('gateway_not_found');
      if (!/^[0-9a-f]{64}$/.test(hash)) throw new Error('bad_key');
      const t = iso(Date.now());
      for (const k of fleet.keys) if (k.gateway_id === id && !k.first_used_at && !k.revoked_at) k.revoked_at = t;
      fleet.keys.unshift({ id: `key-${fleet.keys.length + 1}`, gateway_id: id, hash, hint, created_at: t, created_by_name: 'Joe',
        first_used_at: null, last_used_at: null, revoked_at: null });
      fleet.notify('gateways');
    },
    async cancelGatewayKeys(id) {
      const g = fleet.gateways.find((x) => x.id === id);
      if (!g) throw new Error('gateway_not_found');
      const t = iso(Date.now());
      for (const k of fleet.keys) if (k.gateway_id === id) k.revoked_at ??= t;
      Object.assign(g, { own_key_only: true, refused_at: t, refused_why: 'key_cancelled' });
      fleet.notify('gateways');
    },
    async saveGateway(id, f) {
      if (f.mesh_src != null) {
        if (f.mesh_src < GATEWAY_MIN || f.mesh_src > GATEWAY_MAX) throw new Error('bad_gateway_number');
        const other = fleet.gateways.find((x) => x.mesh_src === f.mesh_src && x.id !== id);
        if (other?.src_assigned) throw new Error(`gateway_number_in_use:${other.id}`);
        if (other) other.mesh_src = null;
      }
      let g = fleet.gateways.find((x) => x.id === id);
      if (!g) {
        g = { id, mesh_src: null, name: null, last_seen: null, frames_total: 0, lat: null, lon: null, village_id: null, notes: null,
              listener_version: null, config: null, stats: null, stats_at: null, spool_pending: null, uplink_failures: null, last_error: null,
              src_assigned: false, src_reported: null, own_key_only: false, last_auth: null, refused_at: null, refused_why: null };
        fleet.gateways.push(g);
      }
      Object.assign(g, f, 'mesh_src' in f ? { src_assigned: f.mesh_src != null } : {});
      fleet.notify('gateways');
    },
    boatLogs: (ids, from, to) => later(fleet.track(ids, from.getTime(), to.getTime())),
    subscribe(cb) { fleet.run(); return fleet.listen(cb); },
    async signOut() { /* nothing to sign out of */ },
  };
}

/** A pretend board on USB, for trying the provisioning flow in demo mode. */
export function demoBoard(initialId = 1): LineTransport & { label: string } {
  let id = initialId;
  let provisioned = false;
  const queue: string[] = [];
  return {
    label: 'Simulated board',
    async writeLine(line) {
      if (line === 'ID?') queue.push(`ID ${id}`);
      else if (line === 'STATUS?') {
        queue.push('[boat] gps: 9 sats');
        queue.push(`STATUS id=${id} fw=3.0.1 provisioned=${provisioned ? 1 : 0} fix=1 sats=9 bat=96 link=Alone journey=0`);
      } else if (line.startsWith('PROVISION ')) {
        const [, n, key] = line.split(' ');
        if (!/^\d+$/.test(n) || !/^[0-9a-f]{32}$/i.test(key ?? '')) queue.push('ERR bad id or key');
        else { id = Number(n); provisioned = true; queue.push('OK'); }
      } else queue.push('ERR unknown command');
    },
    async readLine() { await new Promise((r) => setTimeout(r, 120)); return queue.shift() ?? null; },
    async close() { /* nothing */ },
  };
}
