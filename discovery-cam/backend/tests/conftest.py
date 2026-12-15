import numpy as np
import pytest

from app import config, lesson, tts


@pytest.fixture
def fake_tts(monkeypatch, tmp_path):
    """A stand-in voice: 60 ms of tone per phoneme. Keeps tests fast and model-free."""
    def speak(text, is_ipa=False):
        symbols = list(text if is_ipa else "bənˈænə")
        audio = np.full(len(symbols) * 1440, 0.5, np.float32)
        return tts.Take(audio, [tts.Phone(s, i * 0.06, (i + 1) * 0.06) for i, s in enumerate(symbols)])

    monkeypatch.setattr(tts, "speak", speak)
    monkeypatch.setattr(tts, "to_ipa", lambda text: "tɹˈʌk")
    monkeypatch.setattr(config, "CACHE_DIR", tmp_path)
    lesson_locks = lesson._build_lock
    yield
    assert not lesson_locks.locked()
