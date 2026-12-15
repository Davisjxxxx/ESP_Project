#!/usr/bin/env python3
"""Draw every picture and record every default phrase the device ships with.

Writes:
  firmware/main/assets.bin     one read-only blob linked into the firmware (no PSRAM copy needed)
  firmware/main/cue_table.h    where each hand cue sits on the teacher's face
  sdcard/tiles/...             the same 18 tiles as .png + .wav, ready to copy to a microSD card

Run from the repo root:  backend/.venv/bin/python tools/make_assets.py --icons path/to/noto-emoji/2D/png/512
Icons: Noto Emoji image files, Apache License 2.0. The teacher face and mouths are drawn here.
"""
import argparse
import io
import json
import math
import struct
import sys
import wave
from pathlib import Path

import cairocffi as cairo
import numpy as np
from PIL import Image

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / "backend"))
from app import config, cues, lesson, tts  # noqa: E402

TILE_W, TILE_H = 152, 104  # multiples of 8: the JPEG decoder crops in 8-pixel steps
FACE_W, FACE_H = 320, 300
MOUTH_W, MOUTH_H = 120, 88
MOUTH_X, MOUTH_Y = 100, 172  # inside the face picture
HAND = 104
HINT = 88

# folder, background, [(label, icon, spoken text or None for the label)]
PAGES = [
    ("1_Needs", "#FFF3C4", [("I want this", "1faf5", None), ("Not that", "1f6ab", None), ("Yes", "1f44d", None),
                            ("No", "274c", None), ("Help", "1f64b", "Help me please"), ("More", "2795", None)]),
    ("2_Food", "#D3F0FF", [("Water", "1f4a7", None), ("Snack", "1f968", None), ("Milk", "1f95b", None),
                           ("Banana", "1f34c", None), ("All done", "1f450", None), ("Potty", "1f6bd", "I need to go potty")]),
    ("3_Play", "#DDF6D2", [("Mom", "1f469", None), ("Dad", "1f468", None), ("Play", "1fa80", "I want to play"),
                           ("Stop", "1f6d1", None), ("Outside", "1f333", "I want to go outside"), ("Car", "1f697", None)]),
]


def rgb(hex_color):
    return tuple(int(hex_color[i:i + 2], 16) for i in (1, 3, 5))


def canvas(w, h):
    surface = cairo.ImageSurface(cairo.FORMAT_ARGB32, w, h)
    return surface, cairo.Context(surface)


