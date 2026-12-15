import asyncio

import httpx
import pytest

from app import config, locator
from app.main import app


def test_ring_requires_matching_audio_confirmation_and_cannot_restart():
    loc = locator.Locator()
    assert loc.status()["last_seen_s"] is None
    assert loc.ring()["state"] == "waiting"
    command = loc.poll(0, 0)
    assert 0 < command["ms"] <= 30000
    tag = command["id"]
    assert tag > 0
    loc.poll(0, 1)
    assert loc.status()["state"] == "waiting"
    loc.poll(tag, 1)
    assert loc.status()["state"] == "ringing"
    assert loc.stop()["state"] == "stopping"
    assert loc.poll(tag, 1) == {"id": 0, "ms": 0}
    assert loc.status()["state"] == "stopping"
    loc.poll(0, 0)
    assert loc.status()["state"] == "stopped"
    assert loc.poll(tag, 1)["id"] == 0


@pytest.mark.parametrize("phase,expected", [(2, "stopped"), (3, "speaker_error")])
def test_local_cancel_or_failed_speaker(phase, expected):
    loc = locator.Locator()
    loc.ring()
    tag = loc.poll(0, 0)["id"]
    assert not loc.poll(tag, phase)["id"]
    assert loc.status()["state"] == expected
    assert not loc.poll(tag, 1)["id"]


def test_late_camera_does_not_ring(monkeypatch):
    loc = locator.Locator()
    loc.ring()
    monkeypatch.setattr(locator.time, "monotonic", lambda: loc.deadline + 1)
    assert loc.poll(0, 0) == {"id": 0, "ms": 0}
    assert loc.status()["state"] == "expired"


def test_only_local_authenticated_controls_and_authenticated_camera(monkeypatch):
    monkeypatch.setattr(config, "DEVICE_KEY", "test-only")
    monkeypatch.setattr(app.state, "locator", locator.Locator(), raising=False)

    async def check():
        for host in ("127.0.0.1", "192.0.2.3"):
            transport = httpx.ASGITransport(app=app, client=(host, 1010))
            async with httpx.AsyncClient(transport=transport, base_url="http://test") as c:
                for name, verb in (("ring", "POST"), ("stop", "POST"), ("status", "GET"), ("poll", "GET")):
                    path = "/locator/" + name
                    assert (await c.request(verb, path)).status_code == 401
                    reply = await c.request(verb, path, headers={"X-Device-Key": config.DEVICE_KEY})
                    assert reply.status_code == (200 if name == "poll" or host == "127.0.0.1" else 403)
                assert (await c.get("/locator/poll?phase=8", headers={"X-Device-Key": config.DEVICE_KEY})).status_code == 422
    asyncio.run(check())
