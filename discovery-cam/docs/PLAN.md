# Architecture review and optimized plan

## Verdict

The concept is sound and fits the hardware. The plan as written had one wrong assumption about the board, one security hole, and several timing risks. All are fixed below. The change that cuts the most risk: build on Waveshare's own tested board package instead of writing drivers.

## What I changed, and why

| Your plan | What I built | Why |
|---|---|---|
| Write or stub board drivers | Waveshare's board package, pinned to commit `3698bca` | It is their factory firmware for this exact board. Display, touch, speaker, SD and power are already tested. |
| microSD over SPI | 1-bit SDMMC | That is how the board is wired (GPIO 9, 10, 11). An SPI driver setup would not match it. |
| Two 320x480 LVGL buffers | One, plus a 13 KB transfer strip | Waveshare's driver needs only one. Saves 300 KB. |
| Stop camera DMA before upload | Hold the only frame buffer | With one buffer, holding the frozen photo leaves the driver nowhere to write, so DMA stops by itself. No teardown and no restart delay. |
| Viewfinder in raw pixels (implied) | JPEG straight from the camera | Roughly 40 KB per frame instead of 614 KB. The same JPEG is uploaded, not re-encoded. Espressif's camera notes warn that raw modes can lose data when Wi-Fi is on. |
| Ollama open on the network | Ollama on localhost; only FastAPI is exposed, with a device key | Ollama has no login. Opening it would let anything on your Wi-Fi use your GPU. Both run on the same laptop, so nothing is lost. |
| `qwen2.5vl:7b` or `3b` | `qwen3-vl:4b-instruct` (one line to change) | Newer and 3.3 GB, so it fits beside a desktop in 8 GB. The `-instruct` ending matters: the bare `qwen3-vl` tags are slow "thinking" builds. |
| Speech generated on request | All 20 words recorded ahead of time; the full quest is loaded before the child takes the photo | The vision model is the only live step. If Wi-Fi drops mid-quest, the lesson still plays. |
| Slow speech from the voice model | One clean natural recording, stretched | Below about 0.7x speed, Kokoro added roughly 0.3 s of stray voicing before short words. |
| Mouth shapes guessed from audio | Mouth shapes from the voice model's own phoneme timing | Rhubarb (first spec) showed closed lips in the middle of "shoe". For motor practice that is worse than no picture. |
| Picture tiles on microSD only | The 18 default tiles also live in flash | "Help" and "Potty" must not depend on a card that can fall out. |

## Top failure modes

1. **Internal RAM, not PSRAM, is the tightest budget.** PSRAM peaks near 62%. The 340 KB of fast internal memory must hold Wi-Fi, camera DMA, display DMA and most task stacks. *Handled:* some Wi-Fi code and buffers and three task stacks moved out. The device logs the lowest free amount at every screen change.
2. **The vision model says yes too easily.** Small models tend to agree when asked "is this a banana?" *Handled:* the model is never told the quest word. It names what it sees, and the server compares that with the word and its aliases. A miss is cheap: after two, the child practices the word anyway.
3. **Video outruns the hardware.** The display driver redraws the full screen each time, and the JPEG decoder is published at 36 frames per second for this size before any other work. *Handled:* clips are 12 fps, the sound is the master clock, and late frames are skipped.
4. **Camera stalls while Wi-Fi connects.** The camera driver documents this ESP32-S3 problem and works around it. *Handled:* away from home, reconnect attempts back off to once a minute.
5. **Parents' photos.** A 12-megapixel phone photo takes about 2 seconds each to shrink on this chip (estimated from published decoder speed). *Handled:* the card loads in the background, built-in tiles appear within about 1.5 s, and `tools/make_tiles.py` shrinks photos properly.

## Framework: ESP-IDF 5.5.4

Not close. Waveshare's hardware-tested factory firmware for this board is ESP-IDF 5.5.4, and its notes say to retest before upgrading. It shares one I2C bus between touch, sound, power and camera, which is the part most likely to break in a mix of Arduino libraries. LVGL is 9.6, the version they pinned.