def to_image(surface):
    raw = np.frombuffer(bytes(surface.get_data()), np.uint8).reshape(surface.get_height(), surface.get_stride() // 4, 4)
    b, g, r, a = (raw[..., i].astype(np.float32) for i in range(4))
    k = np.where(a > 0, 255 / np.maximum(a, 1), 0)
    return Image.fromarray(np.dstack([r * k, g * k, b * k, a]).clip(0, 255).astype(np.uint8), "RGBA")


def paint(ctx, color, stroke=None, width=4):
    ctx.set_source_rgb(*(v / 255 for v in rgb(color)))
    if stroke:
        ctx.fill_preserve()
        ctx.set_source_rgb(*(v / 255 for v in rgb(stroke)))
        ctx.set_line_width(width)
        ctx.stroke()
    else:
        ctx.fill()


def ellipse(ctx, x, y, rx, ry):
    ctx.save()
    ctx.translate(x, y)
    ctx.scale(rx, ry)
    ctx.new_sub_path()
    ctx.arc(0, 0, 1, 0, 2 * math.pi)
    ctx.restore()


SKIN, SKIN_LINE, HAIR, LIP, LIP_LINE, INSIDE, TEETH, TONGUE = (
    "#F2C39B", "#B9794D", "#4A2C20", "#C8444F", "#7E1F2B", "#4B1218", "#FFFFFF", "#E8808A")


def draw_face():
    surface, ctx = canvas(FACE_W, FACE_H)
    ctx.rectangle(0, 0, FACE_W, FACE_H)
    paint(ctx, "#E8F4FF")
    ellipse(ctx, 160, 138, 136, 146)
    paint(ctx, HAIR)
    ctx.rectangle(130, 262, 60, 38)
    paint(ctx, SKIN)
    ellipse(ctx, 160, 160, 114, 134)
    paint(ctx, SKIN, SKIN_LINE, 3)
    ctx.move_to(50, 112)
    ctx.curve_to(80, -26, 240, -26, 270, 112)
    ctx.curve_to(230, 62, 150, 52, 50, 112)
    paint(ctx, HAIR)
    for x in (116, 204):
        ellipse(ctx, x, 120, 17, 19)
        paint(ctx, "#FFFFFF", "#3A2A20", 2.5)
        ellipse(ctx, x, 122, 9, 10)
        paint(ctx, "#2B4C7E")
        ellipse(ctx, x + 3, 118, 3, 3)
        paint(ctx, "#FFFFFF")
        ctx.set_source_rgb(*(v / 255 for v in rgb(HAIR)))
        ctx.set_line_width(5)
        ctx.set_line_cap(cairo.LINE_CAP_ROUND)
        ctx.move_to(x - 18, 94)
        ctx.curve_to(x - 8, 86, x + 8, 86, x + 18, 94)
        ctx.stroke()
    ctx.set_source_rgb(*(v / 255 for v in rgb(SKIN_LINE)))
    ctx.set_line_width(4)
    ctx.move_to(158, 130)
    ctx.curve_to(150, 150, 148, 160, 164, 162)
    ctx.stroke()
    return to_image(surface).convert("RGB")


# shape -> outer lip half-width, half-height, opening half-width, half-height
MOUTHS = {"A": (40, 11, 0, 0), "B": (44, 17, 34, 8), "C": (40, 26, 30, 16), "D": (38, 38, 27, 28),
          "E": (30, 28, 19, 17), "F": (20, 20, 8, 8), "G": (40, 20, 30, 9), "H": (40, 28, 30, 18), "X": (40, 12, 0, 0)}


def draw_mouth(shape, background):
    surface, ctx = canvas(MOUTH_W, MOUTH_H)
    x, y = MOUTH_W / 2, MOUTH_H / 2
    w, h, iw, ih = MOUTHS[shape]
    ellipse(ctx, x, y, w, h)
    paint(ctx, LIP, LIP_LINE, 3)
    if iw:
        ctx.save()
        ellipse(ctx, x, y, iw, ih)
        ctx.clip()
        ellipse(ctx, x, y, iw, ih)
        paint(ctx, INSIDE)
        if shape in "CDH":
            ellipse(ctx, x, y + ih * 0.75, iw * 0.75, ih * 0.55)
            paint(ctx, TONGUE)
        if shape == "H":  # tongue tip lifted to the top teeth
            ellipse(ctx, x, y - ih * 0.1, iw * 0.45, ih * 0.75)
            paint(ctx, TONGUE, "#B64C5A", 2)
        if shape in "BCDGH":
            ctx.rectangle(x - iw, y - ih, 2 * iw, ih * (1.0 if shape == "B" else 0.45))
            paint(ctx, TEETH)
        if shape == "B":
            ctx.rectangle(x - iw, y + 1, 2 * iw, ih)
            paint(ctx, TEETH)
            ctx.set_source_rgb(*(v / 255 for v in rgb(INSIDE)))
            ctx.set_line_width(2)
            ctx.move_to(x - iw, y)
            ctx.line_to(x + iw, y)
            ctx.stroke()
        ctx.restore()
        if shape == "G":  # bottom lip tucked under the top teeth
            ellipse(ctx, x, y + 10, 34, 9)
            paint(ctx, LIP, LIP_LINE, 2)
            ctx.rectangle(x - 22, y - 6, 44, 11)
            paint(ctx, TEETH, "#9A9A9A", 1.5)
    else:
        ctx.set_source_rgb(*(v / 255 for v in rgb(LIP_LINE)))
        ctx.set_line_width(4 if shape == "A" else 3)
        ctx.set_line_cap(cairo.LINE_CAP_ROUND)
        ctx.move_to(x - w + 5, y)
        bend = 0 if shape == "A" else 7
        ctx.curve_to(x - 15, y + bend, x + 15, y + bend, x + w - 5, y)
        ctx.stroke()
    out = background.copy().convert("RGBA")
    out.alpha_composite(to_image(surface))
    return out.convert("RGB")


def to_rgb565(image):
    a = np.asarray(image.convert("RGB")).astype(np.uint16)
    return (((a[..., 0] >> 3) << 11) | ((a[..., 1] >> 2) << 5) | (a[..., 2] >> 3)).astype("<u2").tobytes()


class Icons:
    def __init__(self, folder):
        self.folder = Path(folder)

    def get(self, code, size):
        return Image.open(self.folder / f"emoji_u{code}.png").convert("RGBA").resize((size, size), Image.LANCZOS)


def draw_tile(icon, background):
    tile = Image.new("RGBA", (TILE_W, TILE_H), (*rgb(background), 255))
    tile.alpha_composite(icon, ((TILE_W - icon.width) // 2, (TILE_H - icon.height) // 2))
    return tile.convert("RGB")


def draw_hand(icon, letter):
    sprite = Image.new("RGBA", (HAND, HAND), (0, 0, 0, 0))
    sprite.alpha_composite(icon, (0, HAND - icon.height))
    if letter:
        surface, ctx = canvas(HAND, HAND)
        ellipse(ctx, HAND - 24, 24, 22, 22)
        paint(ctx, "#1D4ED8", "#FFFFFF", 3)
        ctx.select_font_face("DejaVu Sans", cairo.FONT_SLANT_NORMAL, cairo.FONT_WEIGHT_BOLD)
        ctx.set_font_size(26 if len(letter) == 1 else 20)
        ex = ctx.text_extents(letter)
        ctx.move_to(HAND - 24 - ex[0] - ex[2] / 2, 24 - ex[1] - ex[3] / 2)
        ctx.set_source_rgb(1, 1, 1)
        ctx.show_text(letter)
        sprite.alpha_composite(to_image(surface))
    return sprite


class Pack:
    """Layout: "DCA1", count, then count x (name[24], kind, w, h, offset, size), then 16-byte-aligned data."""
    RGB565, RGB565A8, WAV = 1, 2, 3

    def __init__(self):
        self.entries = []

    def add(self, name, kind, data, w=0, h=0):
        assert len(name.encode()) < 24, name
        self.entries.append((name, kind, w, h, data))

    def image(self, name, image):
        if image.mode == "RGBA":
            alpha = np.asarray(image)[..., 3].astype(np.uint8).tobytes()
            self.add(name, self.RGB565A8, to_rgb565(image) + alpha, *image.size)
        else:
            self.add(name, self.RGB565, to_rgb565(image), *image.size)

    def write(self, path):
        head, body = b"", b""
        start = 16 + 40 * len(self.entries)
        start += -start % 16
        for name, kind, w, h, data in self.entries:
            head += struct.pack("<24sHHHHII", name.encode(), kind, w, h, 0, start + len(body), len(data))
            body += data + bytes(-len(data) % 16)
        blob = struct.pack("<4sI8x", b"DCA1", len(self.entries)) + head
        path.write_bytes(blob + bytes(start - len(blob)) + body)
        return path.stat().st_size


def wav_bytes(audio):
    buffer = io.BytesIO()
    with wave.open(buffer, "wb") as f:
        f.setnchannels(1)
        f.setsampwidth(2)
        f.setframerate(config.SAMPLE_RATE)
        f.writeframes((np.clip(audio, -1, 1) * 32767).astype("<i2").tobytes())
    return buffer.getvalue()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--icons", required=True)
    icons = Icons(parser.parse_args().icons)
    pack = Pack()

    tiles_dir = REPO / "sdcard" / "tiles"
    for page, (folder, background, tiles) in enumerate(PAGES, 1):
        (tiles_dir / folder).mkdir(parents=True, exist_ok=True)
        for slot, (label, icon, text) in enumerate(tiles, 1):
            picture = draw_tile(icons.get(icon, 92), background)
            sound = wav_bytes(tts.speak((text or label) + ".").audio)
            pack.image(f"tile{page}{slot}:{label}", picture)
            pack.add(f"say{page}{slot}", Pack.WAV, sound)
            picture.save(tiles_dir / folder / f"{slot}_{label}.png")
            (tiles_dir / folder / f"{slot}_{label}.wav").write_bytes(sound)
    pack.add("i_want_this", Pack.WAV, wav_bytes(tts.speak("I want this!").audio))

    face = draw_face()
    pack.image("face", face)
    patch = face.crop((MOUTH_X, MOUTH_Y, MOUTH_X + MOUTH_W, MOUTH_Y + MOUTH_H))
    for shape in MOUTHS:
        pack.image(f"mouth_{shape}", draw_mouth(shape, patch))
    for cue in cues.HAND_CUES:
        pack.image(f"hand_{cue['id']}", draw_hand(icons.get(cue["icon"], 84), cue["letter"]))
    for word in lesson.WORDS.values():
        pack.image(f"hint_{lesson.slug(word['id'])}", icons.get(word["icon"], HINT))
    for name, code, size in (("icon_talk", "1f4ac", 40), ("icon_camera", "1f4f7", 40), ("icon_star", "2b50", 40)):
        pack.image(name, icons.get(code, size))

    out = REPO / "firmware" / "main"
    size = pack.write(out / "assets.bin")
    rows = "\n".join(f'    {{"{c["id"]}", {c["x"]}, {c["y"]}}},' for c in cues.HAND_CUES)
    (out / "cue_table.h").write_text(
        "// Generated by tools/make_assets.py from backend/app/hand_cues.json. Do not edit.\n#pragma once\n"
        f"#define MOUTH_X {MOUTH_X}\n#define MOUTH_Y {MOUTH_Y}\n"
        "static const struct { const char *id; short x, y; } HAND_CUES[] = {\n" + rows + "\n};\n")
    print(f"assets.bin: {len(pack.entries)} items, {size / 1048576:.2f} MB")


if __name__ == "__main__":
    main()
