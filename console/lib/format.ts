// Clock times in the fleet's own time zone, so the server and the browser
// render the same text and the harbour reads local time.
export const TZ = 'Asia/Kolkata';

export function clock(iso: string | number | null | undefined, seconds = false): string {
  if (iso == null) return '—';
  const d = new Date(iso);
  if (Number.isNaN(d.getTime())) return '—';
  return d.toLocaleTimeString('en-GB', { timeZone: TZ, hour: '2-digit', minute: '2-digit', ...(seconds ? { second: '2-digit' } : {}), hour12: false });
}

export function dayMonth(iso: string | number | null | undefined): string {
  if (iso == null) return '—';
  const d = new Date(iso);
  if (Number.isNaN(d.getTime())) return '—';
  return d.toLocaleDateString('en-GB', { timeZone: TZ, day: 'numeric', month: 'short' });
}

export function when(iso: string | null | undefined, now: number): string {
  if (!iso) return '—';
  const sameDay = dayMonth(iso) === dayMonth(now);
  return sameDay ? `Today ${clock(iso)}` : `${dayMonth(iso)} ${clock(iso)}`;
}

export const pct = (x: number | null | undefined) => (x == null ? '—' : `${Math.round(x)} %`);
export const db = (x: number | null | undefined) => (x == null ? '—' : x.toFixed(1));
