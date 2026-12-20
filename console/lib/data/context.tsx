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
import type { Me, Settings, Topic } from '../types.ts';

interface Ctx {
  source: Source;
  demo: boolean;
  now: number;
  settings: Settings;
  me: Me | null;
  bus: { on(cb: (t: Topic) => void): () => void; emit(t: Topic): void };
}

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

  const value = useMemo(() => ({ source, demo, now, settings, me, bus }), [source, demo, now, settings, me, bus]);
  return <DataCtx.Provider value={value}>{children}</DataCtx.Provider>;
}

export function useData(): Ctx {
  const c = useContext(DataCtx);
  if (!c) throw new Error('useData outside DataProvider');
  return c;
}

/** Live data for one query. */
export function useLive<T>(q: Query<T>): { data: T | undefined; error: string | null; reload: () => void; loading: boolean } {
  const { source, bus } = useData();
  const [data, setData] = useState<T | undefined>(() => source.snapshot?.(q.key) as T | undefined);
  const [error, setError] = useState<string | null>(null);
  const [loading, setLoading] = useState(data === undefined);
  const qRef = useRef(q);
  qRef.current = q;
  const gen = useRef(0);

  const reload = useCallback(() => {
    const my = ++gen.current;
    qRef.current.load(source).then((d) => {
      if (my !== gen.current) return;
      setData(d); setError(null); setLoading(false);
    }).catch((e) => { if (my === gen.current) { setError(friendlyError(e)); setLoading(false); } });
  }, [source]);

  const topics = q.topics.join(',');
  useEffect(() => {
    reload();
    let pending: ReturnType<typeof setTimeout> | null = null;
    const off = bus.on((t) => {
      if (!topics.split(',').includes(t)) return;
      pending ??= setTimeout(() => { pending = null; reload(); }, 400);     // batch bursts of changes
    });
    const poll = q.pollMs ? setInterval(reload, q.pollMs) : null;
    return () => { off(); if (poll) clearInterval(poll); if (pending) clearTimeout(pending); };
     
  }, [q.key, topics, q.pollMs, reload, bus]);

  return { data, error, reload, loading };
}

export const useFleet = () => useLive(Q.fleet);
export const useGateways = () => useLive(Q.gateways);
export const useSos = (n = 50) => useLive(Q.sos(n));
