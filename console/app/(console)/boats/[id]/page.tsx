'use client';
import Link from 'next/link';
import { use, useMemo, useState } from 'react';
import { useData, useGateways, useLive } from '@/lib/data/context.tsx';
import { useFleetView } from '@/lib/data/views.ts';
import { Q } from '@/lib/data/queries.ts';
import { friendlyError } from '@/lib/data/source.ts';
import { boatState, ago, pathText } from '@/lib/status.ts';
import { diagnose, type Level } from '@/lib/diagnose.ts';
import { meshId } from '@/lib/frames.ts';
import { dayMonth, pct } from '@/lib/format.ts';
import { Chip, ErrorNote, Loading, PageHead, StateChip } from '@/components/ui.tsx';
import { FrameInspector, FrameTable } from '@/components/FrameTable.tsx';
import LinkChart from '@/components/LinkChart.tsx';
import BoatForm from '@/components/BoatForm.tsx';
import UsbPanel from '@/components/UsbPanel.tsx';
import FleetMap, { mapBoats, mapGateways } from '@/components/FleetMap.tsx';
import type { MeshFrame } from '@/lib/types.ts';

const LEVEL: Record<Level, { text: string; tone: 'ok' | 'warn' | 'bad' | 'mute' }> = {
  ok: { text: 'OK', tone: 'ok' }, fix: { text: 'Fix', tone: 'bad' }, check: { text: 'Check', tone: 'warn' }, info: { text: 'Note', tone: 'mute' },
};

export default function BoatPage({ params }: { params: Promise<{ id: string }> }) {
  const { id } = use(params);
  const { settings, now, source, me } = useData();
  const v = useFleetView();
  const gws = useGateways();
  const frames = useLive(Q.frames({ boatId: id, limit: 300 }));
  const [editing, setEditing] = useState(false);
  const [picked, setPicked] = useState<MeshFrame | null>(null);
  const [err, setErr] = useState<string | null>(null);
  const b = v.all.find((x) => x.id === id);

  const findings = useMemo(() => (b ? diagnose(b, frames.data ?? [], gws.data ?? [], settings, now, v.nameOf, me?.role === 'land_admin') : []), [b, frames.data, gws.data, settings, now, v.nameOf, me]);

  if (!b) return v.loading ? <Loading what="the boat" /> : <div className="card empty">That boat isn&apos;t here, or belongs to another village. <Link href="/boats">Back to boats</Link></div>;
  const st = boatState(b, settings, now, v.sosBoats);
  const fixes = findings.filter((f) => f.level === 'fix').length;

  const unpair = async () => {
    if (!window.confirm(`Unpair ${b.name}? Land forgets its secret, so its SOS can't be checked until it is provisioned again.`)) return;
    try { await source.unpairBoat(b.id); } catch (e) { setErr(friendlyError(e)); }
  };

  return (
    <>
      <p className="small"><Link href="/boats">Boats</Link> / {b.name}</p>
      <PageHead title={b.name} sub={<>{b.registration_number ?? 'No registration'} · mesh id <span className="mono">{meshId(b.mesh_src_id)}</span> · {b.village_name ?? 'no village'}</>}>
        <StateChip state={st} />
        <button className="btn" type="button" onClick={() => setEditing((e) => !e)}>{editing ? 'Close edit' : 'Edit details'}</button>
      </PageHead>
      <ErrorNote error={err ?? frames.error} />
      {editing ? <BoatForm boat={b} onSaved={() => setEditing(false)} onCancel={() => setEditing(false)} /> : null}

      <div className="cols">
        <section className="card pad stack" aria-labelledby="why-h">
          <div className="row between">
            <h2 id="why-h">Why isn&apos;t it connecting?</h2>
            <Chip tone={fixes ? 'bad' : 'ok'}>{fixes ? `${fixes} to fix` : 'Nothing to fix'}</Chip>
          </div>
          <ul className="findings">
            {findings.map((f) => (
              <li key={f.id} className={f.level === 'fix' ? 'fix' : undefined}>
                <Chip tone={LEVEL[f.level].tone}>{LEVEL[f.level].text}</Chip>
                <span><b>{f.title}</b> {f.detail}</span>
              </li>
            ))}
          </ul>
        </section>
        <section className="card pad stack" aria-labelledby="facts-h">
          <h2 id="facts-h">Board and boat</h2>
          <dl className="facts">
            <div><dt>Last heard</dt><dd>{ago(b.last_frame_at, now)}{b.last_gateway ? ` via ${b.last_gateway}` : ''}</dd></div>
            <div><dt>Path</dt><dd>{pathText(b, v.nameOf)}</dd></div>
            <div><dt>Battery</dt><dd>{pct(b.last_battery ?? b.live_battery)}</dd></div>
            <div><dt>Frames, 24 h</dt><dd>{b.frames_24h} ({b.rejected_24h} not stored, {b.carried_24h} carried)</dd></div>
            <div><dt>Owner</dt><dd>{b.owner_name ?? 'none'}</dd></div>
            <div><dt>Device id</dt><dd className="mono">{b.device_id ?? '—'}</dd></div>
            <div><dt>Board serial</dt><dd className="mono">{b.board_serial ?? '—'}</dd></div>
            <div><dt>Hardware · firmware</dt><dd>{b.hw_revision ?? '—'} · {b.firmware_version ?? '—'}</dd></div>
            <div><dt>Provisioned</dt><dd>{b.provisioned_at ? `${dayMonth(b.provisioned_at)}${b.provisioned_by_name ? ` by ${b.provisioned_by_name}` : ''}` : 'no'}</dd></div>
            <div><dt>Secret on land</dt><dd>{b.has_secret ? 'set' : b.unpaired_at ? `removed ${dayMonth(b.unpaired_at)}` : 'not set'}</dd></div>
          </dl>
          {b.notes ? <p className="muted">{b.notes}</p> : null}
          <div className="row">
            {b.mesh_src_id != null ? <Link className="btn" href={`/map?boat=${b.id}`}>Show its track</Link> : null}
            {b.mesh_src_id != null ? <Link className="btn" href={`/frames?src=${b.mesh_src_id}`}>Its live frames</Link> : null}
            {b.has_secret ? <button className="btn quiet-danger" type="button" onClick={unpair}>Unpair</button> : null}
          </div>
        </section>
      </div>

      <div className="cols">
        <UsbPanel boat={b} />
        <section className="card pad stack" aria-labelledby="link-h">
          <h2 id="link-h">Signal, last 24 hours</h2>
          <LinkChart frames={frames.data ?? []} now={now} />
        </section>
      </div>

      {b.live_lat != null ? (
        <FleetMap small boats={mapBoats([b], settings, now, v.sosBoats)} gateways={mapGateways(gws.data ?? [], settings, now)} labels />
      ) : null}

      <div className="cols">
        <section className="card stack" style={{ paddingTop: 16, flexGrow: 2 }} aria-labelledby="bf-h">
          <h2 id="bf-h" style={{ padding: '0 18px' }}>Its frames</h2>
          <FrameTable frames={frames.data ?? []} nameOf={v.nameOf} showBoat={false} selected={picked?.id} onSelect={setPicked} empty="Land hasn't logged a frame from this boat yet." />
        </section>
        {picked ? <FrameInspector f={picked} nameOf={v.nameOf} onClose={() => setPicked(null)} /> : null}
      </div>
    </>
  );
}
