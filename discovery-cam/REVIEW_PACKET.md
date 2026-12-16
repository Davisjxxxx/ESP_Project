# Review packet: Discovery Cam MVP

Read `docs/PLAN.md` first for design decisions and API contracts. Screens are in `docs/screens.png`.

## Status: what is proven and what is not

| Claim | Evidence |
|---|---|
| Firmware compiles and links for the ESP32-S3 | ESP-IDF 5.5.4, with the library versions Waveshare pinned. 4.5 MB image in an 8 MB slot. |
| App logic, networking and concurrency work | The real `main.c` and every module run on a PC against the real FastAPI server, with simulated camera, speaker, Wi-Fi and card. Includes button mashing while Wi-Fi drops in and out, a speaker that fails to start, and a camera that only works at a slower clock. No memory errors, leaks or data races reported. |
| Every screen draws and every button responds | Real UI code, real LVGL 9.6, simulated touches |
| Backend works | 37 tests, plus a full run of `tools/setup.sh` from a clean copy |
| Voice, mouth timing and clip sync | Real Kokoro output for all 20 words. A test clip's beeps and flashes matched within 10 ms after conversion. |
| **Runs on the actual device** | **NOT TESTED. No hardware was available.** |
| **Qwen recognizes real photos, and how fast** | **NOT TESTED. A stand-in answered for it.** |
| **The voice sounds right** | **NOT CHECKED BY EAR. Only measured.** |
| **`flash.sh --build` compiles on your machine** | **NOT TESTED. The sandbox could not reach Espressif's component registry, so the same versions came from GitHub, with small build-file edits.** |

Rerun everything: `firmware/host_test/run_all.sh any_photo.jpg` (about 4 minutes).

## Architecture

```
 Laptop (Linux, 8 GB GPU)                            ESP32-S3-Touch-LCD-3.5B-C
 +--------------------------------+                  +------------------------------------------------+
 | Ollama  (localhost only)       |                  | main task: owns the state machine, one queue   |
 |   qwen3-vl:4b-instruct         |                  |   ^ events, each with a tag                    |
 |      ^                         |   home Wi-Fi     |   |                                            |
 | FastAPI :8000  (device key)    | <-------------->| +-+--------+ +----------+ +--------+ +--------+ |
 |   /quest/next  /quest/validate |  HTTP: JPEG up   | | net      | | view     | | audio  | | clip   | |
 |   /tts/fallback  /audio        |  JSON, WAV down  | | (core 0) | | camera   | | speaker| | MJPEG  | |
 |      ^                         |                  | +----------+ +----------+ +--------+ +--------+ |
 | Kokoro voice (CPU, ahead of    |                  | +----------+ +--------------------------------+ |
 |   time), phoneme to mouth+hand |                  | | tiles    | | LVGL: draws, forwards touches  | |
 +--------------------------------+                  | | (core 0) | +--------------------------------+ |
                                                     | +----------+                                    |
                                                     | flash: 18 tiles, voice, teacher, hand cues      |
                                                     | microSD: your tiles, teacher clips, photos      |
                                                     +------------------------------------------------+
```

State machine: see `docs/PLAN.md`. Logic is in `firmware/main/fsm.c`.

**Ownership rules to audit against**

1. Only the main task changes state or calls `audio_play`, `audio_stop`, `clip_start`, `clip_stop`.
2. The camera has one frame. After `EV_FROZEN` exactly one holder calls `viewfinder_release()`: the main task in Snap-to-Show, or the network task as soon as the last byte is sent (or the child leaves).
3. The quest memory is rewritten only when no quest is in use (`s_quest_ready` is false).
4. Touch callbacks run with the display locked, so they never wait. A full queue drops the tap. The main task never calls `app_post()`, because it is the one that empties the queue.
5. A buffer passed to `audio_play` stays valid until `EV_AUDIO_DONE` or until `audio_stop()` returns.

## PSRAM budget (8,192 KB)

| Item | KB | Lifetime |
|---|---:|---|
| LVGL frame, 320x480 | 300 | always |
| Camera JPEG buffer, sized for a 5 MP photo | 1,280 | always |
| Turned copy of the screen | 300 | always |
| Viewfinder, 2 x 320x240 | 300 | always |
| Quest pack (packs measured 0.7 to 0.9 MB) | 1,536 | always, one fixed block |
| JSON buffer, two task stacks | 32 | always |
| Picture tiles, 30 x 31 KB at most | 926 | until the card is read again |
| Snap-to-Show photo | 357 | from the first snap |
| Clip player: 2 full frames, stream buffer, stack | 704 | from the first clip |
| Clip sound, 12 s at 16 kHz | 384 | one clip (limit 1,024) |
| Tile sound, typical | 50 | one sound (limit 512) |
| Wi-Fi, LVGL objects, other (estimate) | 250 | always |
| **Everything at once** | **6,419 (78%)** | |
| Brief peak: photo on its way to the card | +1,000 | If it does not fit, "Could not save" |
| Brief peak: book reload + phone photo used as a tile | +926, + its file size | If it does not fit, that tile is skipped. `tools/make_tiles.py` avoids this by shrinking them |

