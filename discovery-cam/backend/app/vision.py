"""Ask a local Qwen vision model what is in the photo, then compare with the quest word here.

The model is never told which word the child is looking for. Small models tend to agree with whatever
they are asked about, and a wrong "yes" would teach the child the wrong name for something. A wrong
"no" costs little: one gentle retry, then the word is practiced anyway.
"""
import asyncio
import base64
import io
import json
import re
import time

import httpx
from PIL import Image, ImageOps

from . import config

SCHEMA = {
    "type": "object",
    "properties": {
        "main_object": {"type": "string"},
        "objects": {"type": "array", "items": {"type": "string"}, "maxItems": 6},
    },
    "required": ["main_object", "objects"],
}

PROMPT = (
    "A young child took this photo at home. It may be blurry, dark or tilted.\n"
    "main_object: the single most prominent object.\n"
    "objects: up to 6 objects you can clearly see.\n"
    "Use the everyday word a parent would say to a small child. Name a toy as what it looks like, "
    'such as "toy truck". Do not guess. Reply with JSON only.'
)


def _mentions(name: str, text: str) -> bool:
    escaped = re.escape(name)
    if name.endswith("y") and len(name) > 2:
        pattern = rf"\b(?:{escaped}(?:s|es)?|{re.escape(name[:-1])}ies)\b"
    else:
        pattern = rf"\b{escaped}(?:s|es)?\b"
    return re.search(pattern, text.lower()) is not None


def decide(answer: dict, word: str, aliases: list[str]) -> bool:
    """Found if the model named the object, or a listed alias, without being prompted with it."""
    objects = answer.get("objects")
    seen = [answer.get("main_object"), *(objects if isinstance(objects, list) else [])]
    text = " | ".join(s for s in seen if isinstance(s, str))
    return any(_mentions(name, text) for name in [word, *aliases])


class VisionError(Exception):
    pass


def model_settings() -> dict:
    """Warm-up and photo requests must use the same context size to avoid a model reload."""
    return {"model": config.VISION_MODEL, "keep_alive": "30m",
            "options": {"temperature": 0, "num_ctx": 2048, "num_predict": 160}}


def prepare(jpeg: bytes) -> bytes:
    """Turn the photo the way up it was taken and shrink it for the model. Shrinking also averages away noise."""
    try:
        with Image.open(io.BytesIO(jpeg)) as photo:
            photo.draft("RGB", (config.VISION_SIDE, config.VISION_SIDE))  # decodes big photos about 4x faster
            photo = ImageOps.exif_transpose(photo).convert("RGB")
        photo.thumbnail((config.VISION_SIDE, config.VISION_SIDE), Image.Resampling.LANCZOS)
        out = io.BytesIO()
        photo.save(out, "JPEG", quality=90)
        return out.getvalue()
    except (OSError, ValueError, SyntaxError, Image.DecompressionBombError) as error:
        raise VisionError(f"unreadable photo: {error}") from error


async def look(client: httpx.AsyncClient, jpeg: bytes) -> dict:
    """Return the model's answer plus "ms", the time it took."""
    started = time.monotonic()
    small = await asyncio.to_thread(prepare, jpeg)
    body = {
        **model_settings(),
        "stream": False,
        "format": SCHEMA,
        "messages": [{"role": "user", "content": PROMPT, "images": [base64.b64encode(small).decode()]}],
    }
    try:
        reply = await client.post(f"{config.OLLAMA_URL}/api/chat", json=body, timeout=config.VISION_TIMEOUT_S)
        reply.raise_for_status()
        answer = json.loads(reply.json()["message"]["content"])
        if not isinstance(answer, dict):
            raise ValueError("not an object")
    except (httpx.HTTPError, KeyError, TypeError, ValueError) as error:
        raise VisionError(f"{type(error).__name__}: {error}") from error
    return {**answer, "ms": round((time.monotonic() - started) * 1000)}
