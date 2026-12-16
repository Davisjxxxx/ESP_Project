# Discovery Cam hardware log · 15 December 2026

## v0.2 hardware checks · paused

**Continue from [PICKUP_V0_2.md](PICKUP_V0_2.md).** Testing stopped after the BOOT check, before the one-minute rapid-tap test. The test server and serial monitors are stopped. The image quality and shutter count checks failed. The shared I2C bus also logged timeouts. Keep the branch separate from `main`.

Five patches applied cleanly with `git am` on local branch `v0.2` at `a9a75f8`. The backend passed 52 tests with one Starlette deprecation warning. The server restarted on port 8001, passed authenticated health checks and confirmed `KEEP_PHOTOS` was active. During this test it keeps every uploaded quest JPEG in `~/Pictures/Discovery-Cam-test`. Photos, raw logs and network settings stay outside Git.

The unmodified `./flash.sh` ran without arguments. The device's previous partition table, app header and pairing matched before writing. Esptool verified NVS, bootloader, partition table and the 4,527,824-byte application. The running image reported ELF prefix `f9d28f8df` and the boot table included `prefs` at `0x810000` with size `0x6000`. The application binary SHA-256 is `443c5f1cdda6f6b3f18b91fad50adfbaedf309397717a9fdfdb928f70f13d5b1`.

| Check | Live evidence |
|---|---|
| Boot and Wi-Fi | Ready to talk at 1,299 ms. The serial monitor recorded nine disconnects from 19:39:45 to 19:42:06 local time. Linux reported USB descriptor errors `-71`. The device reported `USB_UART_CHIP_RESET` on reconnect. Cause unknown. It joined home Wi-Fi at 19:42:13, opened setup at 19:42:16, downloaded a quest and returned to Talk at 19:42:55. No reset during that setup session. |
| Display | Jason confirmed visible lines in the bright live camera image. The large colored Talk tiles are clear. The 320×240 preview shrinks print too far for a reading test. No LCD DMA timeout was logged by 19:45:35. The callback replacement warning also appeared on the earlier firmware. Streaks in the received JPEGs establish that the image already contains them before display. |
| USB and dimming | The first nine USB drops each occurred within 46 seconds of the preceding serial connection. A tenth occurred at 19:46:24, about 20 seconds after entering Camera. The device rebooted, joined Wi-Fi at 19:46:30 and downloaded a quest at 19:46:34. The idle timer waits 90 seconds without touch or motion and only sets backlight duty to 10%. Linux recorded USB removal and re-enumeration independently of that timer. |
| Camera | OV5640, XVCLK 20 MHz, 1,310,720-byte frame buffer in PSRAM. The first three attempts missed the full-size, quality 10, sub-2-second target. See the capture log below. |
| Picture direction | Jason reported a correct-looking picture with Flip and Mirror. The highlighter label in the saved photos reads in the correct direction. The log does not record individual Flip and Mirror presses. |
| This way up | USB disconnected at 19:57:53 and 19:57:57 during initial setup. At 19:58:37 the device learned `up -1, right 2`. Jason reported correct upright and upside-down views but reversed sideways views. Repeating setup with the top edge tipped the other way gave `gravity -1.01 -0.01 -0.43, axis -1` upright and `gravity -0.11 1.03 -0.25, axis 2` sideways. The log recorded `direction learned: up -1, right -2` at 20:07:09 and 20:07:15 with no save warning. |
| Four-way rotation | **Passed for visible orientation.** Jason confirmed the Talk tiles were upright sideways after recalibration and heard “Yes” when tapping the thumbs-up in both landscape orientations. Serial recorded `Talk tile taps: 11` at 20:08:50 and entry into Camera at 20:09:27. Jason confirmed the live picture and Camera controls stayed upright in all four positions. A host check of `turn.c` with the first gravity readings and their opposites confirmed the change swaps quarter turns 1 and 3, preserves 0 and 2, and requires 500 ms of stable input. Actual rotation latency was not timed. |
| Setup after idle | At 20:06:23 and 20:06:31 setup returned to Talk within 5 ms. The BOOT button can open setup with the LVGL inactivity timer already over the 120 s limit in `setup_tick()`. Touching the screen before holding BOOT worked around this. Setup stayed open from 20:06:50 to 20:07:27. |
| Talk audio after calibration | **Pass for the tiles tested.** Jason heard “Yes” from the thumbs-up and confirmed that the other pictures he selected spoke the correct words. All 18 built-in WAVs matched the expected tiles and contained non-silent PCM in the flashed image. At 19:58:02 the first counted tap coincided with two `i2s_channel_disable` errors followed by `Open codec device OK`. The first minute on Talk after setup had 59 I2C timeouts. The minute after recalibration had 38 (20:07:28–20:08:28). The counter logs taps 1, 11, 21 and so on. Rapid tapping is a separate check. |
| Set focus | Three sweeps reported `swing 253, drift 356, shake 6.8 deg/s`, `swing 332, drift 220, shake 10.2 deg/s` and `swing 469, drift 652, shake 5.0 deg/s`. Variation was 1.4%, 1.5% and 1.3% respectively, below the firmware's 10% threshold. All three results map to “No focus motor found.” This test cannot establish whether a motor is physically present. |
| Shared I2C | 30 transaction timeouts during the 19:42:16 setup session. Even before rapid tapping, Talk logged 92 timeouts from 19:42:56 to 19:43:56 and 78 in the next minute, with no recorded Talk tile presses in either interval. No timing or clock changes made. The panel uses QSPI for pixel data. The touch controller and motion sensor use I2C. There is no established link between the timeouts and the lines on screen. |
| Storage | `sdmmc_init_ocr: send_op_cond (1) returned 0x107` and `sdmmc_card_init failed (0x107)`. No mounted card. Clip and star-save tests pending. |
| Memory through 19:46:34 | Across setup, Talk, quest download and Camera, minimum free PSRAM was 4,298 KiB and internal low was 105 KiB. The largest DMA block dropped to 35 KiB during the quest download and recovered to 78 KiB on Talk. Minimum unused stack in bytes was main 2,232, audio 3,336, view 6,088, net 5,160, tiles 6,240, motion 1,364, lvgl 10,012 and cam_task 3,292. These measurements precede the photo and teacher clip test. |