No TLS, so no TLS buffers. The 2.5 MB of built-in pictures and sound is read directly from flash.

**Internal RAM (the tighter limit):** 130 KB of 342 KB is used at build time, leaving 212 KB. My estimate for Wi-Fi, DMA buffers, stacks and the JPEG decoder is about 170 KB, so the margin is roughly 40 KB. **Check this first on real hardware.** Every state change logs `internal N (lowest ever N, largest DMA block N)` and `stack bytes never used: main N audio N ...`. Worry if the lowest is under 20 KB or any stack has under 500 bytes left.

## Hardware checklist, in order

Watch the log while testing: `backend/.venv/bin/pip install pyserial`, then `backend/.venv/bin/python -m serial.tools.miniterm /dev/ttyACM0 115200`

- [ ] **Boot, no card, no Wi-Fi.** Talk page appears. Log says `ready to talk at N ms` and shows no `settings: ESP_ERR_NVS_...` warning.
- [ ] **Wi-Fi join.** With credentials flashed, log prints `on home Wi-Fi`.
- [ ] **Touch.** Corner tiles respond. One swipe turns one page.
- [ ] **Speaker.** Tiles are clear at the default 70% volume, with no clicks between sounds.
- [ ] **Camera.** Picture is upright and not mirrored. Waveshare tested raw mode; **JPEG mode on this board is my assumption**. After about 8 s without a picture the device drops from 20 to 10 MHz by itself and logs `trying 10 MHz` (watch for I2C errors on touch/audio right after). If the log says `FB-OVF`, the photo was too big for its buffer: raise `jpeg_quality` (a higher number is a smaller file), not the clock. `EV-EOF-OVF` or `NO-EOI` point to the clock or memory bandwidth. Do not use exactly 16 MHz: this driver treats it as a request for a different DMA mode.
- [ ] **Shutter.** The red button and the BOOT button both work. Can BOOT be reached with the case on?
- [ ] **Shared I2C bus.** Tap tiles quickly for a minute while sound plays. No `I2C` errors.
- [ ] **Internal RAM** during and after a quest upload, a clip and a Snap-to-Show (check `lowest ever` and `largest DMA block` under active load, not just idle).
- [ ] **SD speed.** Log prints `N pages in N ms`. For clips, `showed N of N frames`: aim for 95%.
- [ ] **Sync.** Film a clip and a cartoon lesson at 240 fps. `PICTURE_LEAD_MS` (30) in `ui.c` is a guess.
- [ ] **Wi-Fi.** Walk out of range during a quest, then come back.
- [ ] **Vision.** Take 5 photos of each object in normal evening light and run `tools/eval_vision.py`.
- [ ] **Battery.** Hours of real use. The screen dims after 90 s but the device never sleeps.

| Signal | GPIO | Signal | GPIO |
|---|---|---|---|
| I2C SDA, SCL (touch, sound, power, camera) | 8, 7 | Camera XCLK, PCLK | 38, 41 |
| Display CS, CLK | 12, 5 | Camera VSYNC, HREF | 17, 18 |
| Display D0 to D3 | 1, 2, 3, 4 | Camera D0 to D7 | 45, 47, 48, 46, 42, 40, 39, 21 |
| Backlight | 6 | SD CLK, CMD, D0 | 11, 10, 9 |
| I2S MCLK, BCLK, LRCLK | 44, 13, 15 | BOOT | 0 |
| I2S out, in | 16, 14 | PWR button | I/O expander pin 6 |

All from Waveshare's board package. GPIO 44 is also the UART receive pin, so logging goes over USB only.

## For a speech-language pathologist, before a child uses it

1. **Slow repetition with gaps ("ba... na... na").** Built as you specified. But ASHA lists disrupted transitions between syllables as a core feature of CAS, and a trial of the ReST treatment measured gaps between syllables as an error to reduce. Modeling gaps may work against the goal. `REP1_STYLE=connected` in `backend/.env` switches to a stretched word with no gaps.
2. **Hand cues are placeholders.** Cue systems differ between clinicians. Match `backend/app/hand_cues.json` to the one the child already uses. Real teacher clips avoid this.
3. **Mouth shapes** use a 9-shape cartoon set. "Sh" and "ch" show teeth, not rounded lips.
4. **Is 2 seconds enough** time to respond? Change `REP_PAUSE_MS`.
5. **Listen to all 20 words.** They are in `backend/cache/*/lesson.wav`.

