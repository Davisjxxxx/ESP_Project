"""Make a messy microSD card: phone photos, wrong formats, hidden macOS files, damaged pictures."""
import sys
import wave
from pathlib import Path

from PIL import Image, ImageDraw

root = Path(sys.argv[1]) / "tiles"
family, pets, junk = root / "1_Family", root / "2_Pets", root / "3_Junk"
for folder in (family, pets, junk, root / "4_Empty"):
    folder.mkdir(parents=True, exist_ok=True)


def wav(path, bits):
    with wave.open(str(path), "wb") as f:
        f.setnchannels(1)
        f.setsampwidth(bits // 8)
        f.setframerate(16000)
        f.writeframes(bytes(bits // 8 * 8000))


phone = Image.new("RGB", (4032, 3024), "white")
ImageDraw.Draw(phone).rectangle((1000, 700, 3000, 2300), fill=(255, 0, 0))
phone.save(family / "1_Grandma.jpg", quality=90)
wav(family / "1_Grandma.wav", 16)
dog = Image.new("RGBA", (300, 300), (0, 0, 0, 0))
dog.save(family / "2_Dog.png")
Image.new("RGB", (200, 1200), "blue").save(family / "3_Tall.PNG")
wav(family / "3_Tall.wav", 24)  # 24-bit: the device only plays 16-bit
Image.new("RGB", (1600, 200), "green").save(family / "4_Wide.jpeg", quality=80)
(family / "._1_Grandma.jpg").write_bytes(b"\0" * 4096)
(junk / "1_Broken.png").write_bytes(b"\x89PNG\r\n\x1a\n" + b"\0" * 500)
(junk / "2_Broken.jpg").write_bytes((family / "4_Wide.jpeg").read_bytes()[:200])
phone.resize((800, 600)).save(junk / "3_Progressive.jpg", progressive=True)
Image.new("RGB", (3000, 2000)).save(junk / "4_Huge.png")
(junk / "5_Grandma copy.heic").write_bytes(b"not a picture")
(junk / "notes.txt").write_text("hello")
for i in range(10):
    Image.new("RGB", (304, 208), (i * 20, 100, 200)).save(pets / f"{i}_Pet {i}.png")
