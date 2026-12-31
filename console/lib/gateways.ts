// Numbers, turns and keys of the gateway Pis. Pure, so it is unit-tested.
import { gatewayUp, minutesSince, ago } from './status.ts';
import type { Tone } from './frames.ts';
import type { Gateway, Settings } from './types.ts';

// firmware/src/mesh/constants.h and slots.h: land's numbers, and the turn on the radio that comes with each
export const GATEWAY_MIN = 0xfff0, GATEWAY_MAX = 0xfffe, LAND_TURNS = 4;
/** Two Pis with one turn that are closer than this can reach the same boats and drown each other's beacons there. */
export const SAME_TURN_KM = 30;

export const turnOf = (src: number) => (src - GATEWAY_MIN) % LAND_TURNS;
export const hexNumber = (src: number) => `0x${src.toString(16).toUpperCase()}`;
/** Where in each half minute a Pi with this number sends. */
export const sendsAt = (src: number) => (turnOf(src) ? `second ${30 - turnOf(src)}` : 'the first second');

type Placed = Pick<Gateway, 'lat' | 'lon'>;
export function distanceKm(a: Placed, b: Placed): number | null {
  if (a.lat == null || a.lon == null || b.lat == null || b.lon == null) return null;
  const r = Math.PI / 180, x = (b.lon - a.lon) * r * Math.cos(((a.lat + b.lat) / 2) * r), y = (b.lat - a.lat) * r;
  return Math.hypot(x, y) * 6371;
}

/** A number chosen here is that Pi's until it is given back. One that a Pi merely uses is free again a week after it was last heard. */
const numbersOf = (g: Gateway, now: number) => [g.src_assigned ? g.mesh_src : null, ...((minutesSince(g.last_seen, now) ?? Infinity) < 7 * 24 * 60 ? [g.mesh_src, g.src_reported] : [])]
  .filter((n): n is number => n != null);

/** Numbers no other Pi has, the best first: the one whose turn is used farthest away. A Pi with no position counts as near. */
export function freeNumbers(all: Gateway[], me: Placed & { id?: string }, now: number): number[] {
  const others = all.filter((g) => g.id !== me.id);
  const taken = new Set(others.flatMap((g) => numbersOf(g, now)));
  const room = (n: number) => Math.min(Infinity, ...others.filter((g) => numbersOf(g, now).some((m) => turnOf(m) === turnOf(n)))
    .map((g) => distanceKm(me, g) ?? 0));
  const out: number[] = [];
  for (let n = GATEWAY_MIN; n <= GATEWAY_MAX; n++) if (!taken.has(n)) out.push(n);
  return out.map((n) => ({ n, r: room(n) })).sort((a, z) => (a.r === z.r ? a.n - z.n : z.r - a.r)).map((x) => x.n);
}

export interface GatewayNote { id: string; tone: Tone; text: string }

/** What is wrong with this Pi's number, key or village, worst first. */
export function gatewayNotes(g: Gateway, all: Gateway[], s: Settings, now: number): GatewayNote[] {
  const out: GatewayNote[] = [];
  const add = (id: string, tone: Tone, text: string) => out.push({ id, tone, text });
  const name = (x: Gateway) => x.name ?? x.id;

  const refused = minutesSince(g.refused_at, now);
  if (refused != null && refused < 24 * 60) {
    const since = g.last_seen == null ? Infinity : Date.parse(g.refused_at!) - Date.parse(g.last_seen);
    // Cancelled just now it still shows as up. Another Pi with an old key is turned away while this one goes on reporting.
    if (since > 0 && (!gatewayUp(g, s, now) || (g.refused_why === 'key_cancelled' && since > 30000))) {
      const why = { key_cancelled: 'its key was cancelled or replaced', has_own_key: 'it still sends the shared key, but this Pi has a key of its own',
                    shared_key_off: 'the shared key is turned off and it has no key of its own' }[g.refused_why ?? ''] ?? 'its key is wrong';
      add('refused', 'bad', `Land turned it away ${ago(g.refused_at, now)}: ${why}. What it hears waits on the Pi, and no SOS gets an answer through it. Make a new key and put it on the Pi.`);
    } else if (g.last_auth === 'own') {
      add('impostor', 'warn', `Something else tried to report as this Pi ${ago(g.refused_at, now)}, with ${g.refused_why === 'has_own_key' ? 'the shared key' : 'an old key'}. It was turned away. Perhaps a second Pi has the same settings.`);
    }
  }

  const uses = g.src_reported ?? g.mesh_src;
  const recent = all.filter((o) => o.id !== g.id && (minutesSince(o.last_seen, now) ?? Infinity) < 24 * 60);
  if (uses != null && (g.last_seen == null || minutesSince(g.last_seen, now)! < 24 * 60)) {
    const twin = recent.find((o) => (o.src_reported ?? o.mesh_src) === uses);
    const near = recent.map((o) => ({ o, n: o.src_reported ?? o.mesh_src, km: distanceKm(g, o) }))
      .find((x) => x.n != null && x.n !== uses && turnOf(x.n) === turnOf(uses) && x.km != null && x.km < SAME_TURN_KM);
    if (twin) add('twin', 'bad', `It uses the same number, ${hexNumber(uses)}, as ${name(twin)}. Boats that hear both lose their beacons. Choose another number for one of them.`);
    else if (near) add('turn', 'warn', `It sends at the same moment as ${name(near.o)}, ${Math.round(near.km!)} km away. Boats between them lose beacons. Choose another number for one of them if one is free.`);
    if (g.src_assigned && g.mesh_src != null && g.src_reported != null && g.src_reported !== g.mesh_src) {
      add('number', 'warn', `It uses number ${hexNumber(g.src_reported)}, not ${hexNumber(g.mesh_src)} as chosen here. With a key of its own it takes the chosen one by itself (listener 0.4.0); else set BOATNODE_GATEWAY_SRC on the Pi.`);
    }
  }
  if (g.village_id == null) add('village', 'mute', 'No village set, so only super admins see it.');
  return out;
}

/** 'Kovalam harbour' -> 'kovalam-harbour', made different from ids that exist. */
export function idFor(name: string, taken: string[]): string {
  const base = name.toLowerCase().normalize('NFKD').replace(/[^a-z0-9]+/g, '-').replace(/^-+|-+$/g, '').slice(0, 40) || 'gateway';
  if (!taken.includes(base)) return base;
  for (let i = 2; ; i++) if (!taken.includes(`${base}-${i}`)) return `${base}-${i}`;
}

/** 192 random bits, in the shape mesh-ingest knows. */
export function newGatewayKey(): string {
  return `bng_${Array.from(crypto.getRandomValues(new Uint8Array(24)), (b) => b.toString(16).padStart(2, '0')).join('')}`;
}

/** What the database keeps in place of the key. */
export async function keyHash(key: string): Promise<string> {
  if (!crypto.subtle) throw new Error('Open the console over https to make a key.');
  const h = new Uint8Array(await crypto.subtle.digest('SHA-256', new TextEncoder().encode(key)));
  return Array.from(h, (b) => b.toString(16).padStart(2, '0')).join('');
}

/** The lines for /etc/boatnode-gateway.env. */
export const envLines = (id: string, key: string, src: number | null) =>
  [`BOATNODE_GATEWAY_ID=${id}`, `BOATNODE_GATEWAY_TOKEN=${key}`, ...(src != null ? [`BOATNODE_GATEWAY_SRC=${hexNumber(src)}`] : [])].join('\n');
