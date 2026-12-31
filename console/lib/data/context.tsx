'use client';
// One data source for the whole console, plus hooks that keep each screen live:
// load once, refresh on realtime changes and on a slow poll as a fallback.
import { createContext, useCallback, useContext, useEffect, useMemo, useRef, useState } from 'react';
import type { Source } from './source.ts';
import { friendlyError } from './source.ts';
import { DemoFleet, demoFleet, demoSource, minuteNow } from './demo.ts';
import { supabaseSource } from './supabase.ts';
import { Q, type Query } from './queries.ts';
import { DEFAULT_SETTINGS } from '../types.ts';
import type { VillagePick } from '../village.ts';
import type { Me, Settings, Topic } from '../types.ts';

interface Ctx {
  source: Source;
  demo: boolean;
  now: number;
  settings: Settings;
  me: Me | null;
  /** What the village picker shows. Always null (everything they may see) for a village admin. */
  village: VillagePick;
  pickVillage: (v: VillagePick) => void;
  bus: { on(cb: (t: Topic) => void): () => void; emit(t: Topic): void };
}

const VILLAGE_KEY = 'boatnode.village';
const DataCtx = createContext<Ctx | null>(null);

function makeBus() {
  const ls = new Set<(t: Topic) => void>();
  return { on(cb: (t: Topic) => void) { ls.add(cb); return () => { ls.delete(cb); }; }, emit(t: Topic) { for (const l of ls) l(t); } };
}

export function DataProvider({ demo, children }: { demo: boolean; children: React.ReactNode }) {
  const [state] = useState(() => {
    const start = minuteNow();
    const source = demo
      ? demoSource(typeof window === 'undefined' ? new DemoFleet(start) : demoFleet(start))
      : supabaseSource();
    return { source, start };
  });
  const { source } = state;
  const [now, setNow] = useState(state.start);
  const bus = useMemo(() => makeBus(), []);
  const [settings, setSettings] = useState<Settings>(() => (source.snapshot?.('settings') as Settings) ?? DEFAULT_SETTINGS);
  const [me, setMe] = useState<Me | null>(() => (source.snapshot?.('me') as Me) ?? null);

  const [picked, setPicked] = useState<VillagePick>(null);
  // eslint-disable-next-line react-hooks/set-state-in-effect -- the server can't know what this browser last picked
  useEffect(() => { try { setPicked(localStorage.getItem(VILLAGE_KEY)); } catch { /* no storage */ } }, []);
  const pickVillage = useCallback((v: VillagePick) => {
    setPicked(v);
    try { if (v) localStorage.setItem(VILLAGE_KEY, v); else localStorage.removeItem(VILLAGE_KEY); } catch { /* not kept, then */ }
  }, []);
  const village = me?.role === 'super_admin' ? picked : null;

  useEffect(() => {
    // eslint-disable-next-line react-hooks/set-state-in-effect -- move from the render-time clock to the real one
    setNow(Date.now());
    const t = setInterval(() => setNow(Date.now()), 5000);
    return () => clearInterval(t);
  }, []);
  useEffect(() => source.subscribe((t) => bus.emit(t)), [source, bus]);
  useEffect(() => {
    let live = true;
    const load = () => {
      source.settings().then((s) => live && setSettings(s)).catch(() => {});
      source.whoami().then((m) => live && setMe(m)).catch(() => live && setMe({ id: null, display_name: null, email: null, role: null, village_id: null, village_name: null, is_admin: false }));
    };
    load();
    const off = bus.on((t) => { if (t === 'settings') load(); });
    return () => { live = false; off(); };
  }, [source, bus]);

  const value = useMemo(() => ({ source, demo, now, settings, me, village, pickVillage, bus }), [source, demo, now, settings, me, village, pickVillage, bus]);
  return <DataCtx.Provider value={value}>{children}</DataCtx.Provider>;
}

export function useData(): Ctx {
  const c = useContext(DataCtx);
  if (!c) throw new Error('useData outside DataProvider');
  return c;
}

const GIVE_UP_MS = 15000;

/** Live data for one query. While another question is being answered there is no data, never the last question's. */
export function useLive<T>(q: Query<T>): { data: T | undefined; error: string | null; reload: () => void; loading: boolean } {
  const { source, bus } = useData();
  const [got, setGot] = useState<{ key: string; data?: T; error: string | null }>(() => ({ key: q.key, data: source.snapshot?.(q.key) as T | undefined, error: null }));
  const qRef = useRef(q);
  qRef.current = q;
  // One load at a time for each question: changes that come meanwhile ask for one more after it. Dropping the load
  // under way instead would show nothing at all once packets come faster than answers.
  // One that gets no reply at all is given up after a while, or a dead connection would keep an SOS off the screen.
  const running = useRef<{ key: string; again: boolean; since: number } | null>(null);
  const live = useRef(true);

  const reload = useCallback(() => {
    const { key, load } = qRef.current;
    if (running.current?.key === key && Date.now() - running.current.since < GIVE_UP_MS) { running.current.again = true; return; }
    const mine = (running.current = { key, again: false, since: Date.now() });
    const done = (next: (old: { key: string; data?: T; error: string | null }) => { key: string; data?: T; error: string | null }) => {
      if (running.current !== mine) return;               // another question since
      running.current = null;
      if (!live.current) return;
      setGot(next);
      if (mine.again) reload();
    };
    load(source).then((data) => done(() => ({ key, data, error: null })))
      .catch((e) => done((old) => ({ key, data: old.key === key ? old.data : undefined, error: friendlyError(e) })));
  }, [source]);

  const topics = q.topics.join(',');
  useEffect(() => {
    live.current = true;
    reload();
    let pending: ReturnType<typeof setTimeout> | null = null;
    const off = bus.on((t) => {
      if (!topics.split(',').includes(t)) return;
      pending ??= setTimeout(() => { pending = null; reload(); }, 400);     // batch bursts of changes
    });
    const poll = q.pollMs ? setInterval(reload, q.pollMs) : null;
    return () => { live.current = false; off(); if (poll) clearInterval(poll); if (pending) clearTimeout(pending); };
  }, [q.key, topics, q.pollMs, reload, bus]);

  const mine = got.key === q.key;
  return { data: mine ? got.data : undefined, error: mine ? got.error : null, reload, loading: !mine || (got.data === undefined && got.error === null) };
}

export const useFleet = () => useLive(Q.fleet);
export const useGateways = () => useLive(Q.gateways);        // every one the user may see; pick with inVillage
export const useSos = (n = 50) => useLive(Q.sos(n));
