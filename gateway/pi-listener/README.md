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
  If the internet drops, frames wait in a spool file and go when it's back.
- At the start of every 30 s of GPS time sends the beacon: the time, how often the
  fleet should send, and 8 of the boats it hears directly, in turn. Boats use this
  to decide whether they're in range. Right after it, a map of whose locations of
  the last send cycle have arrived, so that boats carry again only what is missing.
- Sends land's signed answer to an SOS as soon as the backend returns it, again
  after 4.5 s, and once more in its next 30 s window.
- Turns the short bundles boats send into relay frames, so the backend sees nothing new.
- Goes by the boats' GPS time if this computer's clock is more than 0.1 s off.
  Run NTP or chrony all the same: until boats are heard, its own clock is all it has.
- Holds no boat secrets: the backend checks and signs SOS frames.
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
   sudo chmod 600 /etc/boatnode-gateway.env      # then fill in URL + token
   sudo cp deploy/boatnode-gateway.service /etc/systemd/system/
   sudo systemctl daemon-reload
   sudo systemctl enable --now boatnode-gateway
   sudo systemctl restart lora_pkt_fwd             # or however you start the forwarder
   journalctl -u boatnode-gateway -f               # one line per frame heard
   ```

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
