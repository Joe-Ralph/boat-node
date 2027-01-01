// Production source: Supabase, through schema v14's console functions and RLS.
import { createBrowserClient } from '@supabase/ssr';
import type { SupabaseClient } from '@supabase/supabase-js';
import type { Source } from './source.ts';
import { DEFAULT_SETTINGS } from '../types.ts';
import { NO_VILLAGE } from '../village.ts';
import type { Admin, FleetBoat, Gateway, MeshFrame, Settings, Topic, UnknownSource } from '../types.ts';

const SWITCHES = ['console_sos_sound', 'mesh_shared_key'];
const SETTING_KEYS = Object.keys(DEFAULT_SETTINGS) as (keyof Settings)[];

export function supabaseSource(): Source {
  // Made on first use, so rendering on the server never opens a client.
  let client: SupabaseClient | null = null;
  const sb = (): SupabaseClient => (client ??= createBrowserClient(
    process.env.NEXT_PUBLIC_SUPABASE_URL!,
    process.env.NEXT_PUBLIC_SUPABASE_ANON_KEY!,
  ));
  // What this browser changed itself, where the database sends no word of it (settings, keys).
  const here = new Set<(t: Topic) => void>();
  const changed = (t: Topic) => { for (const cb of here) cb(t); };
  // After a save: packets kept from before go to the village a boat or Pi now has. A few thousand at a time, see schema v13.
  const moveFrames = async (of: { p_boat: string } | { p_gateway: string }) => {
    try { while ((await rpc('admin_move_frames', of) as number) > 0); }
    catch { throw new Error('Saved. The packets kept from before still count for the old village: save again to move them.'); }
  };
  const rpc = async <T>(fn: string, args: Record<string, unknown> = {}): Promise<T> => {
    const { data, error } = await sb().rpc(fn, args);
    if (error) throw new Error(error.message);
    return data as T;
  };

  return {
    kind: 'supabase',
    whoami: () => rpc('admin_whoami'),
    async fleet() {
      const rows = await rpc<FleetBoat[]>('admin_fleet');
      return rows.map((r) => ({ ...r, frames_24h: Number(r.frames_24h), rejected_24h: Number(r.rejected_24h), carried_24h: Number(r.carried_24h) }));
    },
    async gateways() {
      const { data, error } = await sb().from('mesh_gateways').select('*').order('id');
      if (error) throw new Error(error.message);
      return (data ?? []).map((g) => ({ ...g, frames_total: Number(g.frames_total) })) as Gateway[];
    },
    async frames(q) {
      let query = sb().from('mesh_frames').select('*').order('received_at', { ascending: false }).limit(q.limit ?? 100);
      if (q.boatId) query = query.eq('boat_id', q.boatId);
      if (q.src != null) query = query.eq('src', q.src);
      if (q.kind) query = query.eq('kind', q.kind);
      if (q.gateway) query = query.eq('gateway_id', q.gateway);
      if (q.village) query = q.village === NO_VILLAGE ? query.is('village_id', null) : query.eq('village_id', q.village);
      if (q.rejectedOnly) {
        query = query.not('result', 'in', '("ok","duplicate","ignored")').not('result', 'like', 'canceled:%');
      }
      const { data, error } = await query;
      if (error) throw new Error(error.message);
      return (data ?? []) as MeshFrame[];
    },
    async unknownSources(hours, village) {
      const rows = await rpc<UnknownSource[]>('admin_unknown_sources', { p_hours: hours, p_village: village === NO_VILLAGE ? null : village ?? null });
      if (village !== NO_VILLAGE) return rows;
      const { data, error } = await sb().from('mesh_gateways').select('id').not('village_id', 'is', null);
      if (error) throw new Error(error.message);
      const placed = new Set((data ?? []).map((g) => g.id));
      return rows.filter((r) => !placed.has(r.last_gateway));
    },
    async sosFeed(limit) {
      const rows = await rpc<Array<Record<string, unknown>>>('admin_sos_feed', { p_limit: limit });
      return rows.map((r) => ({ ...r, receivers: Number(r.receivers), accepted: Number(r.accepted) })) as never;
    },
    async setSosAck(key, ack) { await rpc('admin_set_sos_ack', { p_event_key: key, p_ack: ack }); },
    async villages() {
      const { data, error } = await sb().from('villages').select('id,name,district').order('name');
      if (error) throw new Error(error.message);
      return data ?? [];
    },
    async people() {
      const { data, error } = await sb().from('profiles').select('id,display_name,email,role,village_id').order('display_name');
      if (error) throw new Error(error.message);
      return data ?? [];
    },
    admins: () => rpc<Admin[]>('admin_admins'),
    async appointAdmin(email, villageId) { await rpc('admin_appoint_village_admin', { p_email: email, p_village: villageId }); changed('people'); },
    async removeAdmin(id) { await rpc('admin_remove_village_admin', { p_user: id }); changed('people'); },
    async settings() {
      const { data, error } = await sb().from('app_settings').select('key,value').in('key', SETTING_KEYS);
      if (error) throw new Error(error.message);
      const s: Settings = { ...DEFAULT_SETTINGS };
      for (const { key, value } of data ?? []) {
        const v = String(value).replace(/"/g, '');
        (s as unknown as Record<string, unknown>)[key] = SWITCHES.includes(key) ? v === 'true' : Number(v);
      }
      return s;
    },
    async saveSettings(p) {
      await rpc('admin_save_settings', { p: Object.fromEntries(Object.entries(p).map(([k, v]) => [k, String(v)])) });
      changed('settings');
    },
    async saveBoat(id, f) {
      const saved = await rpc('admin_save_boat', { p_id: id, p: f }) as string;
      if (id) await moveFrames({ p_boat: id });
      return saved;
    },
    nextMeshSrc: () => rpc('admin_next_mesh_src'),
    provisionBoat: (id, src, secretHex) => rpc('admin_provision_boat', { p_boat_id: id, p_src: src, p_secret_hex: secretHex }),
    async unpairBoat(id) { await rpc('admin_unpair_boat', { p_boat_id: id }); },
    async saveGateway(id, f) { await rpc('admin_save_gateway', { p_id: id, p: f }); changed('gateways'); await moveFrames({ p_gateway: id }); },
    async addGateway(id, f) { await rpc('admin_add_gateway', { p_id: id, p: f }); changed('gateways'); },
    gatewayKeys: () => rpc('admin_gateway_keys'),
    async addGatewayKey(id, keyHash, hint) { await rpc('admin_add_gateway_key', { p_id: id, p_key_hash: keyHash, p_hint: hint }); changed('gateways'); },
    async cancelGatewayKeys(id) { await rpc('admin_cancel_gateway_keys', { p_id: id }); changed('gateways'); },
    boatLogs: (ids, from, to) => rpc('admin_boat_logs', { p_boat_ids: ids, p_from: from.toISOString(), p_to: to.toISOString() }),
    subscribe(cb) {
      here.add(cb);
      const on = (t: Topic) => () => cb(t);
      const ch = sb().channel('console')
        .on('postgres_changes', { event: 'INSERT', schema: 'public', table: 'mesh_frames' }, on('frames'))
        .on('postgres_changes', { event: '*', schema: 'public', table: 'mesh_gateways' }, on('gateways'))
        .on('postgres_changes', { event: '*', schema: 'public', table: 'sos_signals' }, on('sos'))
        .on('postgres_changes', { event: '*', schema: 'public', table: 'boat_live_locations' }, on('fleet'))
        .subscribe();
      return () => { here.delete(cb); void sb().removeChannel(ch); };
    },
    async signOut() { await sb().auth.signOut(); },
  };
}