### Camera capture log

These diagnostic captures were reviewed at actual size on the laptop. Lighting was uncontrolled. They are separate from the requested five daylight and five evening photos. Times are local. The JPEGs stay in the private test folder.

| Attempt | Clock | Serial result | Saved image and observations |
|---|---|---|---|
| 1 · 19:47:26 | 20 MHz | `cam: fell back to a 640x480 photo` | 22,316 bytes. Dark, vertical streaks visible across the image. About 8.82 s from the switch to full size. |
| 2 · 19:48:04 | 20 MHz | `cam: fell back to a 640x480 photo` | 6,855 bytes. Almost black, insufficient detail for focus or orientation. About 8.82 s from the switch to full size. |
| 3 · 19:49:14 | 20 MHz | `cam: photo 2560x1920, 1008 KB, quality 22, frame 4, shake 5.1 deg/s, 5963 ms` | 1,032,947 bytes. Severe vertical streaks and colored noise. No usable central detail. |
| 4 · 19:51:14 | 10 MHz | `cam: fell back to a 640x480 photo` | 6,673 bytes, about 10.66 s from the switch to full size. The live view looked good to Jason. The saved JPEG was essentially black, with 99.99% of luminance samples below 12 on a 0–255 scale. Ten `NO-EOI` warnings and compression changes to 16 and 22. |
| 5 · 19:51:47 | 10 MHz | `cam: photo 2560x1920, 484 KB, quality 22, frame 3, shake 3.3 deg/s, 2274 ms` | 496,599 bytes. Upright, recognizable scene with soft detail, color noise and vertical streaks, especially over darker areas. No missing end markers during this shot. The upload led to cartoon playback. |
| 6 · 19:53:12 | 10 MHz | `cam: fell back to a 640x480 photo` | 15,483 bytes. The highlighter is visible with legible lettering in the correct direction. The surrounding area is dark. About 9.16 s from the switch to full size. Nine `NO-EOI` warnings. |
| 7 · 19:54:14 | 10 MHz | `cam: photo 2560x1920, 491 KB, quality 22, frame 4, shake 7.1 deg/s, 3228 ms` | 503,204 bytes. Same subject as attempt 6, with different framing. Legible but soft lettering, bright glare and fine vertical lines across dark regions. |
| 8 · 19:56:29 | 10 MHz | `cam: photo 2560x1920, 868 KB, quality 28, frame 4, shake 6.4 deg/s, 7691 ms` | 889,728 bytes. First shot after restarting at quality 22. Legible label, pronounced vertical streaks and colored noise across the background. |
| 9 · 20:06:38 | 10 MHz | `cam: photo 2560x1920, 871 KB, quality 22, frame 4, shake 4.9 deg/s, 2568 ms` | 892,236 bytes. One `NO-SOI` warning. Strong glare, soft edges, vertical streaks and colored noise. |

