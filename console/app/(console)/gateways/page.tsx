'use client';
import { useMemo, useState } from 'react';
import { useData, useGateways, useLive } from '@/lib/data/context.tsx';
import { useVillages } from '@/lib/data/views.ts';
import { Q } from '@/lib/data/queries.ts';
import { friendlyError } from '@/lib/data/source.ts';
import { gatewayUp, ago } from '@/lib/status.ts';
import { DROP_LABEL, dropCause } from '@/lib/frames.ts';
import { clock, db } from '@/lib/format.ts';
import { Chip, ErrorNote, Loading, PageHead } from '@/components/ui.tsx';
import GatewayKeyPanel from '@/components/GatewayKey.tsx';
import { freeNumbers, gatewayNotes, hexNumber, idFor, sendsAt } from '@/lib/gateways.ts';
import { inVillage, NO_VILLAGE } from '@/lib/village.ts';
import type { Gateway, GatewayKey } from '@/lib/types.ts';

function uptime(s?: number) {
  if (s == null) return '—';
  const h = Math.floor(s / 3600), d = Math.floor(h / 24);
  return d ? `${d} d ${h % 24} h` : h ? `${h} h ${Math.floor((s % 3600) / 60)} min` : `${Math.floor(s / 60)} min`;
}

const num = (s: string) => (s.trim() === '' ? null : Number(s));
const badPlace = (lat: number | null, lon: number | null) =>
  (lat != null && (Number.isNaN(lat) || Math.abs(lat) > 90)) || (lon != null && (Number.isNaN(lon) || Math.abs(lon) > 180));

/** Adds a Pi (g null) or changes one. */
function GatewayForm({ g, all, onDone, onCancel }: { g: Gateway | null; all: Gateway[]; onDone: (id: string) => void; onCancel: () => void }) {
  const { source, village, now } = useData();
  const villages = useVillages();
  const [f, setF] = useState({ name: g?.name ?? '', id: '', lat: g?.lat?.toString() ?? '', lon: g?.lon?.toString() ?? '',
    village_id: g?.village_id ?? (village && village !== NO_VILLAGE ? village : ''), notes: g?.notes ?? '', src: g?.src_assigned && g.mesh_src != null ? String(g.mesh_src) : '' });
  const [err, setErr] = useState<string | null>(null);
  const [busy, setBusy] = useState(false);
  const lat = num(f.lat), lon = num(f.lon);
  const id = g?.id ?? (f.id.trim() || idFor(f.name, all.map((x) => x.id)));
  const free = freeNumbers(all, { id: g?.id, lat, lon }, now);
  const mine = [g?.mesh_src, g?.src_reported].filter((n): n is number => n != null && !free.includes(n));
  const numbers = [...free, ...(g?.src_assigned ? mine.slice(0, 1) : [])];
  // A new Pi gets the best number unless another is picked.
  const src = f.src ? Number(f.src) : g ? null : free[0] ?? null;

  const save = async (e: React.FormEvent) => {
    e.preventDefault();
    if (!g && !f.name.trim()) { setErr('The gateway needs a name.'); return; }
    if (badPlace(lat, lon)) { setErr('Latitude runs from −90 to 90 and longitude from −180 to 180.'); return; }
    setBusy(true); setErr(null);
    try {
      const out = { name: f.name.trim(), lat, lon, village_id: f.village_id || null, notes: f.notes.trim(), mesh_src: src };
      if (g) await source.saveGateway(g.id, out); else await source.addGateway(id, out);
      onDone(id);
    } catch (x) { setErr(friendlyError(x)); } finally { setBusy(false); }
  };
  return (
    <form className="stack" onSubmit={save} aria-label={g ? `Edit ${g.name ?? g.id}` : 'Add a gateway'}>
      <div className="grid2">
        <label className="field">Name<input value={f.name} onChange={(e) => setF({ ...f, name: e.target.value })} placeholder="e.g. Kovalam harbour" required={!g} autoComplete="off" /></label>
        <label className="field">Village
          <select value={f.village_id} onChange={(e) => setF({ ...f, village_id: e.target.value })}>
            <option value="">None</option>{villages.list.map((v) => <option key={v.id} value={v.id}>{v.name}</option>)}
          </select>
          <span className="hint">Its village admins see this gateway and the unregistered boards it hears.</span>
        </label>
        <label className="field">Latitude<input inputMode="decimal" value={f.lat} onChange={(e) => setF({ ...f, lat: e.target.value })} /></label>
        <label className="field">Longitude<input inputMode="decimal" value={f.lon} onChange={(e) => setF({ ...f, lon: e.target.value })} /></label>
        <label className="field">Number on the radio
          <select value={src == null ? '' : String(src)} onChange={(e) => setF({ ...f, src: e.target.value })}>
            {g ? <option value="">{g.src_reported != null ? `What the Pi is set to (${hexNumber(g.src_reported)})` : 'What the Pi is set to'}</option> : null}
            {numbers.map((n) => <option key={n} value={String(n)}>{hexNumber(n)}, sends in {sendsAt(n)}{n === free[0] ? ' (best here)' : ''}</option>)}
          </select>
          <span className="hint">Each gateway sends in its own second of every half minute. The best number shares that second with the gateway farthest away, so fill in the position first.</span>
        </label>
        {g ? null : <label className="field">Id<input className="mono" value={f.id} placeholder={id} onChange={(e) => setF({ ...f, id: e.target.value })} autoComplete="off" />
          <span className="hint">Letters, digits, dots, dashes. It can&apos;t be changed later.</span></label>}
      </div>
      <label className="field">Notes<textarea value={f.notes} onChange={(e) => setF({ ...f, notes: e.target.value })} /></label>
      {!g && !free.length ? <p className="notice">All 15 numbers are taken. Give one back first: edit a gateway that is gone and choose “What the Pi is set to”.</p> : null}
      {err ? <p className="banner error" role="alert">{err}</p> : null}
      <div className="row"><button className="btn primary" type="submit" disabled={busy}>{busy ? 'Saving…' : g ? 'Save' : 'Add and make its key'}</button><button className="btn" type="button" onClick={onCancel}>Cancel</button></div>
    </form>
  );
}

