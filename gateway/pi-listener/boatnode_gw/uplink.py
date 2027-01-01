"""Uploads frames to the backend's mesh-ingest function.

Frames are batched. If the internet is down they are kept in a spool file and
sent when it's back, oldest first, so nothing a boat said is lost because the
harbour link dropped. SOS and cancels go at once and before everything else. The backend's answer may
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
OFFLINE_AFTER_S = 10.0                # what a boat said is on land a few seconds later; if it takes longer, something is wrong
RETRY_MAX_S = 60.0                    # without internet: try again at least this often,
SOS_TRIES = 100                       # the backend was reached but could not store it: so often, then give up
RETRY_SOS_S = 5.0                     # and while an SOS or a cancel waits, this often


class Uplink:
    def __init__(self, url: str, token: str, gateway_id: str, gateway_src: int,
                 spool_path: str, timeout_s: float = 15.0, opener=None, stats=None,
                 heartbeat_s: float = HEARTBEAT_S):
        self.url, self.token, self.gateway_id, self.gateway_src = url, token, gateway_id, gateway_src
        self.spool_path = spool_path
        self.urgent_path = spool_path + ".sos"
        self.timeout_s = timeout_s
        self._open = opener or urllib.request.urlopen
        self._lock = threading.Lock()
        self.backoff_until = 0.0
        self.failures = 0                 # in a row
        self.failures_total = 0
        self.last_error = ""
        self.last_post_at = 0.0
        self.more = False
        self._errors: set[int] = set()    # places in the last batch that the backend had trouble with
        self.clock = time.monotonic       # Service puts its own here
        self.through = self.clock()       # what was heard before this moment has reached the backend, SOS apart
        self.assigned: int | None = None  # the number the console chose for this Pi
        self.stats = stats                # callable -> dict, sent with every post
        self.heartbeat_s = heartbeat_s
        os.makedirs(os.path.dirname(spool_path) or ".", exist_ok=True)

    # The spool is the queue: append first, then try to send. SOS and cancels have one of their own, which goes first.
    def enqueue(self, raw: bytes, snr: float, rssi: float, rx_unix: float, urgent: bool = False) -> None:
        line = json.dumps({"raw": raw.hex(), "snr": snr, "rssi": rssi, "rx_at": rx_unix})
        path = self.urgent_path if urgent else self.spool_path
        with self._lock:
            with open(path, "a", encoding="utf-8") as fh:
                fh.write(line + "\n")
            if urgent:
                self.backoff_until = 0.0      # the internet may be back: an SOS doesn't wait to find out
            lines = self._read(path)
            if len(lines) > SPOOL_MAX_LINES:
                with open(path, "w", encoding="utf-8") as fh:
                    fh.writelines(lines[-SPOOL_MAX_LINES:])

    @staticmethod
    def _read(path: str) -> list[str]:
        try:
            with open(path, encoding="utf-8", errors="replace") as fh:
                return fh.readlines()
        except FileNotFoundError:
            return []

    def pending(self) -> int:
        return len(self._read(self.urgent_path)) + len(self._read(self.spool_path))

    def flush(self, now: float | None = None) -> list[bytes]:
        """Send what's spooled. Returns frames the backend asked us to transmit, as soon as it has any: what still
        waits then goes with the next call (`more`)."""
        now = time.time() if now is None else now
        self.more = False
        if 0 < self.backoff_until - now <= RETRY_MAX_S:      # further off: this computer's clock was set back
            return []
        again: list[str] = []                 # SOS that the backend could not store just now: with the next call
        while True:
            began = self.clock()
            with self._lock:
                path = self.urgent_path
                lines = self._read(path)
                if lines == again:
                    path = self.spool_path
                    lines = self._read(path)
            if not lines:
                tx: list[bytes] = []
                if self.heartbeat_s and now - self.last_post_at >= self.heartbeat_s:
                    ok, tx = self._post([])
                    if not self._after_post(ok, now):
                        return []
                self.through = began
                return tx
            # The power can go while a line is being written. Such a line is lost, but must not hold up the ones behind it.
            last = path == self.spool_path and len(lines) <= BATCH_MAX
            lines = lines[len(again):][:BATCH_MAX] if path == self.urgent_path else lines[:BATCH_MAX]
            taken = len(lines) + (len(again) if path == self.urgent_path else 0)
            batch = [f for f in map(self._parse, lines) if f]
            if len(batch) < len(lines):
                log.warning("%d damaged lines in the spool, left out", len(lines) - len(batch))
            tx = []
            if batch:
                ok, tx = self._post(batch)
                if not self._after_post(ok, now):
                    return []
            with self._lock:
                current = self._read(path)
                with open(path, "w", encoding="utf-8") as fh:
                    if path == self.urgent_path:
                        again += self._not_stored(batch)
                        fh.writelines(again)
                    fh.writelines(current[taken:])
            if last:
                self.through = began
            if tx:
                self.more = True
                return tx

    def _not_stored(self, batch: list[dict]) -> list[str]:
        out = []
        for f in (batch[i] for i in sorted(self._errors) if i < len(batch)):
            f["tries"] = f.get("tries", 0) + 1
            if f["tries"] < SOS_TRIES:
                out.append(json.dumps(f) + "\n")
            else:
                log.error("the backend never stored this SOS or cancel: %s", f["raw"])
        return out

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

    def offline(self) -> bool:
        """What boats say now stays here: nothing got through since the start, or not for some seconds, or much from
        before still waits."""
        return self.last_post_at == 0.0 or self.clock() - self.through > OFFLINE_AFTER_S

    def _after_post(self, ok: bool, now: float) -> bool:
        if not ok:
            self.failures += 1
            self.failures_total += 1
            with self._lock:
                most = RETRY_SOS_S if self._read(self.urgent_path) else RETRY_MAX_S
                self.backoff_until = now + min(most, 2.0 ** min(self.failures, 8))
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
        results = data.get("results")
        self._errors = {r["i"] for r in results if isinstance(r, dict) and r.get("result") == "error" and isinstance(r.get("i"), int)} \
            if isinstance(results, list) else set()
        mine = data.get("gateway")
        src = mine.get("src") if isinstance(mine, dict) else None
        if isinstance(src, int) and GATEWAY_MIN <= src <= GATEWAY_MAX:
            self.assigned = src
        return True, tx