Sources: [ASHA practice portal on CAS](https://www.asha.org/practice-portal/clinical-topics/Childhood-apraxia-of-speech), [ReST and ultrasound biofeedback trial](https://pubs.asha.org/doi/pdf/10.1044/2022_AJSLP-22-00144?download=true). I read search extracts of these, not the full papers.

## Known gaps

- If the laptop's address changes, the device cannot find it. Reserve the address in your router, or run `./flash.sh --wifi` again.
- The Wi-Fi password and device key are stored unencrypted in the device's flash.
- Photos cross the home network unencrypted beyond the Wi-Fi's own protection.
- No volume control, no over-the-air updates. The battery warning (under 20%) has not been seen on hardware.
- Only 6 saved photos. The device never deletes one; remove them on a computer.
- The picture book is English only, and labels use basic Latin letters.

## Review 1 (Gemini Neon, 15 Dec 2026)

Each finding was checked against the code and the vendor drivers. The two deadlocks were reproduced with a failing test before being fixed.

| Finding | Verdict | What was done |
|---|---|---|
| Device hangs if the speaker cannot be claimed | **Real.** Reproduced: everything froze, the picture book included. | `audio_start()` now waits to hear whether the claim worked. The suggested fix (claim it in `audio_start()`) was **not** used: the board package only lets the claiming task play, so it would have silenced the device. |
| Main task can deadlock on its own full queue | **Real.** Reproduced. Needs a broken speaker plus rapid taps, so "should fix", not "blocker". | A flag handled in `tick()`. The suggested non-blocking send was **not** used: a full queue would drop the event and strand the child on the teacher screen. |
| Upload can outlive the 20 s limit and leave the viewfinder frozen | **Real.** | The photo is copied and the camera freed before uploading. Requests also have a true total time limit. |
| The prompt tells the model the quest word, so "named independently" was not true | **Real.** The packet overstated this guard. | The model is no longer told the word. A test checks that no quest word or alias appears in the prompt. Accuracy on real photos is still unknown. |
| Again and Next are hidden until the lesson ends | **Agreed.** | Next appears after the first repetition. Again still waits for the end. |
| Failed clip keeps up to 1 MB | **Real, minor.** | Freed at once. |
| An empty device key turns security off | **Real.** | The server refuses to start without a key. |
| Move the clip stack to PSRAM | **Reasonable.** | Done. Watch `showed N of N frames` in case it slows decoding. |
| Measure stack use | **Reasonable.** | Logged at every state change. |
| JPEG mode at 20 MHz may fail | **Fair risk, unproven.** | Automatic fallback to 10 MHz. The suggested range included 16 MHz, which changes the driver's DMA mode, and `FB-OVF` is a buffer-size error that a slower clock does not address. |
| A tap can speak the new tile if the book is swapped at that instant | **Real, rare.** | Accepted. The window is under a tenth of a second, at start-up or after saving a photo. |
| Default to connected speech, not gaps | **Agree with the concern.** | Not changed: this is the owner's and the SLP's decision. |
| Snap-to-Show without a Talk button; load the whole quest first; new connection per request; key over HTTP at home | **No change needed.** | |

## Review 2 (15 Dec 2026 — Pre-Deploy Hardening)

| Finding | Verdict | What was done |
|---|---|---|
| `log_stacks()` scheduler pause + missing system stacks | Acceptable for bring-up, incomplete coverage. | Added `LVGL` and `cam_task` to `log_stacks()` in `main.c`. Gate or remove after hardware bring-up confirms margins. |
| Camera 20→10 MHz restart on shared I2C + failed restart loop | Real risk + 2 small bugs. | `view_task` now skips camera restart if the user already left Camera (`s_mode == PAUSED`), parks cleanly if 10 MHz init fails, and `main.c` sets `s_camera_ok = false` on `EV_CAMERA_FAILED`. If 20 MHz fails on hardware, switch `CLOCK_FAST` to 10 MHz directly rather than relying on runtime re-probe. |
| `words.json` aliases + `-y` pluralization | 3 false-positive traps + missing compounds. | Tightened `"glass"`, `"sheet"`, `"cap"`; removed redundant aliases; added compound/common aliases; added `-y → -ies` matching in `vision.py` with regression tests. |
| `flash.sh` `write-flash` compatibility | Breaks on `esptool` 4.x. | `flash.sh` now pins `esptool>=5` on install and auto-selects `write-flash` vs `write_flash` by version. |
| `firmware/prebuilt/discovery_cam.bin` freshness | **Needs rebuild to include Review 2 C edits.** | Prebuilt binary is from v2 (post-Review 1). Flash prebuilt for immediate smoke test, or run `./flash.sh --build` with ESP-IDF 5.5.4 to include Review 2 `viewfinder.c`/`main.c` fixes. |

## Still open for hardware bring-up

1. Verify `./flash.sh --build` compiles cleanly with ESP-IDF 5.5.4 against Espressif's Component Registry.
2. Confirm whether the OV/GC camera works in JPEG mode at 20 MHz or needs `CLOCK_FAST` set to 10 MHz permanently.
3. Run `tools/eval_vision.py` on real evening-light home photos (watching `chair`/`door`/`window` background mixups) and get SLP sign-off on `REP1_STYLE=connected` vs `segmented`.