Each of the first two attempts logged 19 `NO-EOI` warnings, two frame timeouts and quality changes to 16 then 22. USB disconnected at 19:47:42 between attempts 1 and 2. The third attempt retained quality 22 from attempt 2 and logged ten `NO-EOI` warnings. No `FB-OVF` or `EV-EOF-OVF` occurred in those three attempts. The first and third uploads reached the cartoon lesson. A microSD teacher clip remains untested.

### 10 MHz comparison

The handoff recommends a 10 MHz trial after missing JPEG end markers. A separate build of `a9a75f8` set `CLOCK_FAST` to `10000000` and guarded fallback with `clock != CLOCK_SAFE` to avoid restarting the camera repeatedly at the same speed. Compression, settling frames and motion polling stayed unchanged. A clean SDK configuration used the v0.2 buffer size of 1,310,720 bytes. The older workspace's ignored `sdkconfig` still specifies 131,072 bytes.

The build used ESP-IDF 5.5.4, the same dependency lock and AXS15231B 1.0.0. The unmodified `./flash.sh` ran without arguments in an isolated copy with the supplied v0.2 bootloader and partition table. All four writes verified. The test application SHA-256 is `f6f836e0b66183a4a2c7dcb8e682fc6b861abfb9f9c21414f0cb9346cab765e4`. Serial confirmed ELF prefix `981592d34`, `XVCLK: 10000000 Hz`, ready at 1,296 ms, Wi-Fi and quest download. I2C timeouts continued. The repository's supplied binaries and source remain at 20 MHz.

Through attempt 5 and the following quest download, the 10 MHz image showed a 105 KiB internal low, minimum 4,305 KiB free PSRAM and a minimum reported largest DMA block of 78 KiB. The smallest unused stack was 1,436 bytes on the motion task. The 20 MHz image reached 1,656 bytes on audio, 5,560 bytes on view and 2,108 bytes on cam_task during capture and playback.

The firmware's `SETTLE_FRAMES` applies only to successful full-size frames. After full-size failure, `small_photo()` discards one frame of any size, which can still be a previous full-size frame. It can therefore upload the first VGA image after a size change. This is one possible explanation for a dark fallback after a good live preview.

USB disconnected at 19:52:47 just before attempt 6. Through attempt 7, each first shot after boot (1, 2, 4, 6) failed at JPEG settings 10 and 16 before falling back to VGA. The firmware increased the setting to 22 on the second timeout and retained it until restart. All three successful full-resolution captures (3, 5, 7) started at 22. The pattern suggests a compression or data-size problem. No explicit buffer overflow appeared.

The vertical streaks recur at similar column positions across different scenes. For each full-size JPEG, the median across rows of the brightness change between adjacent columns gave a column profile. Pearson correlations were 0.83 for shots 3 and 5, 0.45 for shots 3 and 7, and 0.39 for shots 5 and 7. Shifting one profile by a single pixel dropped the absolute correlations below 0.08. This is evidence of a repeating image pattern. Its physical cause remains unknown.

### First shot after restart with compression 22

