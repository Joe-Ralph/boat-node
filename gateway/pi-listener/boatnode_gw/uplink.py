"""Uploads frames to the backend's mesh-ingest function.

Frames are batched (SOS and cancels go at once). If the internet is down they
are kept in a spool file and sent when it's back, oldest first, so nothing a
boat said is lost because the harbour link dropped. The backend's answer may
carry frames to transmit (signed SOS answers).
"""
from __future__ import annotations

import json
import os
import threading
import time
import urllib.error
import urllib.request

SPOOL_MAX_LINES = 50_000
BATCH_MAX = 50


class Uplink:
    def __init__(self, url: str, token: str, gateway_id: str, gateway_src: int,
                 spool_path: str, timeout_s: float = 15.0, opener=None):
        self.url, self.token, self.gateway_id, self.gateway_src = url, token, gateway_id, gateway_src
        self.spool_path = spool_path
        self.timeout_s = timeout_s
        self._open = opener or urllib.request.urlopen
        self._lock = threading.Lock()
        self.backoff_until = 0.0
        self.failures = 0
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
            with open(self.spool_path, encoding="utf-8") as fh:
                lines = fh.readlines()
        except FileNotFoundError:
            return
        if len(lines) > SPOOL_MAX_LINES:
            with open(self.spool_path, "w", encoding="utf-8") as fh:
                fh.writelines(lines[-SPOOL_MAX_LINES:])

    def pending(self) -> int:
        try:
            with open(self.spool_path, encoding="utf-8") as fh:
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
                    with open(self.spool_path, encoding="utf-8") as fh:
                        lines = fh.readlines()
                except FileNotFoundError:
                    return to_tx
            if not lines:
                return to_tx
            batch = [json.loads(l) for l in lines[:BATCH_MAX] if l.strip()]
            ok, tx = self._post(batch)
            if not ok:
                self.failures += 1
                self.backoff_until = now + min(300.0, 2.0 ** min(self.failures, 8))
                return to_tx
            self.failures = 0
            to_tx.extend(tx)
            with self._lock:
                with open(self.spool_path, encoding="utf-8") as fh:
                    current = fh.readlines()
                with open(self.spool_path, "w", encoding="utf-8") as fh:
                    fh.writelines(current[len(batch):])

    def _post(self, frames: list[dict]) -> tuple[bool, list[bytes]]:
        body = json.dumps({"gateway_id": self.gateway_id, "gateway_src": self.gateway_src,
                           "frames": frames}).encode()
        try:
            req = urllib.request.Request(self.url, data=body, method="POST", headers={
                "content-type": "application/json",
                "x-gateway-token": self.token,
            })
            with self._open(req, timeout=self.timeout_s) as resp:
                data = json.loads(resp.read().decode() or "{}")
        except (urllib.error.URLError, OSError, ValueError):
            return False, []
        return True, [bytes.fromhex(h) for h in data.get("tx", []) if isinstance(h, str)]
