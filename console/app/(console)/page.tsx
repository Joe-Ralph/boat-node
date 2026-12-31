'use client';
import Link from 'next/link';
import { useMemo } from 'react';
import { useData, useGateways, useLive } from '@/lib/data/context.tsx';
import { useFleetView, useVillages } from '@/lib/data/views.ts';
import { Q } from '@/lib/data/queries.ts';
import { boatState, gatewayUp, ago } from '@/lib/status.ts';
import { diagnose, headline } from '@/lib/diagnose.ts';
import { meshId, isProblem, SOS_REASON } from '@/lib/frames.ts';
import { gatewayNotes } from '@/lib/gateways.ts';
import { inVillage } from '@/lib/village.ts';
import { Chip, ErrorNote, Loading, PageHead } from '@/components/ui.tsx';
import FleetMap, { mapBoats, mapGateways } from '@/components/FleetMap.tsx';
import { FrameTable } from '@/components/FrameTable.tsx';
import type { MeshFrame } from '@/lib/types.ts';

export default function Overview() {
  const { settings, now, village, me } = useData();
  const villages = useVillages();
  const v = useFleetView();
  const gws = useGateways();
  const only = village ?? (me?.role === 'land_admin' ? me.village_id : null);
  const frames = useLive(Q.frames({ limit: 400, ...(only ? { village: only } : {}) }));
  const unknown = useLive(Q.unknown(24, village));

  const view = useMemo(() => {
    const all = frames.data ?? [];
    const byBoat = new Map<string, MeshFrame[]>();
    for (const f of all) if (f.boat_id) (byBoat.get(f.boat_id) ?? byBoat.set(f.boat_id, []).get(f.boat_id)!).push(f);
    const everyGateway = gws.data ?? [], gateways = everyGateway.filter((g) => inVillage(village, g.village_id));
    const states = v.boats.map((b) => ({ b, st: boatState(b, settings, now, v.sosBoats) }));
    const attention: { key: string; href: string; tone: 'bad' | 'warn' | 'mute'; label: string; title: string; detail: string }[] = [];
    // An SOS shows whatever village is picked.
    for (const e of v.sos.filter((x) => x.status === 'active')) {
      attention.push({ key: `sos-${e.event_key}`, href: '/sos', tone: 'bad', label: 'SOS', title: e.boat_name ?? 'Unknown boat',
        detail: `${villages.nameOf(e.village_id) ? `${villages.nameOf(e.village_id)} · ` : ''}${SOS_REASON[e.reason ?? 0]} · ${ago(e.created_at, now)} · ${e.ack_status && e.ack_status > 0 ? 'answered' : 'not answered yet'}` });
    }
    for (const g of gateways.filter((x) => !gatewayUp(x, settings, now))) {
      attention.push({ key: `gw-${g.id}`, href: '/gateways', tone: 'bad', label: 'Gateway down', title: g.name ?? g.id,
        detail: `Last heard ${ago(g.last_seen, now)}${g.spool_pending ? `; ${g.spool_pending} frames waiting on the Pi` : ''}.` });
    }
    for (const g of gateways) {
      const n = gatewayNotes(g, everyGateway, settings, now).find((x) => x.tone === 'bad' || x.tone === 'warn');
      if (n) attention.push({ key: `gwn-${g.id}`, href: '/gateways', tone: n.tone === 'bad' ? 'bad' : 'warn', label: 'Gateway', title: g.name ?? g.id, detail: n.text });
    }
    for (const { b, st } of states) {
      if (st === 'sos') continue;
      const h = headline(diagnose(b, byBoat.get(b.id) ?? [], everyGateway, settings, now, v.nameOf, me?.role === 'land_admin'));
      if (!h) continue;
      attention.push({ key: b.id, href: `/boats/${b.id}`, tone: h.level === 'fix' ? 'warn' : 'mute', label: h.level === 'fix' ? 'Needs a fix' : 'Check',
        title: b.name, detail: `${h.title} ${h.detail}`.slice(0, 180) });
    }
    for (const u of (unknown.data ?? []).slice(0, 3)) {
      attention.push({ key: `u-${u.src}`, href: `/boats/new?src=${u.src}`, tone: 'mute', label: 'Unregistered', title: `Board ${meshId(u.src)}`,
        detail: `${u.frames} frames in 24 h, last ${ago(u.last_at, now)}. Register it if it is one of yours.` });
    }
    const rejected = all.filter((f) => isProblem(f.result) && (now - Date.parse(f.received_at)) < 86400000).length;
    return {
      attention,
      online: states.filter((s) => s.st === 'online' || s.st === 'sos').length,
      provisioned: states.filter((s) => !['not_provisioned', 'unpaired'].includes(s.st)).length,
      gwUp: gateways.filter((g) => gatewayUp(g, settings, now)).length,
      gwTotal: gateways.length,
      rejected,
      latest: all.slice(0, 8),
      map: { boats: mapBoats(v.withSos, settings, now, v.sosBoats), gateways: mapGateways(gateways, settings, now) },
    };
  }, [frames.data, gws.data, unknown.data, v, villages, village, me, settings, now]);

  if (v.loading && !v.boats.length) return <Loading what="the fleet" />;
  const activeSos = v.sos.filter((e) => e.status === 'active').length;
  return (
    <>
      <PageHead title="Overview" sub={`${villages.shown}, live`} />
      <ErrorNote error={v.error ?? gws.error ?? frames.error} />
      <div className="kpis">
        <div className="card kpi"><div className="k">Boats heard now</div><div className="v">{view.online} <small>of {view.provisioned}</small></div></div>
        <div className="card kpi"><div className="k">Active SOS{village ? ', every village' : ''}</div><div className="v" style={{ color: activeSos ? 'var(--bad)' : undefined }}>{activeSos}</div></div>
        <div className="card kpi"><div className="k">Gateways up</div><div className="v">{view.gwUp} <small>of {view.gwTotal}</small></div></div>
        <Link className="card kpi" href="/frames?rejected=1" style={{ color: 'inherit', textDecoration: 'none' }}><div className="k">Frames refused, 24 h</div><div className="v">{view.rejected}</div></Link>
      </div>
      <div className="cols">
        <section className="card pad stack" aria-labelledby="attn-h">
          <div className="row between"><h2 id="attn-h">Needs attention</h2><span className="muted small">{view.attention.length} item{view.attention.length === 1 ? '' : 's'}</span></div>
          {view.attention.length ? (
            <div className="attn">
              {view.attention.map((a) => (
                <Link key={a.key} href={a.href}>
                  <Chip tone={a.tone}>{a.label}</Chip>
                  <span><b>{a.title}</b><br /><span className="muted">{a.detail}</span></span>
                </Link>
              ))}
            </div>
          ) : <div className="empty">Every boat and gateway looks fine.</div>}
        </section>
        <section className="stack" aria-label="Map">
          <FleetMap small boats={view.map.boats} gateways={view.map.gateways} />
          <Link href="/map" className="small">Open the full map</Link>
        </section>
      </div>
      <section className="card stack" style={{ paddingTop: 16 }} aria-labelledby="latest-h">
        <div className="row between" style={{ padding: '0 18px' }}><h2 id="latest-h">Latest frames</h2><Link href="/frames">All live frames</Link></div>
        <FrameTable frames={view.latest} nameOf={v.nameOf} />
      </section>
    </>
  );
}
