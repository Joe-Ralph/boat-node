'use client';
// Derived views several screens share.
import { useMemo } from 'react';
import { useFleet, useSos } from './context.tsx';
import { meshId } from '../frames.ts';
import type { FleetBoat } from '../types.ts';

export function useFleetView() {
  const fleet = useFleet();
  const sos = useSos(50);
  return useMemo(() => {
    const boats = fleet.data ?? [];
    const bySrc = new Map<number, FleetBoat>();
    for (const b of boats) if (b.mesh_src_id != null) bySrc.set(b.mesh_src_id, b);
    const sosBoats = new Set((sos.data ?? []).filter((e) => e.status === 'active' && e.boat_id).map((e) => e.boat_id!));
    const nameOf = (src: number) => bySrc.get(src)?.name ?? `unregistered board ${meshId(src)}`;
    return { boats, bySrc, sosBoats, nameOf, loading: fleet.loading, error: fleet.error ?? sos.error, reload: fleet.reload, sos: sos.data ?? [] };
  }, [fleet.data, fleet.loading, fleet.error, fleet.reload, sos.data, sos.error]);
}