/** Which gateways still sign in with the one key they all share, and the switch that ends it. Super admins only. */
function SharedKey({ all, ready }: { all: Gateway[]; ready: boolean }) {
  const { settings, source, now } = useData();
  const [err, setErr] = useState<string | null>(null);
  const on = settings.mesh_shared_key;
  // Also one that is offline, and one that has not reported since keys came: all they have is the shared key.
  const still = all.filter((g) => g.last_seen != null && g.last_auth !== 'own' && !g.own_key_only);
  const name = (g: Gateway) => g.name ?? g.id;
  const set = async (v: boolean) => {
    const one = still.length === 1;
    const down = still.filter((g) => !gatewayUp(g, settings, now));
    if (!v && still.length && !window.confirm(`${still.map(name).join(', ')} ${one ? 'has' : 'have'} no key of ${one ? 'its' : 'their'} own and will be cut off: no positions and no SOS answers through ${one ? 'it' : 'them'}${down.length ? ` (${down.map(name).join(', ')} not heard just now, and turned away when back)` : ''}. Turn it off anyway?`)) return;
    setErr(null);
    try { await source.saveSettings({ mesh_shared_key: v }); } catch (x) { setErr(friendlyError(x)); }
  };
  return (
    <section className="card pad stack" aria-labelledby="shared-h">
      <div className="row between"><h2 id="shared-h">The shared key</h2><Chip tone={on ? (still.length ? 'warn' : 'mute') : 'ok'}>{on ? 'Accepted' : 'Turned off'}</Chip></div>
      <p className="muted">{on
        ? still.length ? `${still.map(name).join(', ')} still use${still.length === 1 ? 's' : ''} the one key every gateway had before. Give each its own key, then turn the shared one off: until then anyone who has it can report as a new gateway.`
          : 'Every gateway that reports has a key of its own. Turn the shared one off, or anyone who has it can report as a new gateway.'
        : 'Only gateways with a key of their own can report.'}</p>
      {err ? <p className="banner error" role="alert">{err}</p> : null}
      <div className="row"><button className="btn" type="button" disabled={on && !ready} onClick={() => set(!on)}>{on ? 'Turn the shared key off' : 'Accept the shared key again'}</button></div>
    </section>
  );
}

