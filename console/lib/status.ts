// Online / stale / offline for boats and up / down for gateways.
import type { FleetBoat, Gateway, Settings } from './types.ts';
import type { Tone } from './frames.ts';

export type BoatState = 'sos' | 'not_provisioned' | 'unpaired' | 'never' | 'online' | 'stale' | 'offline';

export const STATE_LABEL: Record<BoatState, { text: string; tone: Tone }> = {
  sos: { text: 'SOS', tone: 'bad' },
  not_provisioned: { text: 'Not provisioned', tone: 'mute' },
  unpaired: { text: 'Unpaired', tone: 'mute' },
  never: { text: 'Never heard', tone: 'bad' },
  online: { text: 'Online', tone: 'ok' },
  stale: { text: 'Stale', tone: 'warn' },
  offline: { text: 'Offline', tone: 'bad' },
};

const ms = (iso: string | null | undefined) => (iso ? Date.parse(iso) : NaN);

export function minutesSince(iso: string | null | undefined, now: number): number | null {
  const t = ms(iso);
  return Number.isFinite(t) ? Math.max(0, (now - t) / 60000) : null;
}

export function boatState(b: FleetBoat, s: Settings, now: number, activeSosBoats?: Set<string>): BoatState {
  if (activeSosBoats?.has(b.id)) return 'sos';
  if (b.unpaired_at) return 'unpaired';
  if (b.mesh_src_id == null || !b.has_secret) return 'not_provisioned';
  const m = minutesSince(b.last_frame_at, now);
  if (m == null) return 'never';
  if (m <= s.console_online_minutes) return 'online';
  if (m <= s.console_offline_minutes) return 'stale';
  return 'offline';
}

export function gatewayUp(g: Gateway, s: Settings, now: number): boolean {
  const m = minutesSince(g.last_seen, now);
  return m != null && m <= s.console_gateway_down_minutes;
}

/** Path the boat's last frame took to land, in words. */
export function pathText(b: Pick<FleetBoat, 'last_kind' | 'last_hops' | 'last_via_src'>, nameOf: (src: number) => string): string {
  if (!b.last_kind) return '—';
  if (b.last_kind === 'carried' && b.last_via_src != null) return `Carried by ${nameOf(b.last_via_src)}`;
  if (b.last_hops && b.last_hops > 0) return `${b.last_hops} hop${b.last_hops > 1 ? 's' : ''}`;
  return 'Direct';
}

export function ago(iso: string | null | undefined, now: number): string {
  const t = ms(iso);
  if (!Number.isFinite(t)) return 'never';
  const s = Math.max(0, Math.round((now - t) / 1000));
  if (s < 60) return `${s} s ago`;
  const m = Math.floor(s / 60);
  if (m < 60) return `${m} min ago`;
  const h = Math.floor(m / 60);
  if (h < 48) return `${h} h ${m % 60} min ago`;
  return `${Math.floor(h / 24)} days ago`;
}
