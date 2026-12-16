# Discovery Cam v0.2 · resume hardware testing

Paused 15 December 2026 after the BOOT shutter test. **Next check is one minute of rapid taps on Talk.** Walk Jason through one check at a time. Use pictures and audio cues. The small preview makes text hard to read. Do not merge into `main`.

## Resume without flashing

1. Use `~/ESP_Project` on branch `v0.2`. Leave the old Downloads copy alone. The five patch commits ending at `a9a75f8` are already applied. Check the branch and working tree before making changes.
2. Connect the same Waveshare ESP32-S3-Touch-LCD-3.5B-C by USB-C data cable. The v0.2 partition table and preferences are already on the unit. Check the device path with `ls -l /dev/serial/by-id/`. It was `/dev/ttyACM0` during testing.
3. The test server and serial monitor were stopped. In a terminal, start the server with the existing local configuration. Port 8001 matches the board. Ollama must be running. The ignored `backend/.env` still enables `KEEP_PHOTOS` for local evaluation, so quest uploads will be saved on restart. Turn that setting off after evaluation and restart the server before everyday use.

   ```bash
   cd ~/ESP_Project/discovery-cam
   git status --short --branch
   tools/run_server.sh
   ```

4. In another terminal check that the locator reports a recent check-in. Open a single serial monitor with the device's current USB port. Keep logs private. The serial connection may need reopening if the board disconnects.

   ```bash
   cd ~/ESP_Project/discovery-cam
   backend/.venv/bin/python tools/find_camera.py status
   backend/.venv/bin/python -m serial.tools.miniterm /dev/ttyACM0 115200 --dtr 0 --rts 0
   ```

5. On Talk, observe an idle minute, then ask Jason to tap different pictures quickly for one minute. Time the interval and compare counts of `I2C transaction timeout detected`, resets and missed touches. The firmware prints the tap counter for taps 1, 11, 21 and so on. It does not log every tap or the word spoken. Report the memory numbers before changing anything. If timeouts persist, compare a longer motion polling interval than the current 25 ms in an isolated build, as suggested in the [CLI handoff](HANDOFF_V0_2.md#for-the-cli-agent).

## Preserve the test configuration

The board last ran a diagnostic app with ELF prefix `4905c5b75`, 10 MHz, initial JPEG setting 22 and two settling frames. The supplied source and prebuilt app still use 20 MHz and setting 10. **Running plain `./flash.sh` from this checkout would replace the diagnostic app.** The full v0.2 flash with no options has already installed the new memory layout. Keep ESP-IDF 5.5.4 and AXS15231B 1.0.0 pinned. Never use 16 MHz.

The [optional diagnostic patch](diagnostics/10mhz-q22.patch) exactly reproduces the tested `viewfinder.c` from the supplied source. For a future rebuild, run `git apply discovery-cam/docs/diagnostics/10mhz-q22.patch` from the Git root in a fresh, separate worktree. Verify `CONFIG_CAMERA_JPEG_MODE_FRAME_SIZE=1310720` before building. The old ignored workspace `firmware/sdkconfig` had 131072. The firmware hashes, photo findings and memory measurements are in the [hardware log](BRINGUP.md).

On the test laptop, private serial and build evidence is under `~/.local/state/discovery-cam/v0.2-*/`. The nine uploaded diagnostic JPEGs are under `~/Pictures/Discovery-Cam-test/`. Keep these, Wi-Fi settings, NVS, keys, local configuration and home images out of Git.

## What is known

| Check | Result and follow-up |
|---|---|
| Talk and rotation | Selected tiles spoke the right words. The thumbs-up says “Yes” on both sides. Recalibration to `up -1, right -2` fixed reversed sideways rotation. Camera picture and controls stayed upright all four ways. If setup immediately closes after idle, touch a Talk tile before holding BOOT for three seconds. |
| BOOT | Jason completed 20 presses. The log shows 18 starts and 18 stills. No extra captures or USB losses during this run. Before asking for a repeat, instrument the physical press count, current screen, busy state and accepted captures separately. |
| Image quality | All 18 offline stills were grainy with lines. Back restored a clear preview. All 18 were full size but took 3.15–5.16 seconds. Earlier quest JPEGs also show the lines. The focus test detected no motor. Compare a well-lit stationary scene in preview and still modes. |
| Stability and memory | 14 USB drops across the earlier runs were distinct from display dimming. I2C timeouts also occurred when idle. Free PSRAM reached 3,604 KiB, internal low 86 KiB, smallest reported largest DMA block 35 KiB and minimum unused stack 1,364 bytes on motion. |
| Still open | No microSD mounted (`0x107`). Verify star save, Talk tile, teacher clip and combined memory load when a card is available. Collect five daylight and five evening quest photos separately from the diagnostic shots. Review at actual size, then evaluate labeled evening photos with `tools/eval_vision.py` after hardware verification. Check chair, door and window confusion before changing aliases. |

Record new results in [BRINGUP.md](BRINGUP.md). The [original checklist](HANDOFF_V0_2.md#for-the-cli-agent) gives the acceptance criteria.
