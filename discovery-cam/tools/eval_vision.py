#!/usr/bin/env python3
"""Measure how well a vision model does on photos from YOUR home before trusting it with a child.

  photos/banana/*.jpg, photos/shoe/*.jpg ...        folder name = what is really in the photo
  backend/.venv/bin/python tools/eval_vision.py photos qwen3-vl:4b-instruct qwen2.5vl:3b

The model looks at each photo once. The answer is then compared with the right word (should match) and
with every other quest word (should not). Take the photos in the light the child will play in.

If right objects are missed, read what the model called them and add that name to "aliases" in
backend/app/words.json.
"""
import asyncio
import statistics
import sys
from pathlib import Path

import httpx

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "backend"))
from app import config, lesson, vision  # noqa: E402


async def main(folder: Path, models: list[str]):
    photos = [(p, d.name) for d in sorted(folder.iterdir()) if d.name in lesson.BY_SLUG for p in sorted(d.glob("*.jp*g"))]
    if not photos:
        sys.exit(f"No photos. Expected folders named like: {', '.join(list(lesson.BY_SLUG)[:5])} ...")
    config.VISION_TIMEOUT_S = 120
    async with httpx.AsyncClient() as client:
        for model in models:
            config.VISION_MODEL = model
            hits, errors, times, mixups = 0, 0, [], []
            warmup = await client.post(f"{config.OLLAMA_URL}/api/generate", json=vision.model_settings(), timeout=300)
            warmup.raise_for_status()
            for path, truth in photos:
                try:
                    answer = await vision.look(client, path.read_bytes())
                except vision.VisionError as error:
                    errors += 1
                    print(f"  {path}: {error}")
                    continue
                times.append(answer["ms"])
                matched = [w for w, data in lesson.WORDS.items() if vision.decide(answer, w, data["aliases"])]
                right = lesson.BY_SLUG[truth]
                hits += right in matched
                if right not in matched:
                    print(f"  {path}: MISSED {right}. Model saw {answer.get('main_object')!r}, {answer.get('objects')}")
                # Other real objects in the background are fine, so list these for a person to judge.
                mixups += [f"  {path}: also counts as {w}" for w in matched if w != right]
            print("\n".join(mixups))
            slow = statistics.quantiles(times, n=20)[-1] if len(times) > 1 else 0
            print(f"{model}: right object found {hits}/{len(photos)}, other words matched {len(mixups)} (check the list), "
                  f"typical {statistics.median(times or [0]):.0f} ms, slowest 5% {slow:.0f} ms, errors {errors}")


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    asyncio.run(main(Path(sys.argv[1]), sys.argv[2:] or [config.VISION_MODEL]))
