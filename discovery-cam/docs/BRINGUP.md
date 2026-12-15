# Discovery Cam hardware log · 15 December 2026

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
