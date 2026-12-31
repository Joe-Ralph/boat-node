'use client';
import { Suspense, useMemo, useState } from 'react';
import { useSearchParams } from 'next/navigation';
import { useData, useGateways, useLive } from '@/lib/data/context.tsx';
import { useFleetView, useVillages } from '@/lib/data/views.ts';
import { Q } from '@/lib/data/queries.ts';
import { KIND_LABEL } from '@/lib/frames.ts';
import { ErrorNote, PageHead } from '@/components/ui.tsx';
import { FrameInspector, FrameTable } from '@/components/FrameTable.tsx';
import type { FrameKind, FrameQuery, MeshFrame } from '@/lib/types.ts';

function Frames() {
  const params = useSearchParams();
  const v = useFleetView();
  const gws = useGateways();
  const { village, me } = useData();
  const villages = useVillages();
  const [src, setSrc] = useState(params.get('src') ?? '');
  const [kind, setKind] = useState<FrameKind | ''>('');
  const [gateway, setGateway] = useState('');
  const [rejectedOnly, setRejectedOnly] = useState(params.get('rejected') === '1');
  const [paused, setPaused] = useState<MeshFrame[] | null>(null);
  const [picked, setPicked] = useState<MeshFrame | null>(null);

  const [shownFor, setShownFor] = useState(village);
  if (shownFor !== village) { setShownFor(village); setPaused(null); setPicked(null); }        // not one village's rows under another's name

  // A village admin's own village goes along too: the database allows no other, and finds the rows faster by it.
  const only = village ?? (me?.role === 'land_admin' ? me.village_id : null);
  // A picked boat or board shows wherever it belongs: links to it come from other screens.
  const query: FrameQuery = useMemo(() => ({
    limit: 200, ...(src && /^\d+$/.test(src) ? { src: Number(src) } : {}), ...(kind ? { kind } : {}),
    ...(gateway ? { gateway } : {}), ...(rejectedOnly ? { rejectedOnly: true } : {}),
    ...(only && !src ? { village: only } : {}),
  }), [src, kind, gateway, rejectedOnly, only]);
  const live = useLive(Q.frames(query));
  const shown = paused ?? live.data ?? [];
  const provisioned = v.boats.filter((b) => b.mesh_src_id != null).sort((a, z) => a.name.localeCompare(z.name));

  return (
    <>
      <PageHead title="Live frames" sub={`${villages.shown}. Every frame a gateway passed to land, newest first, with what land did with it.`}>
        <button className={`btn${paused ? ' on' : ''}`} type="button" aria-pressed={!!paused} onClick={() => setPaused(paused ? null : (live.data ?? []))}>
          {paused ? 'Resume' : 'Pause'}
        </button>
      </PageHead>
      <ErrorNote error={live.error} />
      <div className="card pad row" role="group" aria-label="Filter frames">
        <label className="field" style={{ minWidth: 200 }}>Boat
          <select value={src} onChange={(e) => setSrc(e.target.value)}>
            <option value="">Every boat</option>
            {provisioned.map((b) => <option key={b.id} value={String(b.mesh_src_id)}>{b.name} ({b.mesh_src_id})</option>)}
            {src && !provisioned.some((b) => String(b.mesh_src_id) === src) ? <option value={src}>Mesh id {src}</option> : null}
          </select>
        </label>
        <label className="field">Kind
          <select value={kind} onChange={(e) => setKind(e.target.value as FrameKind | '')}>
            <option value="">Every kind</option>
            {(Object.keys(KIND_LABEL) as FrameKind[]).map((k) => <option key={k} value={k}>{KIND_LABEL[k]}</option>)}
          </select>
        </label>
        <label className="field">Gateway
          <select value={gateway} onChange={(e) => setGateway(e.target.value)}>
            <option value="">Every gateway</option>
            {(gws.data ?? []).map((g) => <option key={g.id} value={g.id}>{g.name ?? g.id}</option>)}
          </select>
        </label>
        <label className="row" style={{ gap: 8, alignSelf: 'flex-end', minHeight: 42 }}>
          <input type="checkbox" checked={rejectedOnly} onChange={(e) => setRejectedOnly(e.target.checked)} /> Rejected only
        </label>
      </div>
      {paused ? <p className="notice" role="status">Paused. New frames keep arriving; press Resume to see them.</p> : null}
      <div className="cols">
        <section className="card" style={{ flexGrow: 2, paddingTop: 6 }} aria-label="Frames">
          <FrameTable frames={shown} nameOf={v.nameOf} selected={picked?.id} onSelect={setPicked} empty={live.loading ? 'Loading frames…' : 'No frames match.'} />
        </section>
        {picked ? <FrameInspector f={picked} nameOf={v.nameOf} onClose={() => setPicked(null)} /> : null}
      </div>
    </>
  );
}

export default function Page() { return <Suspense fallback={null}><Frames /></Suspense>; }
