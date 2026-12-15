"""Kokoro text-to-speech, plus the exact time each phoneme is spoken.

The published Kokoro ONNX file computes phoneme durations internally but does not
return them. `add_timing_output` exposes that value, so mouth shapes can be driven
by what the voice really says rather than by guessing from the sound.
"""
import subprocess
import sys
import threading
from typing import NamedTuple

import numpy as np

from . import config

# Kokoro's duration values run slightly late against its audio. Measured over the 20-word
# catalog, about 60 ms gives the best match (quiet stop closures, loud vowels).
TIMING_LEAD_S = 0.06

_lock = threading.Lock()
_model = None


class Phone(NamedTuple):
    symbol: str
    start: float  # seconds
    end: float


class Take(NamedTuple):
    audio: np.ndarray  # float32 mono at config.SAMPLE_RATE
    phones: list[Phone]


def add_timing_output(source: str, target: str) -> None:
    import onnx
    from onnx import TensorProto, helper

    model = onnx.load(source)
    duration = "/encoder/Clip_output_0"
    if not any(duration in node.output for node in model.graph.node):
        raise SystemExit("This Kokoro file has a different layout; use kokoro-v1.0.onnx")
    model.graph.node.append(helper.make_node("Cast", [duration], ["duration"], to=TensorProto.INT64))
    model.graph.output.append(helper.make_tensor_value_info("duration", TensorProto.INT64, None))
    onnx.save(model, target)


def _load():
    global _model
    if _model is None:
        from kokoro_onnx import Kokoro

        _model = Kokoro(str(config.MODEL_DIR / "kokoro-timed.onnx"), str(config.MODEL_DIR / "voices-v1.0.bin"))
        if not _model.has_timings:
            raise RuntimeError("kokoro-timed.onnx has no timing output; rerun tools/setup.sh")
    return _model


def speak(text: str, is_ipa: bool = False) -> Take:
    """Synthesize at natural speed only.

    Below about 0.7x, Kokoro adds stray voicing before short words, so slow versions
    are made by stretching a clean natural take (see `stretch`), never with `speed`.
    """
    with _lock:
        audio, _, timings = _load().create_timed(text, config.VOICE, speed=1.0, is_phonemes=is_ipa)
    return tidy(Take(audio.astype(np.float32),
                     [Phone(t.phoneme, t.start - TIMING_LEAD_S, t.end - TIMING_LEAD_S) for t in timings]))


def to_ipa(text: str) -> str:
    """Pronunciation for a word that is not in the catalog."""
    with _lock:
        raw = _load().tokenizer.phonemize(text, "en-us")
    for old, new in {"tʃ": "ʧ", "dʒ": "ʤ", "eɪ": "A", "aɪ": "I", "oʊ": "O", "aʊ": "W", "ɔɪ": "Y", "ː": "", "ɐ": "ə"}.items():
        raw = raw.replace(old, new)
    return raw.strip()


def tidy(take: Take) -> Take:
    """Trim silence, set a consistent level, and clamp phoneme times to the audible part."""
    sr, hop = config.SAMPLE_RATE, config.SAMPLE_RATE // 100
    audio = take.audio
    level = np.array([np.sqrt(np.mean(audio[i:i + hop] ** 2)) for i in range(0, max(len(audio) - hop, 1), hop)])
    loud = np.flatnonzero(level > max(0.01, 0.04 * level.max()))
    if len(loud) == 0:
        raise RuntimeError("TTS returned silence")
    first = max(0, (loud[0] - 2) * hop)
    last = min(len(audio), (loud[-1] + 5) * hop)
    audio = audio[first:last] * (0.8 / np.abs(audio).max())
    offset, length = first / sr, len(audio) / sr
    phones = [Phone(p.symbol, float(np.clip(p.start - offset, 0, length)), float(np.clip(p.end - offset, 0, length)))
              for p in take.phones]
    if phones:  # the mouth starts when the sound does
        phones[0] = phones[0]._replace(start=min(phones[0].start, 0.02))
    return Take(audio, phones)


def stretch(take: Take, speed: float) -> Take:
    """Slow a take down without changing pitch. Phoneme times scale with it."""
    if abs(speed - 1.0) < 0.01:
        return take
    out = subprocess.run(
        ["ffmpeg", "-v", "error", "-f", "f32le", "-ar", str(config.SAMPLE_RATE), "-ac", "1", "-i", "-",
         "-af", f"atempo={speed}", "-f", "f32le", "-"],
        input=take.audio.astype("<f4").tobytes(), capture_output=True, check=True).stdout
    audio = np.frombuffer(out, "<f4").copy()
    k = len(audio) / len(take.audio)
    return Take(audio, [Phone(p.symbol, p.start * k, p.end * k) for p in take.phones])


if __name__ == "__main__":
    add_timing_output(sys.argv[1], sys.argv[2])
