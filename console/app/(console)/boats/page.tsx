'use client';
import Link from 'next/link';
import { useMemo, useState } from 'react';
import { useData, useLive } from '@/lib/data/context.tsx';
import { useFleetView, useVillages } from '@/lib/data/views.ts';
import { Q } from '@/lib/data/queries.ts';
import { boatState, ago, pathText, STATE_LABEL, type BoatState } from '@/lib/status.ts';
import { meshId } from '@/lib/frames.ts';
import { pct, db } from '@/lib/format.ts';
import { Chip, ErrorNote, Loading, PageHead, StateChip } from '@/components/ui.tsx';

const FILTERS: { id: 'all' | BoatState | 'problem'; label: string }[] = [
  { id: 'all', label: 'All' }, { id: 'online', label: 'Online' }, { id: 'problem', label: 'Not heard' }, { id: 'not_provisioned', label: 'Not provisioned' },
];

export default function Boats() {
  const { settings, now, village } = useData();
  const villages = useVillages();
  const v = useFleetView();
  const unknown = useLive(Q.unknown(24, village));
  const [q, setQ] = useState('');
  const [filter, setFilter] = useState<(typeof FILTERS)[number]['id']>('all');

  const rows = useMemo(() => {
    const needle = q.trim().toLowerCase();
    return v.boats.map((b) => ({ b, st: boatState(b, settings, now, v.sosBoats) }))
      .filter(({ b }) => !needle || [b.name, b.registration_number, b.device_id, b.board_serial, b.owner_name, b.village_name, String(b.mesh_src_id ?? '')]
        .some((x) => x?.toLowerCase().includes(needle)))
      .filter(({ st }) => filter === 'all' || (filter === 'problem' ? ['stale', 'offline', 'never'].includes(st) : st === filter))
      .sort((a, z) => order(a.st) - order(z.st) || a.b.name.localeCompare(z.b.name));
  }, [v, settings, now, q, filter]);

  if (v.loading && !v.boats.length) return <Loading what="boats" />;
  return (
    <>
      <PageHead title="Boats" sub={`${villages.shown}: ${v.boats.length} registered`}>
        <Link className="btn primary" href="/boats/new">Add a boat</Link>
      </PageHead>
      <ErrorNote error={v.error} />
      <div className="row">
        <label className="sr-only" htmlFor="boat-q">Search boats</label>
        <input id="boat-q" className="input" style={{ flex: '1 1 260px', maxWidth: 420 }} placeholder="Search name, registration, mesh id, owner"
               value={q} onChange={(e) => setQ(e.target.value)} />
        <div className="row" role="group" aria-label="Filter boats" style={{ gap: 6 }}>
          {FILTERS.map((f) => (
            <button key={f.id} type="button" className={`btn${filter === f.id ? ' on' : ''}`} aria-pressed={filter === f.id} onClick={() => setFilter(f.id)}>{f.label}</button>
          ))}
        </div>
      </div>

      <section className="card only-wide" aria-label="Boats">
        <div className="tablebox">
          <table className="t">
            <thead><tr><th>Boat</th><th>Mesh id</th><th>Village · owner</th><th>Status</th><th>Last heard</th><th>Path</th><th>SNR</th><th>Battery</th><th>24 h</th></tr></thead>
            <tbody>
              {rows.map(({ b, st }) => (
                <tr key={b.id}>
                  <td><Link href={`/boats/${b.id}`}><b>{b.name}</b></Link><span className="sub">{b.registration_number ?? 'no registration'}</span></td>
                  <td className="mono">{b.mesh_src_id != null ? meshId(b.mesh_src_id) : '—'}</td>
                  <td>{b.village_name ?? '—'}<span className="sub">{b.owner_name ?? 'no owner'}</span></td>
                  <td><StateChip state={st} /></td>
                  <td>{ago(b.last_frame_at, now)}</td>
                  <td>{pathText(b, v.nameOf)}</td>
                  <td className="mono">{db(b.last_snr)}</td>
                  <td>{pct(b.last_battery ?? b.live_battery)}</td>
                  <td>{b.frames_24h}{b.rejected_24h ? <> · <span style={{ color: 'var(--bad)' }}>{b.rejected_24h} not stored</span></> : null}</td>
                </tr>
              ))}
            </tbody>
          </table>
          {!rows.length ? <div className="empty">No boats match.</div> : null}
        </div>
      </section>
      <section className="only-narrow" aria-label="Boats">
        {rows.map(({ b, st }) => (
          <Link key={b.id} href={`/boats/${b.id}`} className="card boatcard">
            <span className="row between"><b>{b.name}</b><StateChip state={st} /></span>
            <span className="muted small">{b.registration_number ?? 'no registration'} · {b.mesh_src_id ?? 'no mesh id'}</span>
            <span className="small">{ago(b.last_frame_at, now)} · {pathText(b, v.nameOf)} · {pct(b.last_battery ?? b.live_battery)}</span>
          </Link>
        ))}
        {!rows.length ? <div className="empty">No boats match.</div> : null}
      </section>

      <section className="card pad stack" aria-labelledby="unk-h">
        <h2 id="unk-h">Boards land hears but doesn&apos;t know</h2>
        <p className="muted">A board sending with a mesh id no boat has. Register it if it is yours; a neighbour&apos;s board or a test board can be left alone.</p>
        {(unknown.data ?? []).length ? (
          <div className="tablebox"><table className="t">
            <thead><tr><th>Mesh id</th><th>Frames, 24 h</th><th>Last heard</th><th>Gateway</th><th>SNR</th><th /></tr></thead>
            <tbody>{(unknown.data ?? []).map((u) => (
              <tr key={u.src}>
                <td className="mono">{meshId(u.src)}</td><td>{u.frames}</td><td>{ago(u.last_at, now)}</td><td>{u.last_gateway ?? '—'}</td><td className="mono">{db(u.last_snr)}</td>
                <td><Link className="btn" href={`/boats/new?src=${u.src}`}>Register</Link></td>
              </tr>))}
            </tbody>
          </table></div>
        ) : <div className="empty">None in the last 24 hours.</div>}
      </section>
      <p className="muted small">States: {Object.values(STATE_LABEL).map((s) => s.text).join(', ')}. <Chip tone="ok">Online</Chip> means heard within {settings.console_online_minutes} minutes; offline after {settings.console_offline_minutes}.</p>
    </>
  );
}

function order(s: BoatState) {
  return ['sos', 'never', 'offline', 'stale', 'not_provisioned', 'unpaired', 'online'].indexOf(s);
}
