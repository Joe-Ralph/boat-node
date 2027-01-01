// When an SOS was sent, and how late it came.
import type { SosEvent } from './types.ts';

type Times = Pick<SosEvent, 'created_at' | 'sent_at'>;

export const sentAt = (e: Times) => e.sent_at ?? e.created_at;

/** Minutes between the call and its arrival on land, if that is more than a few. */
export function lateBy(e: Times): number | null {
  const min = Math.round((Date.parse(e.created_at) - Date.parse(sentAt(e))) / 60000);
  return min >= 3 ? min : null;
}
