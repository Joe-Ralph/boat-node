# BoatNode admin console: design

Date: 2026-12-20
Status: draft, waiting for Joe's approval. Nothing is built yet.
Builds on: branch `claude/boatnode-hybrid-v3` (mesh v3 firmware, Pi listener, schema v11, `mesh-ingest`).

## 1. Why

The hybrid mesh design drops ChirpStack, and with it ChirpStack's console. That console was
quietly doing a lot: a registry of devices and their keys, gateway status, a live frame view,
per-device link quality and last-seen, and a place to look when a device wasn't getting through.
The early `admin/` app only shows a map, a boat page and raw tables, and it reads ChirpStack-era data.

The new console has to cover everything ChirpStack's console did for BoatNode, plus the mesh
things ChirpStack never knew about (hops, which boat carried a location, beacons, signed SOS answers),
and it has to explain why a board isn't getting through.

## 2. Decisions from the brainstorm

| # | Question | Joe's answer |
|---|---|---|
| 1 | Who uses it | Joe (sees every boat) plus village admins (see only their own village), on a laptop or a phone |
| 2 | Giving a board its mesh id and secret | Both: from the console over USB, and `provision_boat.py` kept as a backup |
| 3 | How deep debugging goes | All three: land's frame log with reject reasons, the Pi's radio view and health, and the board's own view over USB |
| 4 | SOS | Mark progress (help sent, resolved, false alarm, with who and when) plus a sound and browser notification on a new SOS |
| 5 | Frame log retention | A setting in the console, 14 days to start, older frames cleared automatically |
| 6 | Relation to the existing `admin/` app | A fresh app beside it; the old app stays until Joe switches over, and the history playback is ported |

## 3. Shape

```
boats ))) Pi (SX1302 + boatnode_gw) --HTTPS--> mesh-ingest --> Supabase (v12) <-- console/ (Next.js)
                                                                              <-- admin/ (old, untouched)
board on USB <--Web Serial (Chrome/Edge)--> console/
```

- **New app `console/`**: Next.js 16, React 19, `@supabase/ssr`, `react-leaflet`, `lucide-react`
  (the same packages `admin/` already uses, so nothing new to trust). Own folder, own deploy,
  same Supabase project. `admin/` is not changed.
- **One look, phone first**: a left sidebar on a laptop, a bottom tab bar on a phone, big touch
  targets, dark and light themes from the system setting.
- **Live updates** through Supabase Realtime on the new tables, with a 15 s refresh as a fallback.
- **Demo mode** (`NEXT_PUBLIC_BOATNODE_DEMO=1`): a simulated fleet of boats, a gateway and an SOS,
  so the console can be tried and screenshotted without a Supabase project. A banner says so.
- **Permissions live in the database**, not in the app: every new table has row-level security and
  every write goes through a function that checks the caller's role. Super admin sees and edits
  everything; a land admin sees and edits boats in their own village, frames from those boats, and
  frames from boards nobody has registered yet. Other roles get a "not an admin" page.

## 4. Screens

1. **Overview**: counts (boats online, stale, offline, not provisioned; gateways up; active SOS;
   frames and rejected frames in the last hour), a "needs attention" list (offline boats, rejected
   frames, gateway down, unknown boards heard, active SOS), and a small live map.
2. **Boats**: the registry. Search and filter by village and status. Each row: name, registration
   number, mesh id (decimal and hex), device id, village, owner, status, last heard, battery,
   signal (SNR/RSSI), path (direct or carried by which boat, hops). An "Add boat" form.
   A strip of **boards heard but not registered**, each with a "Register" button that prefills the mesh id.
3. **Boat detail**:
   - **Why isn't it connecting?**: a checklist worked out from the data (section 5), each line with
     what was seen and what to do.
   - Link quality chart (SNR/RSSI over the last 24 h), path over time (direct vs carried, by whom).
   - Its last frames, including rejected ones, with the reason.
   - Track on a map for a chosen time window.
   - Provisioning card: mesh id, whether a secret is set, when and by whom; **Provision over USB**,
     **Rotate secret**, **Unpair**; the backup script command for this boat.
   - **Read board over USB**: the board's own GPS fix, satellites, battery, link state and journey
     flag (needs the firmware `STATUS?` command, section 7).
   - Edit details: name, registration number, device id, board serial, hardware revision, village,
     owner, notes. SOS history for this boat.
4. **Gateways**: each gateway's health (up if heard from in the last 2 minutes), listener version,
   frames per minute, beacons sent, upload backlog on the Pi, upload failures, the radio settings it
   runs, and **packets heard on the wrong channel or speed, or garbled**, with what they were on.
   Editable name, location (shown on the map) and notes.
5. **Live frames**: every frame land received, newest first, streaming. Filter by type, boat,
   gateway and result. Pause. Tap a frame for the decoded fields, flags and raw hex.
