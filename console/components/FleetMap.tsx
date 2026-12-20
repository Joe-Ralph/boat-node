'use client';
import dynamic from 'next/dynamic';
import type { FleetBoat, Gateway, Settings } from '@/lib/types.ts';
import { boatState, gatewayUp, type BoatState } from '@/lib/status.ts';

export interface MapBoat { id: string; name: string; lat: number; lon: number; color: string; sos: boolean; src: number | null; viaSrc: number | null; note?: string }
export interface MapGateway { id: string; name: string; lat: number; lon: number; up: boolean }
export interface MapTrail { id: string; color: string; points: [number, number][] }

export const STATE_COLOR: Record<BoatState, string> = {
  online: '#1E8F55', stale: '#C77700', offline: '#8A97A6', never: '#8A97A6', not_provisioned: '#8A97A6', unpaired: '#8A97A6', sos: '#D92D20',
};

const Inner = dynamic(() => import('./FleetMapInner.tsx'), {
  ssr: false,
  loading: () => <div className="empty" style={{ height: '100%', display: 'grid', placeItems: 'center' }}>Loading map…</div>,
});

/** Boats with a position, coloured by state; journey-off boats keep their last kept position. */
export function mapBoats(fleet: FleetBoat[], s: Settings, now: number, sosBoats: Set<string>): MapBoat[] {
  return fleet.filter((b) => b.live_lat != null && b.live_lon != null).map((b) => {
    const st = boatState(b, s, now, sosBoats);
    const privateNow = b.last_result === 'own_position_private';
    return {
      id: b.id, name: b.name, lat: b.live_lat!, lon: b.live_lon!, src: b.mesh_src_id, sos: st === 'sos',
      color: privateNow && st === 'online' ? '#C77700' : STATE_COLOR[st],
      viaSrc: b.last_kind === 'carried' ? b.last_via_src : null,
      note: privateNow ? 'journey off, last kept position' : st === 'offline' ? 'offline' : undefined,
    };
  });
}

export function mapGateways(gws: Gateway[], s: Settings, now: number): MapGateway[] {
  return gws.filter((g) => g.lat != null && g.lon != null).map((g) => ({ id: g.id, name: g.name ?? g.id, lat: g.lat!, lon: g.lon!, up: gatewayUp(g, s, now) }));
}

export default function FleetMap(props: { boats: MapBoat[]; gateways: MapGateway[]; trails?: MapTrail[]; onPick?: (id: string) => void; showLinks?: boolean; labels?: boolean; small?: boolean }) {
  const { small, ...rest } = props;
  return <div className={`map${small ? ' small' : ''}`} role="region" aria-label="Map of boats and gateways"><Inner {...rest} /></div>;
}
