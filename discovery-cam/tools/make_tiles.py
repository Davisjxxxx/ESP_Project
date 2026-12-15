#!/usr/bin/env python3
"""Prepare your own photos and voice recordings as picture-book tiles.

  backend/.venv/bin/python tools/make_tiles.py ~/Pictures/family sdcard/tiles/4_Family

Each picture becomes one tile. Name files in the order you want, for example "1_Grandma.jpg" with
"1_Grandma.m4a" (any sound format). Phone photos are turned the right way up, cropped and shrunk.
"""
import subprocess
import sys
from pathlib import Path

from PIL import Image, ImageOps

SIZE = (304, 208)  # twice the on-screen size, same shape
PICTURES = {".jpg", ".jpeg", ".png", ".webp", ".bmp"}
SOUNDS = {".m4a", ".mp3", ".wav", ".ogg", ".aac", ".flac", ".opus"}

if len(sys.argv) != 3:
    sys.exit(__doc__)
source, target = Path(sys.argv[1]).expanduser(), Path(sys.argv[2])
target.mkdir(parents=True, exist_ok=True)
pictures = sorted(p for p in source.iterdir() if p.suffix.lower() in PICTURES and not p.name.startswith("."))
if not pictures:
    sys.exit(f"No pictures in {source}")
if len(pictures) > 6:
    print(f"A page holds 6 tiles; only the first 6 of {len(pictures)} will show. Split them into folders.")
for picture in pictures:
    image = ImageOps.exif_transpose(Image.open(picture)).convert("RGBA")
    white = Image.new("RGBA", image.size, "white")
    ImageOps.fit(Image.alpha_composite(white, image).convert("RGB"), SIZE).save(target / f"{picture.stem}.png")
    sound = next((s for s in source.glob(f"{picture.stem}.*") if s.suffix.lower() in SOUNDS), None)
    if sound:
        subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-y", "-i", str(sound), "-t", "10", "-ac", "1",
                        "-af", "loudnorm=I=-16:TP=-1.5", "-ar", "24000", "-c:a", "pcm_s16le",
                        str(target / f"{picture.stem}.wav")], check=True)
    print(f"{picture.stem}: picture{' + sound' if sound else ' (no recording, so it will say I want this)'}")