6. **SOS**: one row per SOS (not per receiver): boat, when, where, reason, hops, gateway, how many
   people were alerted and how many accepted, land's answer status. Buttons: **Help sent**,
   **Resolved**, **False alarm**, each recording who and when. While the console is open, a new SOS
   plays an alarm and shows a browser notification until someone opens it.
7. **Map**: live boats coloured by status, gateways, and lines from carried boats to the boat
   carrying them. **History playback** ported from `admin/`.
8. **Settings**: frame log retention (14 days), SOS alert count and radius (existing settings),
   online/stale thresholds.

## 5. "Why isn't it connecting?" rules

Worked out by a pure function from the boat row, its recent frames, the gateways and the time, so
it can be unit-tested. In order:

1. Not provisioned (no mesh id or no secret) -> provision it.
2. Unpaired -> provision again.
3. Never heard by land -> check power, antenna, that it runs v3 firmware; check the gateway is up;
   check the gateway's wrong-channel list for a board on another frequency or speed.
4. Gateways down or upload backlog growing -> the problem is the Pi or its internet, not the boat.
5. Heard, but every location is `own_position_private` -> the journey flag is off on the board.
6. Heard, but `no_position` / no GPS-fix flag -> GPS has no fix (sky view, antenna).
7. SOS or cancel rejected `bad_signature` -> the board and database secrets differ: provision again.
8. `stale` -> the board's clock is off (no GPS time yet).
9. `unknown_boat` frames from its old mesh id -> board holds a different id than the database.
10. Low battery flag or battery under 10 %.
11. Weak link: median SNR under -7.5 dB (SF9 floor -12.5 + 5) -> antenna or distance; it may
    depend on being carried.
12. Only carried, never heard directly -> out of the gateway's range; fine while a neighbour carries it.
13. Last heard more than 5 minutes ago (positions come every 2 minutes) -> stale; more than 30 -> offline.

## 6. Backend (schema v12, `mesh-ingest`)

- **`mesh_frames`**: one row per frame land received (and one per location carried inside a relay
  frame): time, gateway, type, mesh id, seq, hops, ttl, flags, device time, SNR, RSSI, size, raw
  hex, result, carrying boat, resolved boat. Indexed by time, boat and mesh id. Pruned to the
  retention setting.
- **`mesh_gateways`** gains: location, notes, listener version, radio config, latest stats,
  upload backlog, upload failures, last error.
- **`boats`** gains: board serial, hardware revision, firmware version, notes, provisioned at/by.
- **`sos_signals`** gains: who marked the answer status and when (`acked_at` exists already).
- **Admin functions**, each checking the caller's role and village: fleet list, save boat,
  provision (the console makes the secret in the browser, as the script does, and sends it once),
  unpair, unknown boards heard, save gateway, SOS feed (grouped per SOS), set SOS answer status,
  save settings.
- **Realtime** on `mesh_frames`, `mesh_gateways`, `boat_live_locations`, `sos_signals`.
- **`mesh-ingest`** writes every frame to `mesh_frames` (including ones it can't decode), takes the
  gateway's stats with each batch, and accepts an empty batch as a heartbeat.
- Revert script for v12.

## 7. Gateway listener and firmware

- **Pi listener**: counts packets it drops (wrong frequency, wrong spreading factor, CRC failed),
  remembering what they were on; sends its stats (frames, duplicates, beacons, drops, upload
  backlog, upload failures, version, uptime, radio config) with every batch; sends a heartbeat
  every 60 s even with no traffic. Joe redeploys it on the Pi.
- **Firmware**: a `STATUS?` USB command next to `ID?` and `PROVISION`, answering one line with mesh
  id, GPS fix and satellites, battery, link state, journey flag and firmware version. It can't be
  compiled in the cloud, so Joe builds it on his laptop and checks it on the bench.

## 8. Testing

- SQL tests on a local Postgres with v1..v12 applied: each admin function as super admin, as a
  land admin of the right and the wrong village, and as a plain user; retention pruning.
- `mesh-ingest` tests extended for frame logging, stats and heartbeats; listener tests for drop
  counts and heartbeats.
- Unit tests for the diagnosis rules and the USB provisioning exchange (against a fake serial port).
- Type check, lint and production build of `console/`.
- Screenshots of every screen at phone (390x844) and desktop (1440x900) sizes in demo mode, saved to
  the project's `boatnode-admin` folder.

## 9. Not in this round

- Switching off or deleting `admin/` (Joe decides when).
- Sending SOS answer-status changes to the boat over the air: the firmware stops retrying after the
  first answer and ignores the status value, so status changes stay on land.
- Over-the-air firmware updates, user management beyond what Supabase's dashboard does.

## 10. Joe's steps after the build

1. Review the branch; say yes to a PR.
2. Apply v12 in Supabase; redeploy `mesh-ingest`.
3. Redeploy the Pi listener.
4. Build and flash the firmware with `STATUS?`.
5. Deploy `console/` with the Supabase URL and anon key.