function GatewayCard({ g, all, keys, startWithKey, ready }: { g: Gateway; all: Gateway[]; keys: GatewayKey[]; startWithKey: boolean; ready: boolean }) {
  const { settings, now, me } = useData();
  const villages = useVillages();
  const [edit, setEdit] = useState(false);
  const notes = gatewayNotes(g, all, settings, now).filter((n) => n.id !== 'village' || me?.role === 'super_admin');
  const uses = g.src_reported ?? g.mesh_src;
  const up = gatewayUp(g, settings, now);
  const s = g.stats ?? {};
  const drops = [...(s.drops ?? [])].sort((a, z) => z.last_at - a.last_at);
  return (
    <section className="card pad stack" aria-labelledby={`gw-${g.id}`}>
      <div className="row between">
        <div><h2 id={`gw-${g.id}`}>{g.name ?? g.id}</h2><span className="muted small">{villages.nameOf(g.village_id) ?? 'No village'} · <span className="mono">{g.id}</span>{uses != null ? <> · number <span className="mono">{hexNumber(uses)}</span>, sends in {sendsAt(uses)}</> : null}</span></div>
        <div className="row" style={{ gap: 8 }}>
          <Chip tone={up ? 'ok' : g.last_seen ? 'bad' : 'mute'}>{up ? 'Up' : g.last_seen ? 'Down' : 'Not heard yet'}</Chip>
          {me?.role === 'super_admin' ? <button className="btn" type="button" onClick={() => setEdit((x) => !x)}>{edit ? 'Close' : 'Edit'}</button> : null}
        </div>
      </div>
      {!up && g.last_seen && !notes.some((n) => n.id === 'refused') ? <p className="notice">Not heard for {ago(g.last_seen, now).replace(' ago', '')}. The Pi, its packet forwarder or its internet is down, or its key is wrong (the Pi&apos;s log says so). Boats near only this gateway can&apos;t reach land; {g.spool_pending ? `${g.spool_pending} frames are waiting on the Pi and upload when it is back.` : 'nothing was waiting on the Pi when it was last heard.'}</p> : null}
      {notes.map((n) => <p key={n.id} className={n.tone === 'bad' ? 'banner error' : 'notice'} role={n.tone === 'bad' ? 'alert' : undefined}>{n.text}</p>)}
      {g.last_error ? <p className="banner error" role="status">Last upload error: {g.last_error}</p> : null}
      {edit ? <GatewayForm g={g} all={all} onDone={() => setEdit(false)} onCancel={() => setEdit(false)} /> : null}
      {me?.role === 'super_admin' ? <GatewayKeyPanel g={g} keys={keys} open={startWithKey} ready={ready} /> : null}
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
  const { me, village } = useData();
  const villages = useVillages();
  const { data, error, loading } = useGateways();
  const isSuper = me?.role === 'super_admin';
  const keys = useLive(isSuper ? Q.gatewayKeys : Q.noKeys);
  const [adding, setAdding] = useState(false);
  const [added, setAdded] = useState<string | null>(null);
  const all = useMemo(() => data ?? [], [data]);
  // Has the mesh-ingest that knows keys heard anyone yet? With no gateway running there is none to cut off.
  const ready = data !== undefined && (all.some((g) => g.last_auth) || !all.some((g) => g.last_seen));
  const shown = all.filter((g) => inVillage(village, g.village_id) || g.id === added);
  if (loading && !data) return <Loading what="gateways" />;
  return (
    <>
      <PageHead title="Gateways" sub={`${villages.shown}. Each Pi reports its health every minute.`}>
        {isSuper && !adding ? <button className="btn primary" type="button" onClick={() => setAdding(true)}>Add a gateway</button> : null}
      </PageHead>
      <ErrorNote error={error ?? keys.error} />
      {adding ? (
        <section className="card pad stack" aria-labelledby="add-gw">
          <h2 id="add-gw">Add a gateway</h2>
          <p className="muted">First its details, then a key made for it alone. Put that on the Pi with the listener (<span className="mono">gateway/pi-listener</span>, README) and it shows as up within a minute.</p>
          <GatewayForm g={null} all={all} onDone={(id) => { setAdded(id); setAdding(false); }} onCancel={() => setAdding(false)} />
        </section>
      ) : null}
      {[...shown].sort((a, z) => Number(z.id === added) - Number(a.id === added)).map((g) => (
        <GatewayCard key={g.id} g={g} all={all} keys={(keys.data ?? []).filter((k) => k.gateway_id === g.id)} startWithKey={g.id === added} ready={ready} />))}
      {!shown.length ? <div className="card empty">{all.length ? `No gateway in this village yet.` : isSuper ? 'No gateway has reported yet.' : 'Your village has no gateway yet, or a super admin has not set its village.'}</div> : null}
      {isSuper && data ? <SharedKey all={all} ready={ready} /> : null}
    </>
  );
}
