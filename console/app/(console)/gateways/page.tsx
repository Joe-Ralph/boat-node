'use client';
import { useState } from 'react';
import { useData, useGateways, useLive } from '@/lib/data/context.tsx';
import { Q } from '@/lib/data/queries.ts';
import { friendlyError } from '@/lib/data/source.ts';
import { gatewayUp, ago } from '@/lib/status.ts';
import { DROP_LABEL, dropCause, meshId } from '@/lib/frames.ts';
import { clock, db } from '@/lib/format.ts';
import { Chip, ErrorNote, Loading, PageHead } from '@/components/ui.tsx';
import type { Gateway } from '@/lib/types.ts';

function uptime(s?: number) {
  if (s == null) return '—';
  const h = Math.floor(s / 3600), d = Math.floor(h / 24);
  return d ? `${d} d ${h % 24} h` : h ? `${h} h ${Math.floor((s % 3600) / 60)} min` : `${Math.floor(s / 60)} min`;
}

function GatewayEdit({ g, onDone }: { g: Gateway; onDone: () => void }) {
  const { source } = useData();
  const villages = useLive(Q.villages);
  const [f, setF] = useState({ name: g.name ?? '', lat: g.lat?.toString() ?? '', lon: g.lon?.toString() ?? '', village_id: g.village_id ?? '', notes: g.notes ?? '' });
  const [err, setErr] = useState<string | null>(null);
  const num = (s: string) => (s.trim() === '' ? null : Number(s));
  const save = async (e: React.FormEvent) => {
    e.preventDefault();
    const lat = num(f.lat), lon = num(f.lon);
    if ((lat != null && (Number.isNaN(lat) || lat < -90 || lat > 90)) || (lon != null && (Number.isNaN(lon) || lon < -180 || lon > 180))) {
      setErr('Latitude runs from −90 to 90 and longitude from −180 to 180.'); return;
    }
    try { await source.saveGateway(g.id, { name: f.name.trim(), lat, lon, village_id: f.village_id || null, notes: f.notes.trim() }); onDone(); }
    catch (x) { setErr(friendlyError(x)); }
  };
  return (
    <form className="stack" onSubmit={save} aria-label={`Edit ${g.name ?? g.id}`}>
      <div className="grid2">
        <label className="field">Name<input value={f.name} onChange={(e) => setF({ ...f, name: e.target.value })} /></label>
        <label className="field">Village
          <select value={f.village_id} onChange={(e) => setF({ ...f, village_id: e.target.value })}>
            <option value="">None</option>{(villages.data ?? []).map((v) => <option key={v.id} value={v.id}>{v.name}</option>)}
          </select>
        </label>
        <label className="field">Latitude<input inputMode="decimal" value={f.lat} onChange={(e) => setF({ ...f, lat: e.target.value })} /></label>
        <label className="field">Longitude<input inputMode="decimal" value={f.lon} onChange={(e) => setF({ ...f, lon: e.target.value })} /></label>
      </div>
      <label className="field">Notes<textarea value={f.notes} onChange={(e) => setF({ ...f, notes: e.target.value })} /></label>
      {err ? <p className="banner error" role="alert">{err}</p> : null}
      <div className="row"><button className="btn primary" type="submit">Save</button><button className="btn" type="button" onClick={onDone}>Cancel</button></div>
    </form>
  );
}

