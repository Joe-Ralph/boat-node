"""Uploads frames to the backend's mesh-ingest function.

Frames are batched (SOS and cancels go at once). If the internet is down they
are kept in a spool file and sent when it's back, oldest first, so nothing a
boat said is lost because the harbour link dropped. The backend's answer may
carry frames to transmit (signed SOS answers), and for a Pi with a key of its
own the number it should use on the radio, if the admin console chose one.

Every post also carries the listener's stats (counters, dropped packets, upload
backlog, version, radio settings) for the admin console, and when nothing has
been sent for a minute an empty batch goes as a heartbeat, so the console can
tell "no boats talking" from "gateway down".
"""
from __future__ import annotations

import json
import logging
import os
import threading
import time
import urllib.error
import urllib.request

from .protocol import GATEWAY_MAX, GATEWAY_MIN

log = logging.getLogger("boatnode_gw")

SPOOL_MAX_LINES = 50_000
BATCH_MAX = 50
HEARTBEAT_S = 60.0
OFFLINE_AFTER_S = 120.0               # the console calls a gateway down after the same 2 minutes


class Uplink:
    def __init__(self, url: str, token: str, gateway_id: str, gateway_src: int,
                 spool_path: str, timeout_s: float = 15.0, opener=None, stats=None,
                 heartbeat_s: float = HEARTBEAT_S):
        self.url, self.token, self.gateway_id, self.gateway_src = url, token, gateway_id, gateway_src
        self.spool_path = spool_path
        self.timeout_s = timeout_s
        self._open = opener or urllib.request.urlopen
        self._lock = threading.Lock()
        self.backoff_until = 0.0
        self.failures = 0                 # in a row
        self.failures_total = 0
        self.last_error = ""
        self.last_post_at = 0.0
        self.assigned: int | None = None  # the number the console chose for this Pi
        self.stats = stats                # callable -> dict, sent with every post
        self.heartbeat_s = heartbeat_s
        os.makedirs(os.path.dirname(spool_path) or ".", exist_ok=True)

    # The spool is the queue: append first, then try to send.
    def enqueue(self, raw: bytes, snr: float, rssi: float, rx_unix: float) -> None:
        line = json.dumps({"raw": raw.hex(), "snr": snr, "rssi": rssi, "rx_at": rx_unix})
        with self._lock:
            with open(self.spool_path, "a", encoding="utf-8") as fh:
                fh.write(line + "\n")
            self._trim()

    def _trim(self) -> None:
        try:
            with open(self.spool_path, encoding="utf-8", errors="replace") as fh:
                lines = fh.readlines()
        except FileNotFoundError:
            return
        if len(lines) > SPOOL_MAX_LINES:
            with open(self.spool_path, "w", encoding="utf-8") as fh:
                fh.writelines(lines[-SPOOL_MAX_LINES:])

    def pending(self) -> int:
        try:
            with open(self.spool_path, encoding="utf-8", errors="replace") as fh:
                return sum(1 for _ in fh)
        except FileNotFoundError:
            return 0

    def flush(self, now: float | None = None) -> list[bytes]:
        """Send what's spooled. Returns frames the backend asked us to transmit."""
        now = time.time() if now is None else now
        if now < self.backoff_until:
            return []
        to_tx: list[bytes] = []
        while True:
            with self._lock:
                try:
                    with open(self.spool_path, encoding="utf-8", errors="replace") as fh:
                        lines = fh.readlines()
                except FileNotFoundError:
                    lines = []
            if not lines:
                if self.heartbeat_s and now - self.last_post_at >= self.heartbeat_s:
                    ok, tx = self._post([])
                    if self._after_post(ok, now):
                        to_tx.extend(tx)
                return to_tx
            # The power can go while a line is being written. Such a line is lost, but must not hold up the ones behind it.
            lines = lines[:BATCH_MAX]
            batch = [f for f in map(self._parse, lines) if f]
            if len(batch) < len(lines):
                log.warning("%d damaged lines in the spool, left out", len(lines) - len(batch))
            if batch:
                ok, tx = self._post(batch)
                if not self._after_post(ok, now):
                    return to_tx
                to_tx.extend(tx)
            with self._lock:
                with open(self.spool_path, encoding="utf-8", errors="replace") as fh:
                    current = fh.readlines()
                with open(self.spool_path, "w", encoding="utf-8") as fh:
                    fh.writelines(current[len(lines):])

    @staticmethod
    def _parse(line: str) -> dict | None:
        """A frame from the spool. Half a line can have the next frame, perhaps an SOS, on its end."""
        for at in (0, line.rfind('{"raw"')):
            try:
                f = json.loads(line[at:]) if at >= 0 else None
                if isinstance(f, dict) and isinstance(f.get("raw"), str):
                    return f
            except ValueError:
                pass
        return None

    def offline(self, now: float) -> bool:
        """Nothing gets through to the backend: since the start, or for a while now."""
        return self.last_post_at == 0.0 or (self.failures > 0 and now - self.last_post_at > OFFLINE_AFTER_S)

    def _after_post(self, ok: bool, now: float) -> bool:
        if not ok:
            self.failures += 1
            self.failures_total += 1
            self.backoff_until = now + min(300.0, 2.0 ** min(self.failures, 8))
            return False
        self.failures = 0
        self.last_post_at = now
        return True

    def _stats(self) -> dict | None:
        if not self.stats:
            return None
        try:
            out = dict(self.stats())
        except Exception as e:            # stats must never stop an upload
            out = {"stats_error": str(e)[:100]}
        out.update(spool_pending=self.pending(), uplink_failures=self.failures,
                   uplink_failures_total=self.failures_total, last_error=self.last_error)
        return out

    def _post(self, frames: list[dict]) -> tuple[bool, list[bytes]]:
        payload = {"gateway_id": self.gateway_id, "gateway_src": self.gateway_src, "frames": frames}
        stats = self._stats()
        if stats is not None:
            payload["stats"] = stats
        body = json.dumps(payload).encode()
        try:
            req = urllib.request.Request(self.url, data=body, method="POST", headers={
                "content-type": "application/json",
                "x-gateway-token": self.token,
            })
            with self._open(req, timeout=self.timeout_s) as resp:
                data = json.loads(resp.read().decode() or "{}")
            if not isinstance(data, dict):
                raise ValueError("unexpected answer")
            tx = [bytes.fromhex(h) for h in data.get("tx") or [] if isinstance(h, str)]
        except (urllib.error.URLError, OSError, ValueError) as e:
            self.last_error = f"{type(e).__name__}: {e}"[:200]
            if getattr(e, "code", None) == 401:
                self.last_error = "land refuses this gateway's key (BOATNODE_GATEWAY_TOKEN)"
            if not self.failures:
                log.warning("upload failed, frames wait here: %s", self.last_error)
            return False, []
        mine = data.get("gateway")
        src = mine.get("src") if isinstance(mine, dict) else None
        if isinstance(src, int) and GATEWAY_MIN <= src <= GATEWAY_MAX:
            self.assigned = src
        return True, tx
