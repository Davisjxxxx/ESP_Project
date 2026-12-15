"""One home camera. Commands expire in RAM, including when the server restarts."""
import math
import secrets
import time

from fastapi import HTTPException, Request

RING_SECONDS = 30
MAX_ID = (1 << 30) - 1


def require_local(request: Request):
    if not request.client or request.client.host not in ("127.0.0.1", "::1"):
        raise HTTPException(403, "Use the home computer")


class Locator:
    def __init__(self):
        self.command = 0
        self.deadline = 0.0
        self.last_seen = None
        self.state = "idle"

    def _remaining(self, now):
        if self.command and self.deadline <= now:
            if self.state in ("waiting", "ringing", "stopping"):
                self.state = "expired"
            self.command = 0
        return max(0, int((self.deadline - now) * 1000))

    def status(self):
        now = time.monotonic()
        left = self._remaining(now)
        age = None if self.last_seen is None else int(now - self.last_seen)
        return {"state": self.state, "seconds": math.ceil(left / 1000), "last_seen_s": age}

    def ring(self):
        self.command = secrets.randbelow(MAX_ID) + 1
        self.deadline = time.monotonic() + RING_SECONDS
        self.state = "waiting"
        return self.status()

    def stop(self):
        self._remaining(time.monotonic())
        if self.command:
            self.state = "stopping"
        return self.status()

    def poll(self, ack, phase):
        now = self.last_seen = time.monotonic()
        left = self._remaining(now)
        # Phase 1 is reported only after the audio driver has played a chime.
        # A stop is final for this command. A late acknowledgement cannot restart it.
        if self.command and ack == self.command and phase in (2, 3):
            self.state = "stopped" if phase == 2 else "speaker_error"
            self.command = 0
            self.deadline = 0.0
        elif self.state == "stopping" and phase == 0:
            self.command = 0
            self.deadline = 0.0
            self.state = "stopped"
        elif self.command and ack == self.command and phase == 1 and self.state != "stopping":
            self.state = "ringing"
        if self.state == "stopping" or not self.command or not left:
            return {"id": 0, "ms": 0}
        return {"id": self.command, "ms": left}
