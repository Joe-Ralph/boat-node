// Every read the screens make: a cache key, how to load it, and which changes refresh it.
import type { Source } from './source.ts';
import type { FrameQuery, GatewayKey, Topic } from '../types.ts';

export interface Query<T> { key: string; load: (s: Source) => Promise<T>; topics: Topic[]; pollMs?: number }

export const Q = {
  me: { key: 'me', load: (s: Source) => s.whoami(), topics: [] as Topic[] },
  settings: { key: 'settings', load: (s: Source) => s.settings(), topics: ['settings'] as Topic[] },
  fleet: { key: 'fleet', load: (s: Source) => s.fleet(), topics: ['fleet', 'frames'] as Topic[], pollMs: 20000 },
  gateways: { key: 'gateways', load: (s: Source) => s.gateways(), topics: ['gateways'] as Topic[], pollMs: 20000 },
  villages: { key: 'villages', load: (s: Source) => s.villages(), topics: [] as Topic[] },
  people: { key: 'people', load: (s: Source) => s.people(), topics: ['people'] as Topic[] },
  admins: { key: 'admins', load: (s: Source) => s.admins(), topics: ['people'] as Topic[] },
  sos: (n = 50) => ({ key: `sos:${n}`, load: (s: Source) => s.sosFeed(n), topics: ['sos'] as Topic[], pollMs: 15000 }),
  noKeys: { key: 'noKeys', load: async () => [] as GatewayKey[], topics: [] as Topic[] },      // village admins may not ask
  gatewayKeys: { key: 'gatewayKeys', load: (s: Source) => s.gatewayKeys(), topics: ['gateways'] as Topic[] },
  unknown: (h = 24, village: string | null = null) => ({ key: `unknown:${h}:${village ?? ''}`, load: (s: Source) => s.unknownSources(h, village), topics: ['frames'] as Topic[], pollMs: 30000 }),
  frames: (q: FrameQuery) => ({ key: `frames:${JSON.stringify(q)}`, load: (s: Source) => s.frames(q), topics: ['frames'] as Topic[], pollMs: 15000 }),
};