At 19:55 the next isolated build changed only the initial `s_quality` from 10 to 22 relative to the 10 MHz diagnostic. Exposure timing stayed unchanged to isolate the effect of compression. The full `./flash.sh` procedure verified all four writes. Serial confirmed ELF prefix `4905c5b75`, 10 MHz, ready at 1,296 ms, Wi-Fi and a quest download. Test application SHA-256 is `2767e1e8fa4f9e2eaeb6cb4fe1632115fc79f063ca017d58ecfecc9432799d17`. This is the current test image. Flashing the unmodified checkout would restore the original 20 MHz image.

**Partial result.** Attempt 8 logged four `NO-EOI` warnings and a frame timeout at 22. The automatic retry at 28 delivered a full-size image and the cartoon lesson played. Starting at 22 did not eliminate the first-shot failure at that setting. Across eight diagnostic attempts, four files reached 2560×1920 and none met the 2 s target. Camera quality, USB stability and shared I2C remain unresolved. The serial monitor recorded 12 USB disconnects outside the planned flashing windows through this attempt.

After two more USB disconnects the next capture (9) succeeded at 22. Five of nine diagnostic shots reached full resolution, none in under 2 s. Through 20:07:27, the monitor recorded 14 unplanned USB drops. Minimum free PSRAM was 4,298 KiB, internal low 105 KiB and minimum reported largest DMA block 35 KiB. Minimum unused stack in bytes across these sessions was main 2,232, audio 1,656, view 5,560, net 5,156, tiles 6,240, motion 1,364, lvgl 10,004 and cam_task 2,100. No microSD clip has played.

### BOOT shutter check and Snap-to-Show

This check uses the 10 MHz diagnostic firmware with the quest closed. Each short BOOT press should produce a single still. The photo stays on the device. Count captures and transitions to `SNAP_TO_SHOW_OFFLINE` separately from the nine quest uploads above. The serial log cannot distinguish a physical button press from the on-screen shutter.

At 20:10:41 the first shot logged `cam: photo 2560x1920, 789 KB, quality 22, frame 4, shake 4.3 deg/s, 3185 ms`. The camera entered Snap-to-Show once. Free PSRAM reached 3,962 KiB, free internal RAM 149 KiB, internal low 86 KiB and largest DMA block 78 KiB. Minimum unused stack in bytes on the running image was main 2,288, audio 1,680, view 5,808, net 5,156, tiles 6,244, motion 1,372, lvgl 10,004 and cam_task 2,100. The 20 KiB internal and 1,000 KiB PSRAM thresholds held for this shot. The microSD teacher clip test is outstanding.

**Image quality failed on the device.** Jason saw the lines return on the still with “I want this!” and “Back”. Back restored a clear live picture of the same scene at 20:11:24. Jason confirmed a second deliberate BOOT press made it grainy again. The second shot logged `cam: photo 2560x1920, 688 KB, quality 22, frame 4, shake 5.4 deg/s, 3187 ms`. Each of these two captures logged one `NO-SOI` warning. Neither produced a quest upload.

The bundled OV5640 driver enables pixel binning at 640×480 and disables it at 2560×1920. The change of sensor mode, compression and display scaling between preview and still makes a direct comparison difficult. The difference is repeatable. Its cause is still open. A useful follow-up would be to compare the same stationary subject in good light at both sizes and at 1024×768, which also uses binning. A lower resolution comparison would be a diagnostic and would not fulfill the 5 MP target.

### End of session

**BOOT check failed.** Jason reported 20 physical presses and grain and lines on every resulting still. From 20:09:27 through 20:15:22, serial recorded 18 full-size mode switches, 18 completed images, 18 entries into Snap-to-Show, 18 returns to the live view, zero uploads and zero USB drops. There were no extra photos in any single visit to the viewfinder. The two missing captures cannot be assigned to particular presses. The firmware checks for a change to the button counter and only starts capture during a live, idle viewfinder. There is no per-press trace.

All 18 stills reached 2560×1920 at JPEG setting 22. Sizes were 665–789 KB. Capture times ranged from 3,153 to 5,161 ms, with a median of 3,187 ms. Frame 4 was selected 13 times, frame 5 twice and frame 6 three times. None met the 2 s goal. There were 15 `NO-SOI` warnings, no `NO-EOI` or `FB-OVF` warnings and no VGA fallback. These photos were displayed locally. The nine quest uploads remain the only files for laptop review.

