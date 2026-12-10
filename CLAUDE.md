# Capsule Radar Knob — CLAUDE.md

Context for Claude Code. **`README.md` is the source of truth**: if this file and the README
disagree, the README wins (and this file should be fixed). When a detail matters, confirm it
in the code rather than trusting either document.

## What this is
A live ADS-B aircraft radar for the **Waveshare ESP32-S3-Knob-Touch-LCD-1.8**: a 1.8" round
360x360 touchscreen with a rotary knob and haptics. It pulls nearby aircraft from free online
feeds over WiFi and plots them on a radar scope centred on the user.

It is a **fork of [Capsule Radar](https://github.com/socquique/capsule-radar)** by Quique
Tortosa (@socquique), taken at upstream commit `ecf2110` (FW 1.6.0). Most of the core is his
(feed client, scope, themes, web config, WiFi portal, sweep compositor, idle clock). This fork
adapts it to the knob board and adds to it. It is **deliberately specific to the knob board**,
not a general port.

- Licence: MIT, copyright Quique Tortosa; keep `LICENSE` intact. Exception:
  `src/boards/st77916_knob_init.h` holds **Waveshare's** panel init values and is not covered
  by the MIT licence.
- Firmware identity: `FW_NAME` "Capsule Radar Knob", `FW_VERSION` in `src/boards/board_knob_18.h`.
- Never push to, or open PRs against, socquique's repo. Upstream fixes are ported by hand.

## Hardware (pins: `src/boards/board_knob_18.h`)
- MCU: ESP32-S3R8, 8 MB OPI PSRAM, 16 MB flash.
- **A second MCU (ESP32-U4WDH) sits behind the same USB-C port.** Plug orientation selects the
  chip (and usually the COM port). **Only ever flash the ESP32-S3.**
- Display: ST77916-family, QSPI, 360x360 round (visible area is the inscribed circle; corners
  are not visible). Driven by Arduino_GFX `Arduino_ST77916` in `src/display.cpp`. Backlight is
  LEDC PWM on GPIO 47 (the panel has no brightness command).
- Touch: CST816D at I2C 0x15 (SDA 11, SCL 12), polled. Driver `src/touch_cst816d.cpp`.
- Knob: two-line *bidirectional-switch* encoder (not quadrature) on GPIO 8 (A, clockwise +1) and
  GPIO 7 (B), sampled every 3 ms. Driver `src/knob.cpp`.
- Haptics: DRV2605L at I2C 0x5A, one click per knob step (`HAPTIC_TICK_EFFECT`). Drive voltage
  is left at chip defaults on purpose: the motor rating is unknown. Driver `src/haptic.cpp`.
- Battery: ADC on GPIO 1 behind a /2 divider, shown only when USB is not connected.
- Not fitted / not used: PMIC, IMU, RTC (probe fails, NTP fallback), GPS, audio DAC, TF slot,
  push button. `BOARD_HAS_PMIC 0`, `BOARD_HAS_AUDIO 0`.

## UI (see README "Using the device")
Four pages, swiped left/right: **Radar, List, Settings, Weather**. Always boots on Radar
(`BOOT_VIEW`). The knob steps the radar selection clockwise by screen position (aircraft and
airports, with a "none" stop), scrolls the list wheel one row per click, and cycles weather
modes. Idle (60 s default) switches to the analog clock. The config web page is at
`http://capsuleradar.local/`.

## Build / flash (Windows + Docker — never call `pio` directly)
Builds run **inside Docker**; flashing runs **on Windows** via esptool in `.venv`. This exists
because the owner's managed laptop blocks PlatformIO's compiler, `pip.exe` and similar.

```
.\build.cmd [env]                  # compile in Docker; must end in "BUILD OK"
.\merge.cmd [env]                  # bootloader + partitions + app -> merged.bin at 0x0
.\deploy.cmd [--keep-wifi] [env]   # flash; refuses non-knob or stale images
.\full_deploy.cmd [--keep-wifi]    # all of the above, stops at first failure
```
- Shared settings (COM `PORT`, env names, Docker image/volumes) live in `settings.cmd`.
- Default env `esp32-s3-knob-18` (radar firmware, `-DBOARD_KNOB18`, compiled `-O2`).
  `esp32-s3-knob-18-bringup` builds the standalone hardware test in `bringup/main.cpp`.
- A full `deploy.cmd` erases WiFi and settings; `--keep-wifi` writes only the app at `0x10000`.
  After a browser OTA update, a full deploy is needed before `--keep-wifi` works again.
- Regression check for shared code: `.\build.cmd esp32-s3-amoled-175` and
  `.\build.cmd esp32-s3-amoled-143` must still compile. They are not tested on hardware.
  `esp32-s3-lcd-21` (slow) and `native` (SDL simulator) are inherited and not maintained here.
- Serial log: `.venv\Scripts\python.exe -m serial.tools.miniterm --dtr 0 --rts 0 COM4 115200`.
- **Flashing writes to the user's physical device: ask before running `deploy.cmd` or
  `full_deploy.cmd`.** Building is fine.

## Code map
```
src/main.cpp              tasks, WiFi/portal, NTP, web config page, OTA, knob loop
src/config.h              shared tunables; picks the board header from -DBOARD_*
src/boards/board_knob_18.h  pins, panel, and every knob-specific behaviour macro
src/display.cpp           ST77916 + LVGL, sweep compositor, pre-rendered page slide
src/radar_view.*          scope: aircraft, airports, selection, themes, sweep glow
src/ui.*                  the four pages, info cards, list wheel, Settings controls
src/knob.* haptic.*       encoder decoder, DRV2605L
src/airports*.* posix_tz.h  airport markers/details, local time per time zone
src/adsb_client.* adsb_pacing.h  feed fetch/parse (inherited)
src/route* photo* weather* wx_radar* cloud_image* coastline*  optional features
bringup/                  hardware test firmware + gen_init.py (panel init table generator)
tools/                    gen_airports.py, gen_coastline.py (generated tables are committed)
scripts/                  docker_build.sh, docker_merge.sh (run inside the container)
include/lv_conf.h         LVGL v8 config
```
`docs/` holds the **original project's notes, written for the AMOLED boards**: useful for
architecture and the data source, but its hardware details do not apply here.
`.github/workflows/` and `web/flash/` are inherited and unused for the knob.
`tests/` are upstream host-side tests, not re-run by this fork.

## Architecture
- Core 0: `adsb_task` — WiFi keepalive, fetch + parse the feed every `POLL_INTERVAL_MS`, write
  the shared aircraft vector under `g_ac_mutex`.
- Core 1 / Arduino `loop()`: LVGL tick and render, knob handling, OTA. Reads the aircraft list
  under the mutex.
- Feeds, tried in order with per-provider pacing: airplanes.live → adsb.fi → adsb.lol. Free and
  non-commercial: keep requests polite (≥1 s apart) and the User-Agent honest.

## Conventions & guardrails
- C++17, Arduino framework, LVGL 8.4, Arduino_GFX 1.6.4. Versions are pinned; bump deliberately.
- Keep the render path non-blocking: no network or `delay()` in the LVGL loop.
- Touch the shared aircraft vector only under `xSemaphoreTake(g_ac_mutex, ...)`.
- **Knob-specific behaviour goes in `board_knob_18.h` as a feature macro** (e.g. `LIST_WHEEL`,
  `SWEEP_GLOW`, `SETTINGS_PAGE`) and the shared code checks that macro. Don't hardcode knob
  layouts in shared code; the AMOLED envs must keep compiling. To change a shared default for
  this board, `#undef` and redefine it in the board header (see `IDLE_DIM_MS`).
- No magic numbers in render code; tunables live in the board header or `config.h`.
- Never define a bare `LIST_H` (it is FreeRTOS's include guard); that is why list macros use `AC_`.
- **Never invent GPIO pins or drivers.** They come from Waveshare's demo, the schematic, or a
  measurement on the board.
- Never commit firmware images (`*.bin`, including the factory backup) or
  `bringup/st77916_knob_init.h` (the bring-up's own generated copy; both are git-ignored).
- `context.txt` (git-ignored, local only) holds the owner's porting notes, local paths and device
  details. Read it for history if useful, but parts are out of date, and its contents must never
  be copied into committed files.
- Commits in this repo use the GitHub no-reply address already set in the repo's git config.
