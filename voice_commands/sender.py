"""TCP sender for companion-call events to the F4SE plugin.

Per detection, opens a short-lived connection to localhost:<port>, writes one
line "CALL <name>\\n", and closes. Failures are silent (rate-limited stderr
warning so the listener keeps running even when the game isn't open).

Wire format is intentionally plain text rather than JSON: the C++ side reads
lines and checks a fixed prefix, no parser needed. Promote to JSON if we add
fields beyond a single name.
"""

import socket
import sys
import time

DEFAULT_HOST = "127.0.0.1"
DEFAULT_PORT = 31415
CONNECT_TIMEOUT = 0.2  # seconds — keep tight; we don't want to stall the listener


class EventSender:
    def __init__(self, host: str = DEFAULT_HOST, port: int = DEFAULT_PORT, enabled: bool = True):
        self.host = host
        self.port = port
        self.enabled = enabled
        self._last_warn = 0.0
        # {name: (plugin, refID)} for custom companions (custom_companions.json).
        # When a call fires for one of these, the plugin+refID ride along so the
        # plugin can resolve a name it doesn't have baked in.
        self.custom: dict[str, tuple[str, str]] = {}

    def call(self, name: str) -> bool:
        info = self.custom.get(name)
        if info:
            plugin, refid = info
            # tab-delimited so spaces in names survive: "CALL <name>\t<plugin>\t<refID>"
            return self._send_line(f"CALL {name}\t{plugin}\t{refid}")
        return self._send("CALL", name)

    def command(self, name: str) -> bool:
        return self._send("CMD", name)

    def _send(self, kind: str, name: str) -> bool:
        return self._send_line(f"{kind} {name}")

    def _send_line(self, payload: str) -> bool:
        if not self.enabled:
            return False
        line = f"{payload}\n".encode("ascii", errors="ignore")
        try:
            with socket.create_connection((self.host, self.port), timeout=CONNECT_TIMEOUT) as s:
                s.sendall(line)
            return True
        except OSError as e:
            self._warn(f"send to {self.host}:{self.port} failed ({type(e).__name__})")
            return False

    def _warn(self, msg: str) -> None:
        now = time.monotonic()
        if now - self._last_warn > 5.0:
            print(f"[sender] {msg}", file=sys.stderr)
            self._last_warn = now