**Memory through shutdown.** During the BOOT check free PSRAM dipped to 3,604 KiB and returned to 3,962 KiB in all 18 samples taken after the still appeared. Internal low was 86 KiB and largest DMA block 78 KiB. Across all v0.2 test images the smallest reported largest DMA block was 35 KiB. The smallest unused stack counts in bytes were main 2,232, audio 1,656, view 5,560, net 5,156, tiles 6,240, motion 1,364, lvgl 10,004 and cam_task 2,100. These clear the memory thresholds for the observed states. A teacher clip from microSD remains untested.

The combined serial log through shutdown contained 2,000 `I2C transaction timeout detected` lines and 14 unplanned USB disconnects. These counts span several builds and restarts. No one-minute rapid-tap result was collected. The last locator check-in was three seconds old immediately before stopping the server.

## Earlier hardware session · before v0.2

**Partial hardware verification.** Both flashes were verified by esptool. The home server, camera Wi-Fi, quest download and sound locator have live evidence. The combined load test and evening-photo evaluation remain open.

## Use the camera

Open **Find Discovery Cam** on the laptop desktop. **Play sound** requests three rising notes every two seconds for up to 30 seconds. **Stop sound** works from the laptop or camera. BOOT also silences an active alert. Leave the camera powered, connected to home Wi-Fi and within range of the home server. The locator is independent of USB. It does not provide a geographic location.

The server runs on TCP 8001. Docker still owns 8000. UFW allows 8001 on the Wi-Fi interface from the home subnet only. The laptop and flash script read `DISCOVERY_CAM_PORT` from `backend/.env`. Run `tools/my_address.sh --url` to see the current address. The existing device key protects every locator request. Only the laptop loopback interface accepts parent controls. The device checks for commands using the existing HTTP client, normally every four seconds while idle. Busy quests can delay a check. Home-network HTTP and the device NVS are unencrypted. Keep the key, firmware backup and Wi-Fi details private.

## Source and recovery

- The initial hardware tests used an unpacked copy of `discovery-cam/` before the first Git commit.
- ESP-IDF v5.5.4 at `735507283d5b2f9fb363a1901172dbd9e847945d`, with 27 submodules at their pinned commits. For this laptop use `. ~/esp/discovery-cam-export.sh` to activate Python 3.12, Ninja and the IDF export script.
- Waveshare `3698bcafe6f6b331e45cd8a0d9d350ccc4e4f749`. The Component Registry resolved 19 dependencies including IDF, JPEG 1.0.2, AXS15231B 1.0.0 and LVGL 9.6.0~1. The clean build reported nine missing-field initializer warnings in the pinned AXS15231B header.
- The first source flash used `./flash.sh --build` with an unavailable test network, followed by `./flash.sh --wifi` for the home network. The locator update wrote the application at 0x10000 only. Bootloader, partition table and NVS were preserved on that update.
- Final `firmware/prebuilt/discovery_cam.bin` matches `firmware/build/discovery_cam.bin`, 4,478,288 bytes, SHA-256 `5e089a60e45ad5fa1f45062c414f30cd032f004c18dfc89c520197dd08dca098`. The device reported the matching ELF prefix `0a0a94441`.
- The test laptop keeps the original 16 MiB factory flash, its checksum, earlier binaries and raw logs in a private directory under `~/.local/state/discovery-cam/`. Keep device backups and serial logs out of Git.

## Physical observations

