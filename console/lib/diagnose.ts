// "Why isn't it connecting?" — worked out from the boat's row, its recent
// frames, the gateways and the time. Pure, so it is unit-tested.
import { FLAG, dropCause, meshId } from './frames.ts';
import { gatewayUp, minutesSince, ago } from './status.ts';
import { clock, dayMonth } from './format.ts';
import type { FleetBoat, Gateway, MeshFrame, Settings } from './types.ts';

export type Level = 'ok' | 'fix' | 'check' | 'info';
export interface Finding { id: string; level: Level; title: string; detail: string }

export const SNR_RELIABLE_DB = -7.5;   // SF9 floor -12.5 dB + 5 dB margin

function median(xs: number[]): number | null {
  if (!xs.length) return null;
  const s = [...xs].sort((a, b) => a - b);
  const m = Math.floor(s.length / 2);
  return s.length % 2 ? s[m] : (s[m - 1] + s[m]) / 2;
}

export function diagnose(b: FleetBoat, framesNewestFirst: MeshFrame[], gateways: Gateway[], s: Settings,
                         now: number, nameOf: (src: number) => string = (x) => meshId(x),
                         ownGatewaysOnly = false): Finding[] {
  const out: Finding[] = [];
  const add = (id: string, level: Level, title: string, detail: string) => out.push({ id, level, title, detail });
  const day = framesNewestFirst.filter((f) => (minutesSince(f.received_at, now) ?? 1e9) <= 24 * 60);
  const own = day.filter((f) => f.kind !== 'carried');
  // A carried copy still holds the boat's own flags and position, so it counts for journey and GPS.
  const lastAny = framesNewestFirst.find((f) => f.kind !== 'bad' && (minutesSince(f.received_at, now) ?? 1e9) <= 24 * 60);
  const upGws = gateways.filter((g) => gatewayUp(g, s, now));

  // 1-2. identity
  if (b.unpaired_at) {
    add('unpaired', 'fix', 'Unpaired.', 'Land no longer holds its secret, so its SOS can\'t be checked. Provision it again.');
  } else if (b.mesh_src_id == null || !b.has_secret) {
    add('provision', 'fix', 'Not provisioned.',
      'It has no mesh id and secret on land yet. Plug the board in and press Provision over USB, or run the backup script.');
    return out;                                          // nothing else can be judged yet
  } else {
    const by = b.provisioned_by_name ? ` by ${b.provisioned_by_name}` : '';
    const when = b.provisioned_at ? `, ${dayMonth(b.provisioned_at)}${by}` : '';
    add('provision', 'ok', 'Provisioned.', `Mesh id ${meshId(b.mesh_src_id)} and a secret are set${when}.`);
  }

  // 4. gateways. A village admin sees only the own village's, while any village's may be hearing the boat.
  const heardM = minutesSince(b.last_frame_at, now);
  if (ownGatewaysOnly && !upGws.length && heardM != null && heardM <= s.console_offline_minutes
      && b.last_gateway != null && !gateways.some((g) => g.id === b.last_gateway)) {
    add('gateways', 'info', gateways.length ? 'Your village\'s gateway is down.' : 'Your village has no gateway of its own.', 'Another village\'s gateway hears this boat.');
  } else if (ownGatewaysOnly && !gateways.length) {
    add('gateways', 'check', 'Your village has no gateway of its own.', 'If it should have one, ask a super admin to set its village on Gateways.');
  } else if (!gateways.length) {
    add('gateways', 'fix', 'No gateway has ever reported.', 'Install the Pi listener; it shows on Gateways within a minute.');
  } else if (!upGws.length) {
    add('gateways', 'fix', 'Every gateway is down.', 'The problem is the Pi or its internet, not the boat. Check Gateways.');
  } else {
    const backlog = upGws.filter((g) => (g.spool_pending ?? 0) > 0);
    if (backlog.length) {
      add('backlog', 'check', 'A gateway has frames waiting to upload.',
        `${backlog.map((g) => `${g.name ?? g.id}: ${g.spool_pending}`).join(', ')}. Recent frames may arrive late.`);
    }
  }

  // 3 / 13. heard at all, and how recently
  const lastM = minutesSince(b.last_frame_at, now);
  if (lastM == null) {
    const drops = upGws.flatMap((g) => (g.stats?.drops ?? []).filter((d) => now / 1000 - d.last_at < 86400)
      .map((d) => `${g.name ?? g.id} heard ${d.count} on ${d.freq} MHz ${d.datr} (${dropCause(d.reason, d.datr).toLowerCase()})`));
    add('heard', 'fix', 'Land has never heard it.',
      'Check the board has power and its antenna, and that it runs the v3 firmware.' +
      (drops.length ? ` Wrong-channel packets were heard: ${drops.slice(0, 2).join('; ')}.` : ' No gateway reported wrong-channel packets.'));
  } else if (lastM > s.console_offline_minutes) {
    add('heard', 'fix', `Not heard for ${ago(b.last_frame_at, now).replace(' ago', '')}.`,
      'It may be out of range with nobody to carry it, switched off, or out of battery.' +
      (b.last_battery != null ? ` Its last battery reading was ${b.last_battery} %.` : ''));
  } else if (lastM > s.console_online_minutes) {
    add('heard', 'check', `Last heard ${ago(b.last_frame_at, now)}.`, 'Positions come every 2 minutes, so a few have been missed.');
  } else {
    add('heard', 'ok', 'Land hears it.',
      `${day.length} frame${day.length === 1 ? '' : 's'} in 24 h, the last ${ago(b.last_frame_at, now)}${b.last_gateway ? ` via ${b.last_gateway}` : ''}.`);
  }

  const last = lastAny;
  if (last) {
    // 5. journey flag
    if (last.result === 'own_position_private' || ((last.kind === 'pos' || last.kind === 'relay') && !((last.flags ?? 0) & FLAG.JOURNEY))) {
      const since = own.find((f) => (f.flags ?? 0) & FLAG.JOURNEY);
      add('journey', 'fix', 'Journey flag is off.',
        `Land keeps its own position private${since ? ` since ${clock(since.received_at)}` : ''}, so the map shows nothing new. The owner or crew turns the journey on in the BoatNode app.`);
    }
    // 6. GPS
    if (last.kind !== 'sos' && last.kind !== 'cancel' && last.kind !== 'bad') {
      if (last.result === 'no_position' || !((last.flags ?? 0) & FLAG.GPS_FIX)) {
        add('gps', 'fix', 'No GPS fix.', 'Its last frame had no position. Check the GPS antenna has open sky.');
      } else {
        add('gps', 'ok', 'GPS fix', 'in its last frame.');
      }
    }
  }

  // 7-8. signatures and clock
  const badSig = day.find((f) => f.result === 'bad_signature');
  const goodSigned = day.find((f) => (f.kind === 'sos' || f.kind === 'cancel') && (f.result === 'ok' || f.result === 'duplicate' || f.result.startsWith('canceled:')));
  if (badSig && (!goodSigned || Date.parse(badSig.received_at) > Date.parse(goodSigned.received_at))) {
    add('signature', 'fix', 'Board and database secrets differ.',
      `Its ${badSig.kind === 'cancel' ? 'cancel' : 'SOS'} ${ago(badSig.received_at, now)} was rejected, so land can't answer its SOS. Provision it again over USB.`);
  } else if (goodSigned) {
    add('signature', 'ok', 'Signatures match.', 'Its last SOS or cancel verified with the stored secret.');
  }
  const stale = day.find((f) => f.result === 'stale');
  if (stale) add('clock', 'check', 'Its clock is off.', `An SOS ${ago(stale.received_at, now)} carried a time more than 5 minutes off, usually from before the first GPS fix.`);

  // 9. battery
  const batt = b.last_battery ?? b.live_battery;
  if ((lastAny?.flags ?? 0) & FLAG.LOW_BATT || (batt != null && batt < 10)) {
    add('battery', 'check', 'Low battery.', batt != null ? `Last reading ${batt} %.` : 'The board flagged a low battery.');
  } else if (batt != null) {
    add('battery', 'ok', `Battery ${batt} %.`, '');
  }

  // 10-11. link
  const snrs = own.map((f) => f.snr).filter((x): x is number => typeof x === 'number');
  const med = median(snrs);
  if (med != null && med < SNR_RELIABLE_DB) {
    add('link', 'check', 'Weak link.',
      `Median SNR ${med.toFixed(1)} dB over 24 h; reliable is above ${SNR_RELIABLE_DB}. Check the antenna and its cable. It may start needing a neighbour to carry it.`);
  }
  const carried = day.filter((f) => f.kind === 'carried');
  if (!own.length && carried.length) {
    const via = carried[0].via_src != null ? nameOf(carried[0].via_src) : 'another boat';
    add('carried', 'info', 'Only carried, never heard directly.', `It is out of the gateway's range; ${via} carries its position. That's fine while a neighbour is near.`);
  }
  return out;
}

/** The finding to show in a list: the first fix, else the first check, else null. */
export function headline(findings: Finding[]): Finding | null {
  return findings.find((f) => f.level === 'fix') ?? findings.find((f) => f.level === 'check') ?? null;
}