function GatewayCard({ g }: { g: Gateway }) {
  const { settings, now, me } = useData();
  const [edit, setEdit] = useState(false);
  const up = gatewayUp(g, settings, now);
  const s = g.stats ?? {};
  const drops = [...(s.drops ?? [])].sort((a, z) => z.last_at - a.last_at);
  return (
    <section className="card pad stack" aria-labelledby={`gw-${g.id}`}>
      <div className="row between">
        <div><h2 id={`gw-${g.id}`}>{g.name ?? g.id}</h2><span className="muted small mono">{g.id} · mesh id {meshId(g.mesh_src)}</span></div>
        <div className="row" style={{ gap: 8 }}>
          <Chip tone={up ? 'ok' : 'bad'}>{up ? 'Up' : 'Down'}</Chip>
          {me?.role === 'super_admin' ? <button className="btn" type="button" onClick={() => setEdit((x) => !x)}>{edit ? 'Close' : 'Edit'}</button> : null}
        </div>
      </div>
      {!up ? <p className="notice">Not heard for {ago(g.last_seen, now).replace(' ago', '')}. The Pi, its packet forwarder or its internet is down. Boats near only this gateway can&apos;t reach land; {g.spool_pending ? `${g.spool_pending} frames are waiting on the Pi and upload when it is back.` : 'nothing is waiting on the Pi.'}</p> : null}
      {g.last_error ? <p className="banner error" role="status">Last upload error: {g.last_error}</p> : null}
      {edit ? <GatewayEdit g={g} onDone={() => setEdit(false)} /> : null}
      <dl className="facts">
        <div><dt>Last heard</dt><dd>{ago(g.last_seen, now)}</dd></div>
        <div><dt>Listener</dt><dd>{g.listener_version ?? s.version ?? '—'} · up {uptime(s.uptime_s)}</dd></div>
        <div><dt>Radio</dt><dd>{g.config?.freq_mhz ? `${g.config.freq_mhz} MHz ${g.config.datr ?? ''}` : '—'}</dd></div>
        <div><dt>Frames to land, total</dt><dd>{g.frames_total}</dd></div>
        <div><dt>Heard · duplicates · dropped</dt><dd>{s.rx ?? '—'} · {s.rx_dup ?? '—'} · {s.rx_bad ?? '—'}</dd></div>
        <div><dt>Beacons · answers sent</dt><dd>{s.beacons ?? '—'} · {s.tx_sent ?? '—'}{s.tx_refused ? ` (${s.tx_refused} refused)` : ''}</dd></div>
        <div><dt>Waiting to upload</dt><dd>{g.spool_pending ?? 0}</dd></div>
        <div><dt>Upload failures</dt><dd>{g.uplink_failures ?? 0} now{s.uplink_failures_total ? `, ${s.uplink_failures_total} since start` : ''}</dd></div>
        {g.notes ? <div style={{ gridColumn: '1 / -1' }}><dt>Notes</dt><dd>{g.notes}</dd></div> : null}
      </dl>
      {s.last_tx_error ? <p className="notice">Last answer the radio refused: {s.last_tx_error}</p> : null}
      <h3>Packets the gateway heard but dropped</h3>
      {drops.length ? (
        <div className="tablebox"><table className="t">
          <thead><tr><th>Why</th><th>Channel</th><th>Count</th><th>Last</th><th>SNR / RSSI</th><th>Likely cause</th></tr></thead>
          <tbody>{drops.map((d, i) => (
            <tr key={i}>
              <td>{DROP_LABEL[d.reason] ?? d.reason}</td><td className="mono">{d.freq} MHz {d.datr}</td><td>{d.count}</td>
              <td>{clock(d.last_at * 1000)}</td><td className="mono">{db(d.snr)} / {d.rssi}</td><td>{dropCause(d.reason, d.datr)}</td>
            </tr>))}
          </tbody>
        </table></div>
      ) : <p className="muted">None. Every packet it heard was a BoatNode frame on the right channel.</p>}
      {g.stats_at ? <p className="muted small">Health reported {ago(g.stats_at, now)}.</p> : null}
    </section>
  );
}

export default function Gateways() {
  const { data, error, loading } = useGateways();
  if (loading && !data) return <Loading what="gateways" />;
  return (
    <>
      <PageHead title="Gateways" sub="Each Pi listener reports its health every minute." />
      <ErrorNote error={error} />
      {(data ?? []).map((g) => <GatewayCard key={g.id} g={g} />)}
      {!data?.length ? <div className="card empty">No gateway has reported yet.</div> : null}
      <section className="card pad stack" aria-labelledby="add-gw">
        <h2 id="add-gw">Adding a gateway</h2>
        <p className="muted">Install the Pi listener (<span className="mono">gateway/pi-listener</span>) with its gateway token. It appears here by itself within a minute of starting; then set its name and position with Edit.</p>
      </section>
    </>
  );
}
