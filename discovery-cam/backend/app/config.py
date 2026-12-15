"""All settings in one place. Override with environment variables or backend/.env."""
import os
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

_env = ROOT / ".env"
if _env.exists():
    for line in _env.read_text().splitlines():
        line = line.strip()
        if line and not line.startswith("#") and "=" in line:
            key, value = line.split("=", 1)
            os.environ.setdefault(key.strip(), value.strip())


def _get(name: str, default: str) -> str:
    return os.environ.get(name, default)


# Shared secret the device sends as X-Device-Key. The server will not start without one.
DEVICE_KEY = _get("DEVICE_KEY", "")

# Ollama stays on localhost. Only this server is exposed to the LAN.
OLLAMA_URL = _get("OLLAMA_URL", "http://127.0.0.1:11434")
# Use an "-instruct" tag: the bare qwen3-vl tags are slow "thinking" builds.
VISION_MODEL = _get("VISION_MODEL", "qwen3-vl:4b-instruct")
VISION_TIMEOUT_S = float(_get("VISION_TIMEOUT_S", "12"))  # must stay below the device's 15 s
MAX_TRIES = int(_get("MAX_TRIES", "2"))  # after this many misses, practice the word anyway
MAX_JPEG_BYTES = 512 * 1024

MODEL_DIR = Path(_get("MODEL_DIR", str(ROOT / "models")))
CACHE_DIR = Path(_get("CACHE_DIR", str(ROOT / "cache")))
VOICE = _get("VOICE", "af_heart")
SAMPLE_RATE = 24000

# Lesson pacing. Have a speech-language pathologist review these.
# REP1_STYLE: "segmented" = "ba... na... na" (as specified), "connected" = stretched, no gaps.
REP1_STYLE = _get("REP1_STYLE", "segmented")
REP1_SPEED = float(_get("REP1_SPEED", "0.55"))
REP2_SPEED = float(_get("REP2_SPEED", "0.75"))
SYLLABLE_GAP_MS = int(_get("SYLLABLE_GAP_MS", "350"))
REP_PAUSE_MS = int(_get("REP_PAUSE_MS", "2000"))

# A hand cue must stay up this long before the next one may replace it.
HAND_MIN_MS = int(_get("HAND_MIN_MS", "260"))
