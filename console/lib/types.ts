// Shapes the console works with. They mirror schema v14's console functions
// (admin_fleet, admin_sos_feed, ...) and the mesh_frames / mesh_gateways tables.

export type Role = 'land_admin' | 'super_admin';

export interface Me {
  id: string | null;
  display_name: string | null;
  email: string | null;
  role: string | null;
  village_id: string | null;
  village_name: string | null;
  is_admin: boolean;
}

export interface Village { id: string; name: string; district: string }
export interface Person { id: string; display_name: string | null; email: string | null; role: string | null; village_id: string | null }
/** Someone who may sign in to the console. The address is the one they sign in with. */
export interface Admin { id: string; display_name: string | null; email: string | null; role: Role; village_id: string | null; village_name: string | null }

export interface FleetBoat {
  id: string;
  name: string;
  registration_number: string | null;
  device_id: string | null;
  village_id: string | null;
  village_name: string | null;
  owner_id: string | null;
  owner_name: string | null;
  mesh_src_id: number | null;
  has_secret: boolean;
  unpaired_at: string | null;
  provisioned_at: string | null;
  provisioned_by_name: string | null;
  board_serial: string | null;
  hw_revision: string | null;
  firmware_version: string | null;
  notes: string | null;
  created_at: string | null;
  live_lat: number | null;
  live_lon: number | null;
  live_battery: number | null;
  live_at: string | null;
  last_frame_at: string | null;
  last_kind: FrameKind | null;
  last_result: string | null;
  last_snr: number | null;
  last_rssi: number | null;
  last_hops: number | null;
  last_via_src: number | null;
  last_gateway: string | null;
  last_flags: number | null;
  last_battery: number | null;
  last_ok_at: string | null;
  frames_24h: number;
  rejected_24h: number;
  carried_24h: number;
}

export type FrameKind = 'pos' | 'sos' | 'ack' | 'cancel' | 'relay' | 'beacon' | 'carried' | 'bad';

export interface MeshFrame {
  id: number;
  received_at: string;
  rx_at: string | null;
  gateway_id: string | null;
  kind: FrameKind;
  src: number | null;
  seq: number | null;
  hops: number | null;
  ttl: number | null;
  flags: number | null;
  ts_device: string | null;
  lat: number | null;
  lon: number | null;
  battery: number | null;
  snr: number | null;
  rssi: number | null;
  size: number | null;
  raw: string | null;
  result: string;
  via_src: number | null;
  boat_id: string | null;
  village_id?: string | null;   // the boat's, or for an unregistered board that of the Pi that heard it
  detail: Record<string, unknown> | null;
}

export interface GatewayDrop {
  reason: string;          // wrong_freq | wrong_datr | crc_failed | no_crc | not_lora | bad_base64
  freq: number;
  datr: string;
  count: number;
  last_at: number;         // unix seconds
  snr: number;
  rssi: number;
}

export interface GatewayStats {
  version?: string;
  uptime_s?: number;
  rx?: number;
  rx_dup?: number;
  rx_bad?: number;
  rx_bad_reasons?: Record<string, number>;
  beacons?: number;
  tx_sent?: number;
  tx_refused?: number;
  last_tx_error?: string;
  drops?: GatewayDrop[];
  spool_pending?: number;
  uplink_failures?: number;
  uplink_failures_total?: number;
  last_error?: string;
}

export interface Gateway {
  id: string;
  mesh_src: number | null;
  name: string | null;
  last_seen: string | null;
  frames_total: number;
  lat: number | null;
  lon: number | null;
  village_id: string | null;
  notes: string | null;
  listener_version: string | null;
  config: { freq_mhz?: number; datr?: string; codr?: string; tx_power_dbm?: number; gateway_src?: number } | null;
  stats: GatewayStats | null;
  stats_at: string | null;
  spool_pending: number | null;
  uplink_failures: number | null;
  last_error: string | null;
  // v13. mesh_src is the number it should use, src_reported the one it does use.
  src_assigned?: boolean;                    // mesh_src was chosen here
  src_reported?: number | null;
  own_key_only?: boolean;                    // the shared key no longer counts for it
  last_auth?: 'own' | 'shared' | null;
  refused_at?: string | null;
  refused_why?: string | null;               // key_cancelled | has_own_key | shared_key_off
}

/** A Pi's key, without the key. */
export interface GatewayKey {
  id: string; gateway_id: string; hint: string | null; created_at: string; created_by_name: string | null;
  first_used_at: string | null; last_used_at: string | null; revoked_at: string | null;
}

export interface UnknownSource {
  src: number;
  frames: number;
  first_at: string;
  last_at: string;
  last_gateway: string | null;
  last_snr: number | null;
  last_rssi: number | null;
  last_flags: number | null;
  last_result: string | null;
}

export interface SosEvent {
  event_key: string;
  origin: 'mesh' | 'phone_direct';
  boat_id: string | null;
  boat_name: string | null;
  village_id: string | null;
  mesh_seq: number | null;
  created_at: string;
  lat: number | null;
  lon: number | null;
  reason: number | null;
  hops: number | null;
  gateway_id: string | null;
  trigger_name: string | null;
  receivers: number;
  accepted: number;
  status: string;               // active | resolved | false_alarm | canceled | ...
  ack_status: number | null;    // 0 received, 1 help sent, 2 resolved, 3 false alarm
  acked_at: string | null;
  acked_by_name: string | null;
  /** When the boat made the call, if it knew the time (schema v15). A Pi without internet can bring it much later. */
  sent_at?: string | null;
}

export interface Settings {
  mesh_frames_keep_days: number;
  console_online_minutes: number;
  console_offline_minutes: number;
  console_gateway_down_minutes: number;
  console_sos_sound: boolean;
  sos_broadcast_count: number;
  sos_search_radius_meters: number;
  mesh_shared_key: boolean;                  // Pis without a key of their own may use the shared one
}

export const DEFAULT_SETTINGS: Settings = {
  mesh_frames_keep_days: 14,
  console_online_minutes: 5,
  console_offline_minutes: 30,
  console_gateway_down_minutes: 2,
  console_sos_sound: true,
  sos_broadcast_count: 5,
  sos_search_radius_meters: 5000,
  mesh_shared_key: true,
};

export interface LogPoint {
  boat_id: string;
  lat: number;
  lon: number;
  recorded_at: string;
  battery_level: number | null;
  speed: number | null;
  heading: number | null;
  mesh_hops: number | null;
  via_mesh_src: number | null;
  source: string | null;
}

export interface BoatFields {
  name: string;
  registration_number?: string;
  village_id?: string;
  owner_id?: string;
  device_id?: string;
  board_serial?: string;
  hw_revision?: string;
  notes?: string;
}

export interface GatewayFields { name?: string; lat?: number | null; lon?: number | null; village_id?: string | null; notes?: string; mesh_src?: number | null }

export interface FrameQuery {
  boatId?: string;
  src?: number;
  kind?: FrameKind;
  rejectedOnly?: boolean;
  gateway?: string;
  village?: string;                          // a village's id, or 'none'
  limit?: number;
}

export type Topic = 'frames' | 'fleet' | 'gateways' | 'sos' | 'settings' | 'people';