| Check | Evidence |
|---|---|
| USB and memory | ESP32-S3 rev 0.2, 16 MiB flash and 8 MiB PSRAM. PSRAM test OK. Several USB disconnects and Linux descriptor errors `-71` interrupted capture. The same device reappeared on ACM1 and later ACM0. Cause unresolved. |
| Boot and NVS | Without a usable Wi-Fi network, `ready to talk at 1232 ms`. Final boot logged `ready to talk at 1239 ms`, then `on home Wi-Fi` and `quest cup: ready, 699 KB`. No `settings: ESP_ERR_NVS_...` warning in captured boots. RF calibration ran after NVS was written. |
| Touch and sound | Touch registered. Camera and Talk state transitions occurred. The audio driver logged two `i2s_channel_disable` errors when reopening at 24 kHz, followed by `Open codec device OK`. No I2C errors observed in captured intervals. One minute of rapid taps, corner response, swipe behavior and sound quality still need confirmation. |
| Camera | OV5640, VGA JPEG, 131072-byte buffer, `XVCLK: 20000000 Hz`. A decoded frame reached upload and the server accepted its JPEG. No `trying 10 MHz`, `FB-OVF`, `EV-EOF-OVF` or `NO-EOI` in physical logs. Clock and JPEG quality unchanged. Upright and unmirrored display and both shutters need confirmation. |
| Storage | SD initialization returned 0x107. The built-in book loaded three pages in 27 ms on the final boot. No mounted card, clip frame count, SD throughput or video sync result. |
| Locator | At 16:54:29 the device logged `locator: starting`, then `chime played` twice and `stopped` at 16:54:33. The laptop received playback confirmation at 2.04 s and a stop confirmation about 2.02 s after the stop request. These are software acknowledgements. Audibility needs a listener. |
| Vision | One pre-fix device upload timed out at 12 s and entered practice. Ollama logged a reload when changing runner options. Server warm-up, evaluator warm-up and inference now use the same 2048-token context. A synthetic 640×480 JPEG returned structured output in 1328 ms with no reload. A new physical upload and labeled evening photos are still needed. |

### RAM and stacks from serial

Memory values are KiB. Stack columns are bytes never used. A dash means that task was absent from that observation. The original task lookup used uppercase LVGL. The pinned driver uses lowercase `lvgl`, now included in the updated firmware.

| Image and sample | Free internal | Lowest ever | Largest DMA block | main | audio | view | net | tiles | lvgl | cam_task |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Review 2, entering upload | 156 | 111 | 84 | 2424 | 1688 | 7116 | 5720 | 6196 | — | 3280 |
| Review 2, upload to teacher | 156 | 111 | 84 | 2424 | 1688 | 7116 | 5688 | 6196 | — | 3280 |
| Locator build, after quest download | 155 | 155 | 84 | 2368 | 3328 | 7428 | 5592 | 6244 | 10100 | 3288 |

These samples clear the 20 KiB internal and 500-byte stack thresholds. The clip task was not running. Repeat on the final image with a quest upload, a matching microSD teacher clip, then **×** on a quest and a shutter press for Snap-to-Show. Record the smallest values, test Wi-Fi loss and return, film sync at 240 fps, and measure battery runtime separately.

## Automated checks and remaining inputs

- Backend tests passed, 44 of 44. The Starlette test client emitted a deprecation warning. On the running server, locator status returned 401 without a key, 200 locally with the key and 403 via the LAN address with the key.
- ASan and UBSan host checks passed for core, messy card and whole-device scenarios with normal operation, speaker failure and simulated slow camera. Locator simulations exercised repeat, touch mute, duplicate suppression, expiry, BOOT and return to Talk. One rerun reused a full simulated card and failed the photo-space assertion. Regenerating the standard fixture restored the intended test.
- The separate ThreadSanitizer run hit two startup memory mapping failures. The unchanged normal-flow retry completed all four success markers with no TSan report in `thread-device.log`. Its outer command returned 1 despite those markers, so the overall TSan result is partial. The two fault modes were run with ASan and UBSan only.
- The last recorded kernel USB interruption was at 16:47:56 local time. At 16:58 the serial monitor was still attached to ACM0 and the locator had checked in two seconds earlier. The desktop application was running. The server, monitor and finder were left open for testing. They are session processes and are not configured to launch at login.
- All 20 packs and 100 WAV files were checked for presence, length and format. Speech remains segmented pending SLP review of actual audio, pauses and hand cues.
- The 20 empty object folders under `~/Pictures/Discovery-Cam-evening` are ready for five labeled lowercase `.jpg` or `.jpeg` files each. After hardware checks, run `backend/.venv/bin/python tools/eval_vision.py ~/Pictures/Discovery-Cam-evening qwen3-vl:4b-instruct`. Review chair, door and window background matches before editing aliases. The server does not retain quest uploads.
