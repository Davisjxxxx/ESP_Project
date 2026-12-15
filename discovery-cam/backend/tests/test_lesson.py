import shutil
import wave

import pytest

from app import config, cues, lesson, tts

needs_ffmpeg = pytest.mark.skipif(not shutil.which("ffmpeg"), reason="ffmpeg not installed")


def decode(text):
    """Parse the wire format the way the firmware does."""
    out = []
    for token in text.split():
        digits = len(token) - len(token.lstrip("0123456789"))
        out.append((int(token[:digits]), token[digits:]))
    return out


def phones(symbols, each=0.1):
    return [tts.Phone(s, i * each, (i + 1) * each) for i, s in enumerate(symbols)]


def test_catalog_is_complete_and_consistent():
    assert len(lesson.WORDS) == 20
    for word in lesson.WORDS.values():
        assert len(word["syllables"]) == len(word["ipa"])
        used = []
        for symbol in "".join(word["ipa"]):
            if symbol not in "ˈˌ ":
                assert symbol in cues.MOUTH or symbol in cues.DIPHTHONGS, (word["id"], symbol)
                assert symbol in cues.HAND or symbol == "ə", (word["id"], symbol)
            if symbol in cues.HAND and cues.HAND[symbol] not in used:
                used.append(cues.HAND[symbol])
        assert word["cues"] == used


def test_lips_close_only_for_p_b_m():
    closed = {s for s, shape in cues.MOUTH.items() if shape == "A"}
    assert closed == set("pbm")


def test_stress_time_belongs_to_the_vowel():
    assert cues.mouth(phones("nˈæ"), 0.3) == [(0, "B"), (100, "C"), (300, "X")]


def test_hand_cues_stay_long_enough_to_see():
    got = cues.hands(phones("bənænə", 0.07), 0.42)
    times = [t for t, _ in got]
    assert all(b - a >= 100 for a, b in zip(times, times[1:]))
    assert got[0] == (0, "b")


@needs_ffmpeg
@pytest.mark.parametrize("style,gaps", [("segmented", 2), ("connected", 0)])
def test_lesson_has_three_reps_with_two_second_pauses(monkeypatch, style, gaps):
    monkeypatch.setattr(config, "REP1_STYLE", style)
    ipa = ["bə", "nˈæ", "nə"]
    symbols = "".join(ipa)
    take = tts.Take(__import__("numpy").full(len(symbols) * 2400, 0.5, "f4"), phones(symbols))
    audio, line = lesson.build_lesson(take, ipa)
    assert len(line["reps"]) == 3
    assert line["reps"][1][0] - line["reps"][0][1] == config.REP_PAUSE_MS
    assert line["reps"][2][0] - line["reps"][1][1] == config.REP_PAUSE_MS
    assert abs(len(audio) * 1000 / config.SAMPLE_RATE - line["ms"]) < 2
    lengths = [b - a for a, b in line["reps"]]
    assert lengths[0] - gaps * config.SYLLABLE_GAP_MS > lengths[1] > lengths[2]
    for track in ("mouth", "hands"):
        times = [t for t, _ in line[track]]
        assert times == sorted(set(times)) and times[-1] <= line["ms"]


@needs_ffmpeg
def test_pack_is_cached_and_sizes_match(fake_tts):
    first = lesson.pack("teddy bear")
    assert lesson.pack("teddy bear") == first
    assert first["quest_id"] == "teddy_bear"
    for clip in first["clips"].values():
        path = config.CACHE_DIR / clip["url"].removeprefix("/audio/")
        assert path.stat().st_size == clip["bytes"]
        with wave.open(str(path)) as f:
            assert (f.getnchannels(), f.getsampwidth(), f.getframerate()) == (1, 2, config.SAMPLE_RATE)
        assert decode(clip["mouth"])[0][0] == 0


def test_only_changes_to_the_sound_force_a_new_recording(monkeypatch):
    word = lesson.WORDS["cup"]
    before = lesson._version(word)
    assert lesson._version({**word, "aliases": ["goblet"]}) == before
    assert lesson._version({**word, "ipa": ["kˈɑp"]}) != before
    monkeypatch.setattr(config, "REP_PAUSE_MS", 3000)
    assert lesson._version(word) != before


@needs_ffmpeg
def test_quest_pack_fits_the_device(fake_tts):
    """The firmware reserves QUEST_ARENA_BYTES (1.5 MB) for one pack."""
    total = sum(c["bytes"] for c in lesson.pack("toothbrush")["clips"].values())
    assert total < 1536 * 1024


@pytest.mark.parametrize("ipa,expected", [
    ("tɹˈʌk", ["tɹˈʌk"]),
    ("mˈɑmi", ["mˈɑ", "mi"]),
    ("ˈɛlɪfənt", ["ˈɛ", "lɪ", "fənt"]),
])
def test_split_syllables(ipa, expected):
    assert lesson.split_syllables(ipa) == expected
