import asyncio
import base64
import io
import json
import shutil

import httpx
import pytest
from fastapi.testclient import TestClient
from PIL import Image

from app import config, lesson, vision
from app.main import app



def photo(w=640, h=480, orientation=None):
    """White, with a red top left corner. `orientation` is the tag the device writes when it is held another way."""
    picture = Image.new("RGB", (w, h), "white")
    picture.paste((255, 0, 0), (0, 0, w // 4, h // 4))
    out, exif = io.BytesIO(), Image.Exif()
    if orientation:
        exif[0x0112] = orientation
    picture.save(out, "JPEG", exif=exif)
    return out.getvalue()


JPEG = photo()
pytestmark = pytest.mark.skipif(not shutil.which("ffmpeg"), reason="ffmpeg not installed")


class Ollama:
    """Fake Ollama. Set `.answer` to a dict, a raw string, or an exception."""

    def __init__(self):
        self.answer = {"main_object": "banana", "objects": ["banana"]}
        self.requests = []
        self.warmup = None

    def __call__(self, request):
        if request.url.path == "/api/generate":
            self.warmup = json.loads(request.content)
            return httpx.Response(200, json={})
        self.requests.append(json.loads(request.content))
        if isinstance(self.answer, Exception):
            raise self.answer
        content = self.answer if isinstance(self.answer, str) else json.dumps(self.answer)
        return httpx.Response(200, json={"message": {"content": content}})


@pytest.fixture
def server(fake_tts, monkeypatch):
    ollama = Ollama()
    real = httpx.AsyncClient
    monkeypatch.setattr("app.main.httpx.AsyncClient", lambda **kw: real(**(kw or {"transport": httpx.MockTransport(ollama)})))
    monkeypatch.setattr(config, "DEVICE_KEY", "secret")
    with TestClient(app, headers={"X-Device-Key": "secret"}) as client:
        yield client, ollama


def validate(client, attempt=1, body=JPEG, quest="banana"):
    return client.post(f"/quest/validate?quest_id={quest}&attempt={attempt}", content=body,
                       headers={"Content-Type": "image/jpeg"})


def test_key_is_required(server):
    client, _ = server
    for path in ("/health", "/quest/next", "/tts/fallback?word=truck", "/audio/banana-0123456789/lesson.wav"):
        assert client.get(path, headers={"X-Device-Key": "nope"}).status_code == 401


def test_quest_next_serves_a_playable_pack(server):
    client, _ = server
    pack = client.get("/quest/next").json()
    assert set(pack) == {"quest_id", "word", "syllables", "clips"}
    assert set(pack["clips"]) == {"prompt", "praise", "retry", "practice", "lesson"}
    for clip in pack["clips"].values():
        wav = client.get(clip["url"])
        assert wav.status_code == 200 and len(wav.content) == clip["bytes"]


def test_quests_do_not_repeat_back_to_back(server):
    client, _ = server
    seen = [client.get("/quest/next").json()["quest_id"] for _ in range(6)]
    assert len(set(seen)) == 6


def test_quests_can_target_one_sound(server):
    client, _ = server
    words = {client.get("/quest/next?cue=sh").json()["word"] for _ in range(4)}
    assert words <= {"shoe", "toothbrush"}
    assert client.get("/quest/next?cue=zzz").status_code == 404


def test_found(server):
    client, ollama = server
    assert validate(client).json()["outcome"] == "found"
    sent = ollama.requests[0]
    assert sent["messages"][0]["images"]


def what_the_model_got(ollama):
    data = base64.b64decode(ollama.requests[-1]["messages"][0]["images"][0])
    return Image.open(io.BytesIO(data)).convert("RGB")


@pytest.mark.parametrize("orientation,size,corner", [
    (None, (1024, 768), (10, 10)), (1, (1024, 768), (10, 10)), (6, (768, 1024), (757, 10)),
    (3, (1024, 768), (1013, 757)), (8, (768, 1024), (10, 1013))])
def test_full_photo_reaches_the_model_upright_and_small(server, orientation, size, corner):
    client, ollama = server
    assert validate(client, body=photo(2560, 1920, orientation)).json()["outcome"] == "found"
    got = what_the_model_got(ollama)
    assert got.size == size
    red, green, _ = got.getpixel(corner)
    assert red > 200 and green < 60


def test_a_small_photo_is_not_blown_up(server):
    client, ollama = server
    validate(client)
    assert what_the_model_got(ollama).size == (640, 480)


def test_unreadable_photo_still_leads_to_practice(server):
    client, ollama = server
    body = b"\xff\xd8\xff\xe0" + b"\0" * 2000 + b"\xff\xd9"
    assert validate(client, body=body).json()["outcome"] == "practice"
    assert not ollama.requests


def test_photos_are_kept_only_when_asked(server, monkeypatch, tmp_path):
    client, _ = server
    validate(client)
    folder = tmp_path / "kept"
    assert not folder.exists()
    monkeypatch.setattr(config, "KEEP_PHOTOS", str(folder))
    validate(client)
    validate(client)
    assert [p.read_bytes() for p in folder.iterdir()] == [JPEG, JPEG]


def test_warmup_matches_photo_runner_settings(server):
    client, ollama = server
    assert validate(client).status_code == 200
    photo = ollama.requests[0]
    assert ollama.warmup["model"] == photo["model"] == config.VISION_MODEL
    assert ollama.warmup["options"] == photo["options"]
    assert photo["options"]["num_ctx"] == 2048


def test_the_model_is_never_told_the_answer():
    """Naming any quest word in the prompt would invite the model to see it."""
    hint = (vision.PROMPT + json.dumps(vision.SCHEMA)).lower()
    for word, data in lesson.WORDS.items():
        for name in [word, *data["aliases"]]:
            assert not vision._mentions(name, hint), name


def test_server_refuses_to_start_without_a_key(monkeypatch):
    monkeypatch.setattr(config, "DEVICE_KEY", "")
    with pytest.raises(RuntimeError, match="setup.sh"):
        with TestClient(app):
            pass


def test_two_misses_then_practice_anyway(server):
    client, ollama = server
    ollama.answer = {"main_object": "cup", "objects": ["cup"]}
    assert validate(client, attempt=1).json()["outcome"] == "retry"
    assert validate(client, attempt=2).json()["outcome"] == "practice"


@pytest.mark.parametrize("answer", ["not json", "[]", "null", httpx.ReadTimeout("slow"), httpx.ConnectError("down")])
def test_vision_trouble_never_blocks_the_child(server, answer):
    client, ollama = server
    ollama.answer = answer
    reply = validate(client)
    assert reply.status_code == 200 and reply.json()["outcome"] == "practice"


def test_bad_uploads_are_refused(server):
    client, _ = server
    assert validate(client, body=b"hello").status_code == 400
    assert validate(client, body=JPEG[:-2]).status_code == 400  # cut off mid-upload
    assert validate(client, body=JPEG + b"\0" * config.MAX_JPEG_BYTES).status_code == 413
    assert validate(client, quest="../etc").status_code == 404


def test_audio_path_cannot_escape_the_cache(server):
    client, _ = server
    for path in ("/audio/..%2f..%2fapp/lesson.wav", "/audio/banana-0123456789/pack.wav", "/audio/banana-0123456789/lesson.wav"):
        assert client.get(path).status_code == 404


def test_fallback_word(server):
    client, _ = server
    pack = client.get("/tts/fallback?word=Truck!").json()
    assert pack["word"] == "truck" and pack["clips"]["lesson"]["reps"]
    assert client.get("/tts/fallback?word=123").status_code == 422


@pytest.mark.parametrize("answer,expected", [
    ({"main_object": "sneaker", "objects": ["floor"]}, True),
    ({"main_object": "rug", "objects": ["two shoes", "lamp"]}, True),
    ({"main_object": "Toy Shoe", "objects": []}, True),
    ({"main_object": "cup", "objects": ["table"]}, False),
    ({"main_object": "shoebox", "objects": ["box"]}, False),  # not a whole word
    ({"main_object": None, "objects": None}, False),
    ({"main_object": 7, "objects": "shoe"}, False),           # wrong types
    ({}, False),
])
def test_decide(answer, expected):
    assert vision.decide(answer, "shoe", ["sneaker"]) is expected


def test_catalog_aliases_and_false_positive_guards():
    assert vision.decide({"main_object": "two teddies", "objects": []}, "teddy bear", lesson.WORDS["teddy bear"]["aliases"])
    assert vision.decide({"main_object": "volleyball", "objects": []}, "ball", lesson.WORDS["ball"]["aliases"])
    assert vision.decide({"main_object": "windowsill", "objects": []}, "window", lesson.WORDS["window"]["aliases"])
    assert not vision.decide({"main_object": "glass door", "objects": ["glass window"]}, "cup", lesson.WORDS["cup"]["aliases"])
    assert not vision.decide({"main_object": "bed sheet", "objects": ["baking sheet"]}, "paper", lesson.WORDS["paper"]["aliases"])
    assert not vision.decide({"main_object": "milk jug", "objects": ["bottle cap"]}, "hat", lesson.WORDS["hat"]["aliases"])


def test_only_one_photo_reaches_the_gpu_at_a_time(server, monkeypatch):
    client, _ = server
    active = peak = 0

    async def slow_look(*_):
        nonlocal active, peak
        active += 1
        peak = max(peak, active)
        await asyncio.sleep(0.05)
        active -= 1
        return {"main_object": "banana", "objects": [], "ms": 1}

    monkeypatch.setattr(vision, "look", slow_look)

    async def burst():
        async with httpx.AsyncClient(transport=httpx.ASGITransport(app), base_url="http://x",
                                     headers={"X-Device-Key": "secret"}) as c:
            return await asyncio.gather(*(c.post("/quest/validate?quest_id=banana", content=JPEG) for _ in range(4)))

    assert all(r.json()["outcome"] == "found" for r in asyncio.run(burst()))
    assert peak == 1
