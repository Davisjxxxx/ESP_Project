# Discovery Cam

A two-tab handheld for a child with childhood apraxia of speech.

- **Talk:** a picture book that speaks. Works anywhere, with no Wi-Fi and no memory card.
- **Camera at home:** "Go find a banana!" Snap it, get praised, then practice the word three times with a teacher.
- **Camera away from home:** snap something, hand over the screen, tap "I want this!"

![Screens](docs/screens.png)

The screen turns with the device:

![Screens held sideways, and the setup page](docs/screens-sideways.png)

This is a practice aid, not a treatment. Have the child's speech-language pathologist review the lessons first. The list is in `REVIEW_PACKET.md`.

## Start here

**1. Set up the laptop once**

```
tools/setup.sh
```

This creates the device key in `backend/.env`. Keep that file private. Both scripts use port 8000 by default. If another service uses that port, set `DISCOVERY_CAM_PORT=8001` in that file before flashing.

**2. Flash the device over USB-C**

```
./flash.sh
```

Run it without options the first time after an update: version 0.2 also changes the memory layout. Use a 2.4 GHz Wi-Fi network. The script reads the key and proposes the laptop address. To rebuild from source, activate ESP-IDF 5.5.4 and run `./flash.sh --build` instead.

**3. Set it up, once**

The first start opens a setup page. It takes a minute:

1. Picture upside down? Tap **Flip picture**. Words backwards? Tap **Mirror it**.
2. Hold the device straight up and tap **This way up**. Turn it right, like a steering wheel, onto its side and tap again. The screen now turns with it.
3. Tap **Done**.

To come back later, open Talk and hold BOOT for 3 seconds. The page closes by itself after 2 minutes. These choices survive `./flash.sh`.

**4. Play**

```
tools/run_server.sh      # leave it open
```

Tap Camera. A quest appears when the device finds the laptop.

## Find a misplaced camera

On the home laptop, open **Find Discovery Cam** and click **Play sound**. The camera plays three rising notes every two seconds for up to 30 seconds. Click **Stop sound** on the laptop, tap the on-screen button on the camera, or press BOOT once. BOOT silences the locator without taking a photo while the locator is active.

The camera needs power, home Wi-Fi and access to the running home server. The laptop offers **Start home server** when the server is offline. A camera in the middle of an upload or lesson may take longer to answer. The window shows **Playing sound** after the device reports completing a chime. A request expires even if the camera is out of range.

Run `backend/.venv/bin/python tools/find_camera.py` to open the same window. Add `ring`, `stop`, or `status` for terminal use. Controls require the device key and a connection from the laptop itself. No new inbound port is needed. The locator uses sound only and does not access the camera sensor.

## Photos

Every photo uses the full sensor: 2560x1920, about 1 MB. The picture on screen is always smaller, because the screen has only 320x480 dots.

After the shutter, the device says **Hold still** for about a second. It uses the gyroscope to pick a steady moment. Good light matters more than anything else.

To look at photos at full size:

- **With a microSD card:** tap the star on a photo. The original goes in the `photos` folder on the card, and a small copy becomes a Talk tile.
- **Without a card:** add `KEEP_PHOTOS=~/Pictures/Discovery-Cam-test` to `backend/.env` and restart the server. Every quest photo is then saved on the laptop. Remove the line when you have finished testing; without it, photos are never saved.

## Make it yours

| To do this | Do that |
|---|---|
| Add your own picture tiles | `backend/.venv/bin/python tools/make_tiles.py ~/Pictures/family sdcard/tiles/4_Family`, then copy the `tiles` folder to a FAT32 card. Record your own voice: name it like the picture. |
| Keep the default tiles too | Copy all of `sdcard/tiles`. Pages on the card replace the built-in ones. Up to 4 pages of 6. |
| Add teacher videos | Film `banana_1.mov` (slow), `banana_2.mov` (smooth), `banana_3.mov` (natural), upright, face and hand in frame, then `tools/make_clips.sh FOLDER` and copy `sdcard/clips` to the card. |
| Change lesson pacing | Add lines to `backend/.env`, such as `REP1_STYLE=connected` or `REP_PAUSE_MS=3000`. Re-record with `cd backend && .venv/bin/python -m app.lesson` (about 3 minutes), then restart the server. |
| Change the quest words | Edit `backend/app/words.json`, then re-record as above |
| Try another vision model | `VISION_MODEL=qwen2.5vl:3b` in `backend/.env`. Compare models on your own photos with `tools/eval_vision.py`. |

## If something is wrong

| Problem | Try |
|---|---|
| `flash.sh` finds no device | Use a data cable. Hold BOOT while plugging in. |
| No quest ever appears | Check the 2.4 GHz network and allow the configured server port from your home network. Check the expected address with `tools/my_address.sh --url`. |
| It worked yesterday | The laptop's address may have changed. Run `./flash.sh --wifi`, and reserve the address in your router. |
| Every photo goes straight to practice | Ollama is not answering. The server window says why. |
| It saw the right thing but said to try again | The model may use a different name. Run `tools/eval_vision.py` to see what it says, then add that name to `aliases` in `backend/app/words.json` and restart the server. No re-recording needed. |
| The camera stays black for several seconds the first time | It is switching itself to a slower, safer speed. Note it for the next code review; the log says `trying 10 MHz`. |
| A tile is missing | The picture was too large or an unusual format. Run it through `tools/make_tiles.py`. |
| The camera picture is upside down or backwards | Open Talk, hold BOOT for 3 seconds, then tap **Flip picture** or **Mirror it**. |
| The screen does not turn, or turns the wrong way | Same page: **This way up**, and follow both steps. It does not turn while lying flat, or while a photo is being checked. |
| Photos are blurry, but steady and well lit | Wipe the lens and look for a clear protective film. Then try **Set focus** on the setup page. It says whether the camera has a focus motor. |
| I want the original firmware back | Waveshare keeps it, with instructions, in the [firmware folder](https://github.com/waveshareteam/ESP32-S3-Touch-LCD-3.5B/tree/main/firmware) of their repository. |

## What is where

```
flash.sh                 put the firmware on the device
firmware/main/           device code         firmware/prebuilt/    ready to flash
firmware/host_test/      tests that run on a PC, including a simulated device
backend/app/             home server         backend/tests/
tools/                   setup, tiles, clips, vision check
sdcard/                  copy what you want onto the microSD card
docs/PLAN.md             design decisions and contracts
docs/BRINGUP.md          live test results and remaining hardware checks
docs/HANDOFF_V0_2.md     what changed in version 0.2, and what to test on the device
REVIEW_PACKET.md         for the code review
```

Third-party parts: Waveshare board package (Apache 2.0), LVGL (MIT), Espressif components, Kokoro voice model (Apache 2.0), Noto Emoji pictures (Apache 2.0). The teacher, mouths and code are original.
