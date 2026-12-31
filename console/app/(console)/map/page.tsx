'use client';
import { Suspense, useEffect, useMemo, useRef, useState } from 'react';
import { useSearchParams } from 'next/navigation';
import { useData, useGateways } from '@/lib/data/context.tsx';
import { useFleetView } from '@/lib/data/views.ts';
import { friendlyError } from '@/lib/data/source.ts';
import { boatState } from '@/lib/status.ts';
import { clock, dayMonth } from '@/lib/format.ts';
import FleetMap, { STATE_COLOR, mapBoats, mapGateways, type MapBoat, type MapTrail } from '@/components/FleetMap.tsx';
import { inVillage } from '@/lib/village.ts';
import { ErrorNote, PageHead } from '@/components/ui.tsx';
import type { LogPoint } from '@/lib/types.ts';

const PALETTE = ['#0B5CAD', '#7A3E9D', '#1E8F55', '#C2410C', '#0E7490', '#A16207', '#BE185D', '#4D7C0F'];
const local = (t: number) => { const d = new Date(t - new Date(t).getTimezoneOffset() * 60000); return d.toISOString().slice(0, 16); };

function MapPage() {
  const params = useSearchParams();
  const { settings, now, source, village, me } = useData();
  const v = useFleetView();
  const gws = useGateways();
  const [links, setLinks] = useState(true);
  const [labels, setLabels] = useState(false);
  const [boat, setBoat] = useState(params.get('boat') ?? '');
  const [from, setFrom] = useState(() => local(now - 6 * 3600000));
  const [to, setTo] = useState(() => local(now));
  const [track, setTrack] = useState<LogPoint[] | null>(null);
  const [at, setAt] = useState<number | null>(null);
  const [busy, setBusy] = useState(false);
  const [err, setErr] = useState<string | null>(null);

  const asked = useRef(0);                               // the newest history asked for; an older answer is dropped
  const load = async (id = boat, f = from, t = to) => {
    const a = new Date(f), b = new Date(t);
    if (!(a < b)) { setErr('Pick a start before the end.'); return; }
    const mine = ++asked.current;
    setBusy(true); setErr(null);
    try {
      const pts = await source.boatLogs(id ? [id] : village ? v.boats.map((x) => x.id) : null, a, b);
      if (mine !== asked.current) return;
      setTrack(pts); setAt(pts.length ? Date.parse(pts[pts.length - 1].recorded_at) : null);
    } catch (e) { if (mine === asked.current) setErr(friendlyError(e)); } finally { if (mine === asked.current) setBusy(false); }
  };
  // Another village picked: its boats, not the last one's track.
  const trackOf = useRef(village), known = useRef(!!me);
  useEffect(() => {
    if (!known.current) { known.current = !!me; trackOf.current = village; return; }     // still finding out who this is and which village they had
    if (trackOf.current === village) return;
    trackOf.current = village; asked.current++;
    setBoat(''); setTrack(null); setAt(null); setBusy(false);
  }, [village, me]);
  // Arriving from a boat page shows that boat's last 24 hours.
  useEffect(() => {
    const id = params.get('boat');
    if (!id) return;
    const f = local(Date.now() - 24 * 3600000), t = local(Date.now());
     
    setFrom(f); setTo(t); void load(id, f, t);
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);

  const shown = useMemo(() => {
    const gateways = mapGateways((gws.data ?? []).filter((g) => inVillage(village, g.village_id)), settings, now);
    if (!track) return { boats: mapBoats(v.withSos, settings, now, v.sosBoats), gateways, trails: undefined as MapTrail[] | undefined, range: null };
    const byBoat = new Map<string, LogPoint[]>();
    for (const p of track) (byBoat.get(p.boat_id) ?? byBoat.set(p.boat_id, []).get(p.boat_id)!).push(p);
    const ids = [...byBoat.keys()];
    const color = (id: string) => PALETTE[ids.indexOf(id) % PALETTE.length];
    const trails: MapTrail[] = []; const boats: MapBoat[] = [];
    const times = track.map((p) => Date.parse(p.recorded_at));
    const t = at ?? Math.max(...times);
    for (const [id, pts] of byBoat) {
      pts.sort((a, z) => a.recorded_at.localeCompare(z.recorded_at));
      const upto = pts.filter((p) => Date.parse(p.recorded_at) <= t);
      trails.push({ id, color: color(id), points: upto.map((p) => [p.lat, p.lon]) });
      const last = upto[upto.length - 1];
      const b = v.all.find((x) => x.id === id);
      if (last) boats.push({ id, name: b?.name ?? 'boat', lat: last.lat, lon: last.lon, color: color(id), sos: false, src: b?.mesh_src_id ?? null,
        viaSrc: null, note: `${clock(last.recorded_at)}${last.via_mesh_src != null ? ', carried' : ''}` });
    }
    return { boats, gateways, trails, range: times.length ? [Math.min(...times), Math.max(...times)] as [number, number] : null };
  }, [track, at, v, gws.data, settings, now, village]);

  const counts = useMemo(() => {
    const c: Record<string, number> = {};
    for (const b of v.withSos) { const s = boatState(b, settings, now, v.sosBoats); c[s] = (c[s] ?? 0) + 1; }
    return c;
  }, [v, settings, now]);

  return (
    <>
      <PageHead title="Map" sub={track ? `History: ${track.length} positions` : 'Live positions. A dashed line joins a boat to the neighbour that carried its last position.'} />
      <ErrorNote error={err} />
      {!track ? (
        <div className="row between">
          <div className="legend">
            <span><span className="dot" style={{ background: STATE_COLOR.online }} />Online {counts.online ?? 0}</span>
            <span><span className="dot" style={{ background: STATE_COLOR.stale }} />Stale or journey off {(counts.stale ?? 0)}</span>
            <span><span className="dot" style={{ background: STATE_COLOR.offline }} />Offline {(counts.offline ?? 0) + (counts.never ?? 0)}</span>
            <span><span className="dot" style={{ background: STATE_COLOR.sos }} />SOS {counts.sos ?? 0}</span>
            <span><span className="dot" style={{ background: '#0F2235', borderRadius: 2 }} />Gateway</span>
          </div>
          <div className="row" style={{ gap: 14 }}>
            <label className="row" style={{ gap: 6 }}><input type="checkbox" checked={links} onChange={(e) => setLinks(e.target.checked)} /> Carried links</label>
            <label className="row" style={{ gap: 6 }}><input type="checkbox" checked={labels} onChange={(e) => setLabels(e.target.checked)} /> Names</label>
          </div>
        </div>
      ) : null}
      <FleetMap boats={shown.boats} gateways={shown.gateways} trails={shown.trails} showLinks={!track && links} labels={labels || !!track} />

      <section className="card pad stack" aria-labelledby="hist-h">
        <h2 id="hist-h">History</h2>
        <form className="row" onSubmit={(e) => { e.preventDefault(); void load(); }}>
          <label className="field" style={{ minWidth: 200 }}>Boat
            <select value={boat} onChange={(e) => setBoat(e.target.value)}>
              <option value="">Every boat</option>
              {[...v.boats].sort((a, z) => a.name.localeCompare(z.name)).map((b) => <option key={b.id} value={b.id}>{b.name}</option>)}
            </select>
          </label>
          <label className="field">From<input type="datetime-local" value={from} onChange={(e) => setFrom(e.target.value)} /></label>
          <label className="field">To<input type="datetime-local" value={to} onChange={(e) => setTo(e.target.value)} /></label>
          <button className="btn primary" type="submit" disabled={busy} style={{ alignSelf: 'flex-end' }}>{busy ? 'Loading…' : 'Show history'}</button>
          {track ? <button className="btn" type="button" style={{ alignSelf: 'flex-end' }} onClick={() => { setTrack(null); setAt(null); }}>Back to live</button> : null}
        </form>
        {track && shown.range ? (
          <label className="field">Replay to {at ? `${dayMonth(at)} ${clock(at)}` : ''}
            <input type="range" min={shown.range[0]} max={shown.range[1]} step={60000} value={at ?? shown.range[1]}
                   onChange={(e) => setAt(Number(e.target.value))} />
          </label>
        ) : track ? <p className="muted">No positions kept for that boat and time. Positions are only kept while the journey is on.</p> : (
          <p className="muted small">Up to 31 days at a time. Only positions sent with the journey on are kept.</p>
        )}
      </section>
    </>
  );
}

export default function Page() { return <Suspense fallback={null}><MapPage /></Suspense>; }
