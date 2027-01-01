# BoatNode land gateway listener (phase 2)

Runs on the Raspberry Pi 5 with the Elecrow LR1302 (SX1302) HAT and replaces
ChirpStack for the boats. The SX1302's packet forwarder (`lora_pkt_fwd`) keeps
running; it now listens on the boats' private channel and hands packets to
this listener over UDP instead of to the ChirpStack gateway bridge.

```
boats ))) SX1302 HAT -- lora_pkt_fwd --UDP 127.0.0.1:1700--> boatnode_gw --HTTPS--> Supabase mesh-ingest
                    <-- beacon every 30 s, signed SOS answers ---------
```

What it does
- Passes every boat frame (location, relay bundle, SOS, cancel) to the backend.
  If the internet drops, frames wait in a spool file and go when it's back: it tries at least once a minute.
  An SOS or a cancel tries at once, then every 5 s, and goes before everything else that waits.
- At the start of every 30 s of GPS time sends the beacon: the time, how often the
  fleet should send, and 8 of the boats it hears directly, in turn. Boats use this
  to decide whether they're in range. Right after it, a map of whose locations of
  the last send cycle have arrived, so that boats carry again only what is missing.
- Says in both whether it reaches the backend. While it doesn't, the boats in range say what it has once more, where their
  frames have room, for another Pi to hear, and after 5 minutes stop showing "you're being tracked" (their light,
  `docs/boatnode-light.md`). What it hears meanwhile still goes up later.
- With other Pis on the coast, sends both in a second of its own, set by its number (see
  "Another village's Pi").
- Sends land's signed answer to an SOS as soon as the backend returns it, again
  after 4.5 s, and once more in its next 30 s window.
- Turns the short bundles boats send into relay frames, so the backend sees nothing new.
- Goes by the boats' GPS time if this computer's clock is more than 0.1 s off.
  Run NTP or chrony all the same: until boats are heard, its own clock is all it has.
- Holds no boat secrets: the backend checks and signs SOS frames.
- Signs in with a key of its own, and takes its number from the console if one was chosen there (needs schema v13).
- Reports to the admin console (needs schema v12): its version, counters, upload
  backlog and errors, its radio settings, and packets it heard but dropped (wrong
  frequency or spreading factor, failed CRC, not a v3 frame), with what they were
  on. These ride on every upload; with no traffic it sends an empty heartbeat
  every 60 s, so the console can tell a quiet sea from a dead gateway.

Needs only Python 3.9+ (standard library).

## Install on the Pi

1. Back up the packet forwarder's config, then put the mesh one in its place
   (same folder as `reset_lgw.sh`, usually `~/sx1302_hal/packet_forwarder/`):

   ```
   cp global_conf.json global_conf.json.lorawan-backup
   cp /path/to/repo/gateway/pi-listener/deploy/global_conf.mesh.json global_conf.json
   ```

   Changes from your ChirpStack config: `lorawan_public: false` (boats use sync
   word 0x12), one channel at 865.2 MHz (radio 0 at 865.55 MHz, IF -350 kHz),
   the other LoRaWAN channels off, server address 127.0.0.1:1700 unchanged.

2. Stop the ChirpStack gateway bridge so the listener can use UDP port 1700:

   ```
   sudo systemctl disable --now chirpstack-gateway-bridge
   ```

   To go back to LoRaWAN, restore the backup config and re-enable the bridge.

3. Install the listener:

   ```
   sudo useradd --system --no-create-home boatnode
   sudo mkdir -p /opt/boatnode-gateway
   sudo cp -r boatnode_gw /opt/boatnode-gateway/
   sudo cp deploy/boatnode-gateway.env.example /etc/boatnode-gateway.env
   sudo chmod 600 /etc/boatnode-gateway.env      # then fill in URL, id, key and number
   sudo cp deploy/boatnode-gateway.service /etc/systemd/system/
   sudo systemctl daemon-reload
   sudo systemctl enable --now boatnode-gateway
   sudo systemctl restart lora_pkt_fwd             # or however you start the forwarder
   journalctl -u boatnode-gateway -f               # one line per frame heard
   ```

## Another village's Pi

Needs schema v13 and the mesh-ingest that goes with it (`supabase/functions/mesh-ingest/README.md`).

1. **In the console:** Gateways, Add a gateway. Fill in its name, village and position. It proposes the number whose turn on the
   radio is used farthest away. Save, and it makes a key and shows three lines, once.
2. **On the Pi:** do "Install on the Pi" above, and put those three lines into `/etc/boatnode-gateway.env` in
   place of the ones there:

   ```
   BOATNODE_GATEWAY_ID=kovalam-1
   BOATNODE_GATEWAY_TOKEN=bng_...
   BOATNODE_GATEWAY_SRC=0xFFF1
   ```

3. **Its clock:** `timedatectl` must say "System clock synchronized: yes". Pis that take turns must agree on the time to about 0.1 s.
4. `sudo systemctl restart boatnode-gateway`. It shows as up in the console within a minute.

Several Pis in one village work the same way: each has its own id, number and key.

**Before you use a number whose turn isn't the first** (any but 0xFFF0, 0xFFF4, 0xFFF8, 0xFFFC), give every boat the
firmware from this branch: `docs/boatnode-v3-slots.md`, part 12, says why.

**A new number later:** choose it in the console. The Pi takes it with its next report and keeps it in
`/var/lib/boatnode-gateway/number.json`. Changing `BOATNODE_GATEWAY_SRC` on the Pi afterwards wins over that file until the
console gives it the number again.

## A Pi that already runs, from the shared key to its own

Nothing is cut off on the way: the shared key goes on working until you turn it off.

1. Update the listener: copy `boatnode_gw` again (step 3 of the install) and restart. The console shows version 0.5.0.
2. In the console, set the Pi's village and position, then press Make its key, and put the lines on the Pi as above. Restart.
3. The console now says it signs in with its own key. From then on the shared key no longer works for that Pi's id.
4. When every Pi has its own, turn the shared key off at the bottom of Gateways. It names any Pi that would be cut off.

A Pi that is stolen: Cancel its key. The others go on. If the internet was down, what the Pi kept waits in its spool until it is let in.

## Bench check before the sea

- Boats on the bench (`boatnode_v1_bench` firmware) should turn green within about
  two minutes: that proves beacons go out on the private sync word and land hears them.
- If boats never turn green but the journal shows their frames, the SX1302 is
  receiving on 0x12 but not sending beacons with it. The fallback is the
  `bench_gateway` firmware on a spare BoatNode board, attached to the Pi over USB.

## Tests

```
cd gateway/pi-listener
python3 -m unittest discover -s tests -t .
```

The tests decode frames made by the firmware's own encoder
(`protocol/fixtures/v3_frames.json`), check the beacon is byte-identical to the
firmware's, and run the whole path: a fake packet forwarder over UDP, this
listener, and a fake backend over HTTP.
