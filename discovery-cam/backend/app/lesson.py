"""Build everything one quest needs, ahead of time, so nothing is synthesized while a child waits.

The 3x lesson is ONE audio file with ONE timeline. The pauses are real silence inside the
file, so the audio clock is the only clock and the picture cannot drift out of sync.
"""
import hashlib
import json
import os
import re
import tempfile
import threading
import wave
from pathlib import Path

import numpy as np

from . import config, cues, tts

WORDS = {w["id"]: w for w in json.loads((Path(__file__).parent / "words.json").read_text(encoding="utf-8"))}
_build_lock = threading.Lock()
LAYOUT = 2  # bump when the pack format changes


def slug(word_id: str) -> str:
    return word_id.replace(" ", "_")


BY_SLUG = {slug(w): w for w in WORDS}


def scripts(word: str) -> dict[str, str]:
    a = "an" if word[0] in "aeiou" else "a"
    return {
        "prompt": f"Go find {a} {word}! Then take a picture.",
        "praise": f"Good job! You found the {word}!",
        "retry": f"Good try! Let's look again. Can you find {a} {word}?",
        "practice": f"Nice looking! Let's say {word} together.",
    }


def split_syllables(ipa: str) -> list[str]:
    """Simple splitter for words outside the catalog: each vowel takes the consonant before it."""
    vowels = [i for i, c in enumerate(ipa) if c in cues.VOWELS]
    cuts = []
    for left, right in zip(vowels, vowels[1:]):
        onset = right - 1 if right - left > 1 else right
        while onset > left + 1 and ipa[onset] in "ˈˌ":
            onset -= 1
        cuts.append(onset)
    return [ipa[a:b] for a, b in zip([0, *cuts], [*cuts, len(ipa)])]


