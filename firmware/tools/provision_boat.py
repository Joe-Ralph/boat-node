#!/usr/bin/env python3
"""Give a BoatNode its mesh id and secret, and tell the backend the same.

Land can only check a boat's SOS (and sign its answer) if the backend knows
that boat's 16-byte secret. This script, run on a laptop with the board on USB:

  1. picks the next free mesh id (or uses --src),
  2. makes a fresh random secret,
  3. stores both against the boat in Supabase (mesh_provision_boat, service role),
  4. writes both into the board over USB ("PROVISION <id> <hex>"); the board restarts.

The secret is never printed. Re-running for the same boat replaces both.

  pip install pyserial
  export SUPABASE_URL=https://YOUR-PROJECT.supabase.co
  export SUPABASE_SERVICE_ROLE_KEY=...        # keep this off shared machines
  python3 provision_boat.py --port /dev/ttyUSB0 --boat-id <boats.id uuid>
"""
from __future__ import annotations

import argparse
import json
import os
import secrets
import sys
import time
import urllib.request

ADDR_BOAT_MAX = 0xFFEF


def rest(method: str, path: str, body: dict | None = None):
    url = os.environ["SUPABASE_URL"].rstrip("/") + path
    key = os.environ["SUPABASE_SERVICE_ROLE_KEY"]
    req = urllib.request.Request(url, method=method, data=json.dumps(body).encode() if body is not None else None,
                                 headers={"apikey": key, "authorization": f"Bearer {key}",
                                          "content-type": "application/json"})
    with urllib.request.urlopen(req, timeout=20) as r:
        raw = r.read().decode()
    return json.loads(raw) if raw else None


def next_free_src() -> int:
    """As the console's admin_next_mesh_src: land's map has 232 places, and other gateways send in the last slots of each 30 s."""
    used: set[int] = set()
    while True:
        rows = rest("GET", f"/rest/v1/boats?select=mesh_src_id&mesh_src_id=gt.{max(used, default=-1)}&order=mesh_src_id&limit=1000")
        if not rows:
            break
        used.update(r["mesh_src_id"] for r in rows)
    return pick_src(used)


def pick_src(used: set[int]) -> int:
    places = {s % 232 for s in used}
    good = [s for s in range(1, 232) if s not in places]
    for s in sorted(good, key=lambda s: (s % 57 >= 51, s)):
        return s
    for s in range(232, ADDR_BOAT_MAX + 1):
        if s % 57 < 51 and s not in used:
            return s
    raise SystemExit("no free mesh ids left")


def board_command(port: str, line: str, expect: str, timeout_s: float = 5.0) -> str:
    import serial  # pyserial
    with serial.Serial(port, 115200, timeout=0.2) as s:
        time.sleep(2.0)                      # opening the port may reset the ESP32
        s.reset_input_buffer()
        s.write((line + "\n").encode())
        end = time.time() + timeout_s
        while time.time() < end:
            got = s.readline().decode(errors="replace").strip()
            if got.startswith(expect) or got.startswith("ERR"):
                return got
    return ""


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", required=True, help="serial port of the board, e.g. /dev/ttyUSB0 or COM5")
    ap.add_argument("--boat-id", required=True, help="the boat's id (uuid) in the boats table")
    ap.add_argument("--src", type=int, help="mesh id to use (default: next free)")
    args = ap.parse_args()

    current = board_command(args.port, "ID?", "ID ")
    if not current:
        sys.exit("The board didn't answer on that port. Check the cable and the port name.")
    print(f"Board answered ({current}).")

    src = args.src or next_free_src()
    if not 1 <= src <= ADDR_BOAT_MAX:
        sys.exit("mesh id must be 1..65519")
    secret_hex = secrets.token_hex(16)

    rest("POST", "/rest/v1/rpc/mesh_provision_boat",
         {"p_boat_id": args.boat_id, "p_src": src, "p_secret_hex": secret_hex})
    print(f"Backend: boat {args.boat_id} now has mesh id {src}.")

    reply = board_command(args.port, f"PROVISION {src} {secret_hex}", "OK")
    if reply != "OK":
        sys.exit(f"The board didn't confirm ({reply or 'no answer'}). Run this again to retry.")
    print("Board: stored, restarting. Done.")


if __name__ == "__main__":
    main()
