'use client';
// Derived views several screens share.
import { useMemo } from 'react';
import { useData, useFleet, useLive, useSos } from './context.tsx';
import { Q } from './queries.ts';
import { meshId } from '../frames.ts';
import { inVillage, NO_VILLAGE } from '../village.ts';
import type { FleetBoat } from '../types.ts';

/**
 * `boats` are those of the picked village. SOS calls (`sos`, `sosBoats`) never follow the picker: a call from any village
 * the user may see has to show, so `withSos` adds the callers for the map and the list of what needs attention.
 */
export function useFleetView() {
  const { village } = useData();
  const fleet = useFleet();
  const sos = useSos(50);
  return useMemo(() => {
    const all = fleet.data ?? [];
    const boats = all.filter((b) => inVillage(village, b.village_id));
    const bySrc = new Map<number, FleetBoat>();
    for (const b of all) if (b.mesh_src_id != null) bySrc.set(b.mesh_src_id, b);
    const sosBoats = new Set((sos.data ?? []).filter((e) => e.status === 'active' && e.boat_id).map((e) => e.boat_id!));
    const withSos = all.filter((b) => inVillage(village, b.village_id) || sosBoats.has(b.id));
    const nameOf = (src: number) => bySrc.get(src)?.name ?? `unregistered board ${meshId(src)}`;
    return { all, boats, withSos, bySrc, sosBoats, nameOf, loading: fleet.loading, error: fleet.error ?? sos.error, reload: fleet.reload, sos: sos.data ?? [] };
  }, [fleet.data, fleet.loading, fleet.error, fleet.reload, sos.data, sos.error, village]);
}

/** Village names, and what the picker shows in words. */
export function useVillages() {
  const { village, me } = useData();
  const { data } = useLive(Q.villages);
  return useMemo(() => {
    const list = data ?? [];
    const nameOf = (id: string | null | undefined) => (id ? list.find((v) => v.id === id)?.name ?? null : null);
    const shown = me?.role === 'land_admin' ? me.village_name ?? 'Your village'
      : village == null ? 'Every village' : village === NO_VILLAGE ? 'No village set' : nameOf(village) ?? 'One village';
    return { list, nameOf, shown };
  }, [data, village, me]);
}