def syllable_takes(take: tts.Take, ipa: list[str]) -> list[tts.Take]:
    """Cut one take of the whole word at its syllable boundaries, keeping its natural stress."""
    sr, total = config.SAMPLE_RATE, len(take.audio) / config.SAMPLE_RATE
    parts, index, start = [], 0, 0.0
    for n, syllable in enumerate(ipa):
        phones = take.phones[index:index + len(syllable)]
        index += len(syllable)
        end = total if n == len(ipa) - 1 else phones[-1].end
        audio = take.audio[int(start * sr):int(end * sr)].copy()
        fade = min(len(audio) // 4, sr // 80)
        if fade:
            if n:
                audio[:fade] *= np.linspace(0, 1, fade)
            if n < len(ipa) - 1:
                audio[-fade:] *= np.linspace(1, 0, fade)
        parts.append(tts.Take(audio, [tts.Phone(p.symbol, p.start - start, p.end - start) for p in phones]))
        start = end
    return parts


def build_lesson(take: tts.Take, ipa: list[str]) -> tuple[np.ndarray, dict]:
    """Return the lesson audio and its timeline: rep spans, mouth shapes and hand cues, all in ms."""
    sr = config.SAMPLE_RATE
    audio: list[np.ndarray] = []
    mouth: list[cues.Cue] = [(0, "X")]
    hands: list[cues.Cue] = [(0, cues.REST_HAND)]
    reps: list[list[int]] = []
    position = 0

    def ms() -> int:
        return round(position * 1000 / sr)

    def add(part: tts.Take):
        nonlocal position
        at, length = ms(), len(part.audio) / sr
        mouth.extend((at + t, v) for t, v in cues.mouth(part.phones, length))
        hands.extend((at + t, v) for t, v in cues.hands(part.phones, length))
        audio.append(part.audio)
        position += len(part.audio)

    def pause(length_ms: int):
        nonlocal position
        audio.append(np.zeros(sr * length_ms // 1000, np.float32))
        position += sr * length_ms // 1000

    slow = tts.stretch(take, config.REP1_SPEED)
    versions = [
        syllable_takes(slow, ipa) if config.REP1_STYLE == "segmented" else [slow],
        [tts.stretch(take, config.REP2_SPEED)],
        [take],
    ]
    pause(200)
    for number, parts in enumerate(versions):
        start = ms()
        for i, part in enumerate(parts):
            if i:
                pause(config.SYLLABLE_GAP_MS)
            add(part)
        reps.append([start, ms()])
        pause(config.REP_PAUSE_MS if number < 2 else 300)
    return np.concatenate(audio), {"ms": ms(), "reps": reps, "mouth": cues.compact(mouth), "hands": cues.compact(hands)}


def write_wav(path: Path, audio: np.ndarray) -> None:
    pcm = (np.clip(audio, -1, 1) * 32767).astype("<i2")
    with wave.open(str(path), "wb") as f:
        f.setnchannels(1)
        f.setsampwidth(2)
        f.setframerate(config.SAMPLE_RATE)
        f.writeframes(pcm.tobytes())


def _version(word: dict) -> str:
    """Changes only when the sound would. Editing a word's aliases must not force a re-recording."""
    spoken = [word["id"], word["syllables"], word["ipa"]]
    inputs = [LAYOUT, spoken, scripts(word["id"]), cues.HAND_CUES, config.VOICE, config.REP1_STYLE, config.REP1_SPEED,
              config.REP2_SPEED, config.SYLLABLE_GAP_MS, config.REP_PAUSE_MS, config.HAND_MIN_MS]
    return hashlib.sha256(json.dumps(inputs, ensure_ascii=False).encode()).hexdigest()[:10]


def pack(word_id: str) -> dict:
    """Return the quest pack for a catalog word, building and caching it on first use."""
    return _pack(WORDS[word_id])


def fallback_pack(text: str) -> dict:
    """The same pack for any other word, with pronunciation and syllables worked out automatically."""
    word_id = " ".join(re.sub(r"[^a-z ]", "", text.lower()).split())
    if not word_id or len(word_id) > 24:
        raise ValueError("Send one short word using letters only")
    if word_id in WORDS:
        return pack(word_id)
    ipa = split_syllables(tts.to_ipa(word_id))
    return _pack({"id": word_id, "syllables": [word_id], "ipa": ipa})


def _pack(word: dict) -> dict:
    folder = config.CACHE_DIR / f"{slug(word['id'])}-{_version(word)}"
    manifest = folder / "pack.json"
    with _build_lock:
        if not manifest.exists():
            _build(word, folder)
    return json.loads(manifest.read_text(encoding="utf-8"))


def _build(word: dict, folder: Path) -> None:
    config.CACHE_DIR.mkdir(parents=True, exist_ok=True)
    clips = {}
    with tempfile.TemporaryDirectory(dir=config.CACHE_DIR) as tmp:
        def save(name: str, audio: np.ndarray, timeline: dict):
            path = Path(tmp, f"{name}.wav")
            write_wav(path, audio)
            clips[name] = {"url": f"/audio/{folder.name}/{name}.wav", "bytes": path.stat().st_size,
                           **({"reps": timeline["reps"]} if "reps" in timeline else {}),
                           "mouth": cues.encode(timeline["mouth"]), "hands": cues.encode(timeline.get("hands", []))}

        for name, text in scripts(word["id"]).items():
            take = tts.speak(text)
            save(name, take.audio, {"mouth": cues.mouth(take.phones, len(take.audio) / config.SAMPLE_RATE)})
        take = tts.speak("".join(word["ipa"]) + ".", is_ipa=True)
        save("lesson", *build_lesson(take, word["ipa"]))
        result = {"quest_id": slug(word["id"]), "word": word["id"], "syllables": "-".join(word["syllables"]), "clips": clips}
        Path(tmp, "pack.json").write_text(json.dumps(result, ensure_ascii=False), encoding="utf-8")
        folder.mkdir(exist_ok=True)
        for file in sorted(Path(tmp).iterdir(), key=lambda f: f.name == "pack.json"):  # manifest last
            os.replace(file, folder / file.name)


def build_all() -> None:
    for i, word_id in enumerate(WORDS, 1):
        clips = pack(word_id)["clips"]
        print(f"[{i}/{len(WORDS)}] {word_id}: {sum(c['bytes'] for c in clips.values()) // 1024} KB", flush=True)


if __name__ == "__main__":
    build_all()
