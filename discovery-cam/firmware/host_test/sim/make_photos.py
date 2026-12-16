"""What the simulated camera sees: PHOTO with a coloured square in each corner, so a wrong turn or flip shows.

Usage: make_photos.py PHOTO OUT_DIR     writes preview.jpg (640x480) and full.jpg (2560x1920)
Top left red, top right green, bottom left blue, bottom right yellow.
"""
import sys
from pathlib import Path

from PIL import Image, ImageDraw

photo, out = Image.open(sys.argv[1]).convert("RGB"), Path(sys.argv[2])
for name, w, h in (("preview", 640, 480), ("full", 2560, 1920)):
    # Grain, so the files are as big as real ones: about 60 KB and 1 MB.
    grain = Image.effect_noise((w, h), 60).convert("RGB")
    picture, s = Image.blend(photo.resize((w, h)), grain, 0.12), w // 8
    draw = ImageDraw.Draw(picture)
    for x, y, colour in ((0, 0, (255, 0, 0)), (w - s, 0, (0, 255, 0)), (0, h - s, (0, 0, 255)), (w - s, h - s, (255, 255, 0))):
        draw.rectangle((x, y, x + s, y + s), fill=colour)
    picture.save(out / f"{name}.jpg", quality=85, subsampling="4:2:2")  # the sensor's own format is 4:2:2
