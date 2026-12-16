# Version 0.2 handoff: full camera, turning screen

For two readers: the CLI agent that can reach the device, and the reviewer (Gemini Neon). Both start here.

## What changed, and why

| Reported on the real device | Cause | Now |
|---|---|---|
| Photos are terrible | The firmware asked the 5 MP sensor for 640x480 | Every photo is 2560x1920, the largest size the camera driver accepts (97% of the sensor). The live preview stays small and fast. |
| Camera picture is reversed | The flip was fixed in code and wrong | Turned half way round by default. **Flip** and **Mirror** buttons on a setup page correct anything else, and the choice is remembered. |
| Screen does not turn | The motion chip was never read | All screens work all four ways up. Photos stay upright for the child, the file and the AI model. |
| "Why are we not using everything?" | See the hardware table below | Gyroscope picks a steady moment for photos and wakes the screen on pick-up. Low-battery warning added. |

Also fixed: the sound locator kept polling every second if the laptop disappeared during a ring.

## Proven, and not proven

**Proven on a PC:** the real firmware code runs against the real server in a simulator, in all four directions, with faults injected (no speaker, no motion chip, slow camera, photos too big for the buffer). No memory errors, leaks or data races. 52 server tests pass. The firmware compiles for the board.

**Not proven. Only the device can show it:**

1. The sensor really delivers 2560x1920 JPEG at 20 MHz on this board.
2. Exposure settles within the 2 frames thrown away after the size change (`SETTLE_FRAMES` in `viewfinder.c`).
3. The new default picture direction is right.
4. The focus test. It moves the lens through registers 0x3602 and 0x3603, then compares JPEG sizes. "No focus motor found" is strong evidence, not proof: the board's schematic marks the motor's power parts (R6, R7) as possibly not fitted.
5. Turning feels quick enough. Each turned frame costs one extra copy in PSRAM, estimated at 10 to 20 ms.

## For the CLI agent

Do not merge until the checks pass. Keep serial logs, photos, `backend/.env` and Wi-Fi details out of Git.

1. Apply the patch on a new branch. From the repository root: `git switch -c v0.2 && git am PATCH_FILE`.
2. Add `KEEP_PHOTOS=~/Pictures/Discovery-Cam-test` to `backend/.env`, then restart the server. This saves each quest photo at full size for judging quality.
3. Flash with `./flash.sh`, no options. **The application alone is not enough:** the partition table has a new `prefs` partition. Use `./flash.sh --build` to compile it yourself.
4. Ask Jason to do the setup page. It opens by itself on the first start.
5. Watch the serial log during these checks, and record the results in `docs/BRINGUP.md`:

| Check | Good | Bad, and what to do |
|---|---|---|
| Take 5 quest photos in daylight, 5 in evening light | `cam: photo 2560x1920, N KB, quality 10, frame 3, ... ms` under 2,000 ms | `fell back to a 640x480 photo`: full size is failing. Look for `FB-OVF` (too big: raise `s_quality`), or `NO-EOI` and `EV-EOF-OVF` (clock or bandwidth: try `CLOCK_FAST` at 10 MHz). |
| Open those photos at 100% | Sharp in the middle, colors right | First photos darker or lighter than the preview: raise `SETTLE_FRAMES` to 4. Evenly blurred: see "Buying a camera". |
| Turn the device all four ways on Talk and Camera | Settles in about half a second, tiles respond where they are drawn | Wrong way round: redo **This way up**. Log shows `direction learned: up N, right N`. |
| Press BOOT 20 times on Camera | One photo per press, no extra ones | The motion chip's INT1 pin shares GPIO0 with BOOT. Extra presses mean it is driving that pin. |
| Tap tiles fast for a minute | No `I2C` errors | The motion chip adds about 40 reads a second to the shared bus. Raise `PERIOD_MS` in `motion.c`. |
| Memory lines at each screen change | Internal `lowest ever` over 20 KB, free PSRAM over 1,000 KB after one photo and one teacher clip | Report the numbers before changing anything. |
| microSD, once a card is fitted | Star saves `photos/Photo_0001.jpg` at about 1 MB, and the tile appears in Talk | `Could not save`: report the `sdmmc` lines. |

6. Report: log lines for all 10 photos, the smallest memory numbers, the result of **Set focus**, and which photos look bad and how (blurry, dark and grainy, or blocky).

## For the reviewer

Read `viewfinder.c`, `motion.c`, `turn.c`, `screen.c`, the setup section of `main.c`, and `request()` in `net.c`. Please attack these first:

1. **One frame buffer, two sizes.** `full_photo()` checks the size in every JPEG header, because a frame already on its way arrives at the old size. Is there a path where a wrong-size frame is held?
2. **The photo is uploaded straight from the camera's buffer.** A copy would cost another 1.3 MB of PSRAM. `viewfinder_release()` must run exactly once on every path out of `request()`.
3. **Leaving at any moment.** Talk must answer at once, even mid-capture, mid-upload or mid-focus. A focus test (about 3 s) is not cancelled when someone leaves; the preview returns when it ends.
4. **Rotation.** `screen.c` wraps the board package's private `flush_cb`. Is there a safer public way in LVGL 9.6 with full-frame rendering?
5. **Turning is blocked** during setup, capture and upload. Is anything else left half drawn after a turn?

Two choices to challenge: tiles go from two across to three across when held sideways, so their positions change. The reading order stays the same, but some AAC approaches want fixed positions. And the model gets a 1024-pixel copy of the photo (`VISION_SIDE`), not all 5 MP.

## What is on this board, and what we use

| Part | Used for | Not used, and the idea |
|---|---|---|
| Camera, 5 MP | Full size photos | Night mode for dark rooms, if evening photos are grainy |
| Accelerometer and gyroscope | Screen direction, steady photos, wake on pick-up | Shake to clear, "find me" when dropped |
| Battery chip | Low-battery warning, setup page | Deep sleep. The device still never sleeps fully. |
| Speaker | Words, lessons, locator | |
| **Microphone** | **Nothing** | **Best next step:** the child says the word and hears it back right after the teacher. Keep it on the device, never saved. Ask the SLP first. |
| microSD | Tiles, teacher videos, photos | |
| Clock chip | Nothing | Quiet hours at bedtime |
| PWR button | On and off only | |
| Bluetooth | Nothing | No need yet; it would use scarce memory |

## Buying a camera

Not yet. Decide from the test photos:

- **Sharp at 100%:** keep this camera.
- **Dark and grainy:** it needs light, or night mode. A new OV5640 will not fix it.
- **Evenly blurry in good light, and the lens is clean:** the focus is set for the wrong distance. An autofocus OV5640 with the same 24-pin connector is the one to buy. Check the two parts R6 and R7 on the board first.
- **No camera beats this sensor on this chip.** It has no MIPI port, and USB cameras on it stop near 800x480.
