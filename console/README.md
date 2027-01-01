# BoatNode console

The live dashboard that replaces ChirpStack's console for the BoatNode v3 mesh.
It sits beside `admin/` (which stays as it is) and works on a laptop or a phone.

Design: `docs/superpowers/specs/2026-12-20-boatnode-admin-console-design.md`.

## One village at a time

The picker at the top shows the whole coast or one village, on every screen: its boats, its Pis, the packets of its boats and, for boards
nobody has registered, what its Pis heard. The browser remembers the choice. An SOS from any village always shows and sounds,
whichever is picked. Village admins have no picker: they see their own village, and the database enforces it.

A Pi without a village shows only under "All villages". After schema v13 set the village of each Pi once, under
Gateways, Edit, or its village admins don't see it.

## Screens

| Screen | What it does |
| --- | --- |
| Overview | Boats heard now, active SOS, gateways up, rejected frames; a "needs attention" list built from each boat's checklist; mini map; latest frames. |
| Boats | Every boat with its mesh id, state, last heard, path (direct, hops, carried by), SNR and battery. Unregistered boards land hears, with Register. |
| Add a boat | Details (name, registration, village, owner, device id, board serial, hardware), then provision over USB. |
| Boat | "Why isn't it connecting?" checklist, facts, read the board over USB (`STATUS?`), provision again, unpair, 24 h signal chart, its frames with a byte-level inspector. |
| Gateways | Each Pi: up or down, listener version, radio settings, counters, spool backlog, upload errors, and packets it dropped (wrong frequency, wrong SF, CRC) with a likely cause. Super admins add a gateway, edit its name, village, place and number on the radio, make or cancel its key, and turn the shared key off. |
| Live frames | Every frame land logged with land's result and reason. Filter by boat, kind, gateway, rejected only; pause; inspect. |
| SOS | Active SOS with Help sent, Resolved and False alarm marks (who and when), an alarm sound and browser notifications, and the history. |
| Map | Live positions coloured by state, gateways, dashed lines for carried positions, and history playback up to 31 days. |
| Settings | Frame log retention (14 days to start), online and offline thresholds, gateway down threshold, SOS sound, and the admins: who they are, appoint one for a village by the address they sign in to the app with, move or remove one. Super admin only. |

Village admins (`land_admin`) see and change only their own village's boats, and see only its gateways and packets; the database enforces it.
Only `land_admin` and `super_admin` accounts can sign in.

## Needs

- Schema v12, v13 and v14 applied, in that order (`backend/migrations/`). v14 may also go in first. With v15 an SOS shows when it was sent, if it came late.
- mesh-ingest redeployed (it writes the frame log and gateway health, and knows the keys).
- Pi listener 0.4.0 (takes its number from the console; 0.3.0 reports drops and health, and can use a key of its own too).
- Firmware with `STATUS?` for the full USB read-out; older boards still answer `ID?` and can be provisioned.

## Run

```sh
cp .env.example .env.local      # fill in the Supabase URL and anon key
npm ci
npm run dev                     # http://localhost:3000
```

Without the Supabase values, or with `NEXT_PUBLIC_BOATNODE_DEMO=1`, it runs on a simulated fleet:
a few boats with problems to diagnose, two gateways (one down), an active SOS and a simulated USB board.

## Check

```sh
npm run typecheck && npm run lint && npm test && npm run build
```

USB provisioning needs Chrome or Edge on a laptop (Web Serial). `firmware/tools/provision_boat.py` stays as the backup.
The secret is made in the browser, saved to land first, then written to the board; it is never shown or logged.
