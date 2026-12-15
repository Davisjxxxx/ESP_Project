"""Phonemes in, two timelines out: mouth shapes and hand cues.

Mouth shapes (one sprite each on the device):
A closed lips (p b m)   B teeth nearly together   C open   D wide open   E slightly rounded
F puckered (oo w)       G teeth on lip (f v)      H tongue up (l th)     X rest

Hand cues live in hand_cues.json. They are PLACEHOLDERS: cueing systems differ between
clinicians, so match them to the one the child's speech-language pathologist uses.
"""
import json
from pathlib import Path

from . import config
from .tts import Phone

Cue = tuple[int, str]  # (start in ms, shape or hand-cue id)

_SHAPES = {
    "A": "pbm",
    "B": "tdɾnkɡszʃʒʧʤŋhjiɪ",
    "C": "ɛæəʌᵊeɐ",
    "D": "ɑa",
    "E": "ɔɜɹɚɝo",
    "F": "uwʊ",
    "G": "fv",
    "H": "lθð",
}
MOUTH = {symbol: shape for shape, symbols in _SHAPES.items() for symbol in symbols}
DIPHTHONGS = {"A": "CB", "I": "DB", "O": "EF", "W": "DF", "Y": "EB"}  # the mouth moves, so two shapes
VOWELS = set("ɛæəʌᵊeɐɑaɔɜɚɝoiɪuʊ") | set(DIPHTHONGS)

HAND_CUES = json.loads((Path(__file__).parent / "hand_cues.json").read_text(encoding="utf-8"))
HAND = {symbol: cue["id"] for cue in HAND_CUES for symbol in cue["sounds"]}
REST_HAND = "-"


def _spoken(phones: list[Phone]) -> list[Phone]:
    """Drop marks and spaces. A stress mark's time belongs to the vowel after it."""
    out, stress_at = [], None
    for p in phones:
        if p.symbol in "ˈˌ":
            stress_at = p.start
        elif p.symbol in MOUTH or p.symbol in DIPHTHONGS:
            out.append(p if stress_at is None else p._replace(start=stress_at))
            stress_at = None
    return out


def mouth(phones: list[Phone], total_s: float) -> list[Cue]:
    cues: list[tuple[float, str]] = [(0.0, "X")]
    for p in _spoken(phones):
        if p.symbol in DIPHTHONGS:
            one, two = DIPHTHONGS[p.symbol]
            cues += [(p.start, one), ((p.start + p.end) / 2, two)]
        else:
            cues.append((p.start, MOUTH[p.symbol]))
    cues.append((total_s, "X"))
    return compact([(round(t * 1000), s) for t, s in cues])


def hands(phones: list[Phone], total_s: float) -> list[Cue]:
    """One readable hand cue at a time. At natural speed the first sound of each syllable wins."""
    out: list[Cue] = []
    for p in _spoken(phones):
        cue, at = HAND.get(p.symbol), round(p.start * 1000)
        if cue and (not out or (out[-1][1] != cue and at - out[-1][0] >= config.HAND_MIN_MS)):
            out.append((at, cue))
    end = round(total_s * 1000)
    return [(0, REST_HAND), *out, (end, REST_HAND)] if not out or out[0][0] > 0 else [*out, (end, REST_HAND)]


def compact(cues: list[Cue]) -> list[Cue]:
    """Sort, let later cues win ties, and drop repeats."""
    out: list[Cue] = []
    for t, value in sorted(cues, key=lambda c: c[0]):
        if out and out[-1][0] == t:
            out.pop()
        if not out or out[-1][1] != value:
            out.append((t, value))
    return out


def encode(cues: list[Cue]) -> str:
    """'0X 40A 120C': about a third the size of nested JSON arrays and trivial to parse on the device."""
    return " ".join(f"{t}{v}" for t, v in cues)