Do not upgrade the display driver (`esp_lcd_axs15231b` 1.0.0) casually. Waveshare's code relies on how that version treats its on/off setting.

## State machine

```mermaid
stateDiagram-v2
    [*] --> AAC_PICTURE_BOOK
    AAC_PICTURE_BOOK --> CAMERA_VIEWFINDER: Camera tab
    CAMERA_VIEWFINDER --> SNAP_TO_SHOW_OFFLINE: photo, no live quest
    CAMERA_VIEWFINDER --> FREEZE_AND_UPLOAD_WIFI: photo, live quest
    SNAP_TO_SHOW_OFFLINE --> CAMERA_VIEWFINDER: Back
    FREEZE_AND_UPLOAD_WIFI --> CAMERA_VIEWFINDER: retry (first miss)
    FREEZE_AND_UPLOAD_WIFI --> TEACHER_3X_PLAYBACK: found, or practice anyway
    TEACHER_3X_PLAYBACK --> CAMERA_VIEWFINDER: Next
    note right of AAC_PICTURE_BOOK
        The Talk button leads here from every
        state except the Snap-to-Show photo,
        which has its own Back button.
    end note
```

- A quest is **live** only if it is fully in memory, Wi-Fi is up, and quests are switched on. This is decided when the photo freezes.
- The transition logic is one pure function, `fsm_next()` in `firmware/main/fsm.c`.
- Every background answer carries a tag. Answers to abandoned questions are ignored.

## Network contracts

All requests carry `X-Device-Key`. Plain HTTP on the home network, no TLS.

**`GET /quest/next?skip=<quest_id>&cue=<hand_cue_id>`** (both optional)

```json
{
  "quest_id": "banana", "word": "banana", "syllables": "ba-na-na",
  "clips": {
    "prompt":   {"url": "/audio/banana-39edbd505d/prompt.wav", "bytes": 108044, "mouth": "0B 18E 118F", "hands": ""},
    "praise":   {"...": "same shape"},
    "retry":    {"...": "same shape"},
    "practice": {"...": "same shape"},
    "lesson":   {"url": "...", "bytes": 357014, "reps": [[200,1876],[3876,4587],[6587,7137]],
                 "mouth": "0X 231A 319C 408X", "hands": "0- 231b 408- 758n"}
  }
}
```

- `mouth` and `hands` are "milliseconds then value". Mouth values are A to H and X. Hand values are ids from `hand_cues.json`, or `-` for none.
- `bytes` is exact. The device rejects a download of any other size.
- The lesson is one file: the 2 second pauses are real silence, so nothing can drift.
- All audio is 16-bit mono WAV, 24 kHz. The player accepts 8 to 48 kHz, so your 16 kHz clips work too.

**`POST /quest/validate?quest_id=banana&attempt=1`** with the raw JPEG as the body (2560x1920, about 1 MB, with an EXIF tag for which way up; device buffer 1.25 MB, server accepts up to 2 MB). The server turns it upright and gives the model a copy with a longest side of `VISION_SIDE` (1024)

```json
{"outcome": "found", "seen": "banana", "ms": 1240}
```

`outcome` is `found`, `retry` or `practice`. If the vision model fails or takes over 12 s, the answer is `practice`. Unless `KEEP_PHOTOS` is set, photos are held in memory only and never saved.

**`GET /tts/fallback?word=truck`** returns the same pack for any other word. Pronunciation and syllables are worked out automatically, so check them by ear. The device does not call this yet; it is the hook for custom words.

**`GET /audio/<pack>/<clip>.wav`** and **`GET /health`**.

**microSD card**

```
tiles/1_Needs/1_I want this.png + .wav     number sets the order, the rest is the label
tiles/9_My photos/                         photos the child saves with the star (up to 6)
clips/banana.mjpeg + .wav + .reps          teacher videos from tools/make_clips.sh
```
