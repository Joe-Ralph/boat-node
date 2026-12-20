// How the console names frames, flags and land's results.
import type { FrameKind } from './types.ts';

export const FLAG = { IN_RANGE: 1, RELAY_REQ: 2, JOURNEY: 4, GPS_FIX: 8, LOW_BATT: 16 } as const;

export const KIND_LABEL: Record<FrameKind, string> = {
  pos: 'Position', sos: 'SOS', ack: 'Answer', cancel: 'Cancel', relay: 'Relay',
  beacon: 'Beacon', carried: 'Carried', bad: 'Undecodable',
};

export type Tone = 'ok' | 'warn' | 'bad' | 'mute';

/** Land's result for a frame, in words, with a tone for its chip. */
export function resultLabel(result: string): { text: string; tone: Tone } {
  if (result === 'ok') return { text: 'Stored', tone: 'ok' };
  if (result === 'duplicate') return { text: 'Duplicate', tone: 'mute' };
  if (result === 'ignored') return { text: 'Ignored', tone: 'mute' };
  if (result.startsWith('canceled:')) return { text: 'SOS canceled', tone: 'ok' };
  if (result.startsWith('bad_frame')) {
    const why = result.split(':')[1];
    return { text: why === 'bad crc' ? 'Bad CRC' : why ? `Undecodable (${why})` : 'Undecodable', tone: 'bad' };
  }
  const map: Record<string, { text: string; tone: Tone }> = {
    own_position_private: { text: 'Journey off', tone: 'warn' },
    no_position: { text: 'No GPS fix', tone: 'warn' },
    unknown_boat: { text: 'Not registered', tone: 'mute' },
    bad_signature: { text: 'Bad signature', tone: 'bad' },
    stale: { text: 'Clock off', tone: 'bad' },
    seq_regress: { text: 'Old SOS replayed', tone: 'bad' },
    no_owner: { text: 'Boat has no owner', tone: 'bad' },
    error: { text: 'Land error', tone: 'bad' },
  };
  return map[result] ?? { text: result, tone: 'mute' };
}

export function isRejected(result: string): boolean {
  return !(result === 'ok' || result === 'duplicate' || result === 'ignored' || result.startsWith('canceled:'));
}

/** Rejected for a reason worth fixing: not journey-off, no-fix or an unregistered board, which are normal states. */
export function isProblem(result: string): boolean {
  return isRejected(result) && !['own_position_private', 'no_position', 'unknown_boat'].includes(result);
}

export function flagNames(flags: number | null | undefined): string[] {
  if (flags == null) return [];
  const out: string[] = [];
  if (flags & FLAG.IN_RANGE) out.push('in range');
  if (flags & FLAG.RELAY_REQ) out.push('asks to be carried');
  if (flags & FLAG.JOURNEY) out.push('journey');
  if (flags & FLAG.GPS_FIX) out.push('GPS fix');
  if (flags & FLAG.LOW_BATT) out.push('low battery');
  return out;
}

/** "115 · 0x0073" */
export function meshId(src: number | null | undefined): string {
  if (src == null) return 'none';
  return `${src} · 0x${src.toString(16).toUpperCase().padStart(4, '0')}`;
}

export function spacedHex(raw: string | null | undefined): string {
  if (!raw) return '';
  return raw.toLowerCase().match(/.{1,2}/g)?.join(' ') ?? raw;
}

export const SOS_REASON: Record<number, string> = {
  0: 'Not given', 1: 'Man overboard', 2: 'Engine failure', 3: 'Taking water', 4: 'Medical', 5: 'Fire', 6: 'Test',
};

export const ACK_LABEL: Record<number, string> = { 0: 'Received', 1: 'Help sent', 2: 'Resolved', 3: 'False alarm' };

export const DROP_LABEL: Record<string, string> = {
  wrong_freq: 'Wrong frequency',
  wrong_datr: 'Wrong spreading factor',
  crc_failed: 'CRC failed',
  no_crc: 'No CRC',
  not_lora: 'Not LoRa',
  bad_base64: 'Unreadable',
};

/** A likely cause for a packet the gateway dropped, in plain words. */
export function dropCause(reason: string, datr: string): string {
  if (reason === 'wrong_freq' && /SF7|SF8/.test(datr)) return 'Likely a board still on the old LoRaWAN firmware';
  if (reason === 'wrong_freq') return 'A board set to another frequency, or another LoRa network nearby';
  if (reason === 'wrong_datr') return 'A board set to another spreading factor';
  if (reason === 'crc_failed') return 'Edge of range or interference; a few a day is normal';
  return 'Not from a BoatNode';
}
