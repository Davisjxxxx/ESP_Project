"""LAN server for the device. Run: uvicorn app.main:app --host 0.0.0.0 --port 8000"""
import asyncio
import hmac
import logging
import random
import re
import time
from collections import deque
from contextlib import asynccontextmanager
from pathlib import Path

import httpx
from fastapi import Depends, FastAPI, HTTPException, Query, Request
from fastapi.responses import FileResponse, Response
from starlette.concurrency import run_in_threadpool
from starlette.requests import ClientDisconnect

from . import config, lesson, locator, vision

log = logging.getLogger("uvicorn.error")
_recent: deque[str] = deque(maxlen=6)
_vision_slot = asyncio.Semaphore(1)  # one photo on the GPU at a time


@asynccontextmanager
async def lifespan(app: FastAPI):
    if not config.DEVICE_KEY:  # an empty key would let anyone on the network in
        raise RuntimeError("No DEVICE_KEY. Run tools/setup.sh, which creates backend/.env")
    if config.KEEP_PHOTOS:
        log.warning("KEEP_PHOTOS is on: every quest photo is saved in %s", Path(config.KEEP_PHOTOS).expanduser())
    app.state.http = httpx.AsyncClient()
    app.state.locator = locator.Locator()
    warmup = asyncio.create_task(_warm_up(app.state.http))
    yield
    warmup.cancel()
    await app.state.http.aclose()


async def _warm_up(client: httpx.AsyncClient):
    """Load the vision model now so the first photo is not the slow one."""
    try:
        reply = await client.post(f"{config.OLLAMA_URL}/api/generate",
                                  json=vision.model_settings(), timeout=120)
        reply.raise_for_status()
        log.info("Vision model %s is loaded", config.VISION_MODEL)
    except httpx.HTTPError as error:
        log.warning("Vision model not ready (%s). Quests will go straight to practice.", error)


def check_key(request: Request):
    if not hmac.compare_digest(request.headers.get("x-device-key", "").encode(), config.DEVICE_KEY.encode()):
        raise HTTPException(401, "Wrong device key")


app = FastAPI(title="Discovery Cam backend", lifespan=lifespan)
guarded = [Depends(check_key)]
parent_only = [*guarded, Depends(locator.require_local)]


@app.get("/locator/poll", dependencies=guarded)
async def locator_poll(ack: int = Query(0, ge=0, le=locator.MAX_ID), phase: int = Query(0, ge=0, le=3)):
    return app.state.locator.poll(ack, phase)


@app.get("/locator/status", dependencies=parent_only)
async def locator_status():
    return app.state.locator.status()


@app.post("/locator/ring", dependencies=parent_only)
async def locator_ring():
    return app.state.locator.ring()


@app.post("/locator/stop", dependencies=parent_only)
async def locator_stop():
    return app.state.locator.stop()


@app.get("/health", dependencies=guarded)
async def health():
    return {"ok": True}


@app.get("/quest/next", dependencies=guarded)
async def quest_next(skip: str = "", cue: str = ""):
    """Next quest pack. `skip` avoids repeating a word; `cue` limits quests to one target sound."""
    names = [w for w, data in lesson.WORDS.items() if not cue or cue in data["cues"]]
    if not names:
        raise HTTPException(404, "No word uses that cue")
    fresh = [w for w in names if w not in _recent and lesson.slug(w) != skip]
    word = random.choice(fresh or [w for w in names if lesson.slug(w) != skip] or names)
    _recent.append(word)
    return await run_in_threadpool(lesson.pack, word)


def _keep(jpeg: bytes, quest_id: str):
    folder = Path(config.KEEP_PHOTOS).expanduser()
    folder.mkdir(parents=True, exist_ok=True)
    (folder / f"{time.strftime('%Y%m%d-%H%M%S')}-{time.time_ns() // 1_000_000 % 1000:03d}-{quest_id}.jpg").write_bytes(jpeg)


@app.post("/quest/validate", dependencies=guarded)
async def quest_validate(request: Request, quest_id: str, attempt: int = Query(1, ge=1, le=99)):
    """Body is the raw JPEG. Photos stay in memory and are never written to disk, unless KEEP_PHOTOS is set."""
    word = lesson.BY_SLUG.get(quest_id)
    if word is None:
        raise HTTPException(404, "Unknown quest")
    jpeg = bytearray()
    try:
        async for chunk in request.stream():
            jpeg += chunk
            if len(jpeg) > config.MAX_JPEG_BYTES:
                raise HTTPException(413, "Photo is too large")
    except ClientDisconnect:  # the child went back to Talk while the photo was on its way
        return Response(status_code=499)
    if jpeg[:3] != b"\xff\xd8\xff" or b"\xff\xd9" not in jpeg[-64:]:
        raise HTTPException(400, "Body is not a complete JPEG")
    if config.KEEP_PHOTOS:
        await run_in_threadpool(_keep, bytes(jpeg), quest_id)

    try:
        async with asyncio.timeout(config.VISION_TIMEOUT_S):  # includes time spent queuing
            async with _vision_slot:
                answer = await vision.look(request.app.state.http, bytes(jpeg))
    except (vision.VisionError, TimeoutError) as error:
        log.warning("Vision failed for %s (%s): %s", word, type(error).__name__, error)
        return {"outcome": "practice", "seen": "", "ms": 0}  # our fault, so the child still gets the lesson
    if vision.decide(answer, word, lesson.WORDS[word]["aliases"]):
        outcome = "found"
    else:
        outcome = "practice" if attempt >= config.MAX_TRIES else "retry"
    seen = str(answer.get("main_object", ""))[:40]
    log.info("quest=%s attempt=%d photo=%dKB seen=%r outcome=%s %dms", word, attempt, len(jpeg) // 1024, seen, outcome,
             answer["ms"])
    return {"outcome": outcome, "seen": seen, "ms": answer["ms"]}


@app.get("/tts/fallback", dependencies=guarded)
async def tts_fallback(word: str):
    """The same pack shape as /quest/next, for a word outside the catalog."""
    try:
        return await run_in_threadpool(lesson.fallback_pack, word)
    except ValueError as error:
        raise HTTPException(422, str(error)) from error


@app.get("/audio/{folder}/{name}.wav", dependencies=guarded)
async def audio(folder: str, name: str):
    if not re.fullmatch(r"[a-z_]+-[0-9a-f]{10}", folder) or name not in ("prompt", "praise", "retry", "practice", "lesson"):
        raise HTTPException(404)
    path = config.CACHE_DIR / folder / f"{name}.wav"
    if not path.is_file():
        raise HTTPException(404)
    return FileResponse(path, media_type="audio/wav")
