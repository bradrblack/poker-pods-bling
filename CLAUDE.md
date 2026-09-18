# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

Firmware for a "Poker Pod" running on the Unexpected Maker BLING board (ESP32-S3 + 40x8 NeoPixel matrix). It receives poker tournament blind levels over ESP-NOW from a separate poker timer device and displays them ("small big", e.g. "100 200" or "1K 2K"), with odometer-roll and classic-arcade-game celebration animations on blind changes. It can also send remote-control commands (advance blind, pause/unpause) back to that timer.

Companion repos (not in this checkout):
- `bradrblack/poker-pods` — the original TFT_eSPI-based pod this was adapted from; the ESP-NOW `msg`/`cmdMsg` structs must stay wire-compatible with it.
- `bradrblack/MAX72XX-LED-Poker-Blind-Timer` — the actual poker timer. **It owns the real blind schedule** (`blinds[]`, currently 100/200 → 10K/20K in 16 steps) — this repo does not define it and just displays whatever `{small, big}` ints arrive over ESP-NOW.
- `UnexpectedMaker/bling` — board reference/pinout; consult this for other BLING variants (TinyBLING/SoloBLING have different matrix dimensions).

Everything lives in one file: `src/poker_pod_bling.ino` (~2400 lines). Its top-of-file header comment is the authoritative behavior spec — read it before making changes; keep it in sync with any behavior you change.

## Build / upload / monitor

Only two PlatformIO environments in `platformio.ini` are relevant to this board — `bling` and `bling_ota`. (The file also has `esp12e`, `lolin_s2_mini`, `s3`, `esp32`, `firebeetle32` environments left over from the original poker-pods project's other hardware targets; ignore them here.)

```sh
pio run -e bling                    # compile only
pio run -e bling -t upload           # build + flash over USB
pio device monitor                   # serial monitor (115200 baud)
```

**OTA flashing** (no USB cable): hold Button A on the device for 3+ seconds to enter `runOtaMode()` (shows "WIFI" then waits for a flash), then:

```sh
pio run -e bling_ota -t upload
```

This targets `poker-bling.local` via mDNS. OTA mode is a deliberately separate code path from normal boot — it never initializes ESP-NOW, so a real game in progress can't have its radio channel disturbed by joining a home WiFi network for the flash.

OTA requires `include/secrets.h` (gitignored) with `OTA_WIFI_SSID`/`OTA_WIFI_PASSWORD` — copy `include/secrets.h.example` to create it.

There is no test suite — this is single-file embedded firmware with no unit tests; verification is build success plus on-device/visual behavior checks (and OTA makes fast iterate-and-look loops practical without a bench cable).

## Architecture

### Display state machine

`DisplayState` (`STATE_IDLE`, `STATE_BLIND_ROLL`, `STATE_CELEBRATION`, `STATE_DRAG_IN`, `STATE_DISPLAY`, `STATE_PAUSED`) drives everything from `loop()`, all non-blocking (`millis()`-based, no `delay()` in the animation paths). `processBlindMessage()` is the entry point that decides which state a new blind value transitions into:

- Same digit count on both small and big as what's currently shown → `STATE_BLIND_ROLL`: each side rolls vertically like an odometer, only the digits that actually changed animate (see `rollUseCelebration`/`startBlindRoll()`).
- Digit count changed on either side (almost always a K-notation boundary, e.g. `500`→`1K`) → `STATE_CELEBRATION`: a short classic-arcade-game scene plays instead, since there's no sensible digit-for-digit roll mapping.
- First real value ever (leaving `STATE_IDLE`) → suits scroll off, then the value drags in from the right.

### Celebrations

`CelebrationId` cycles through a **fixed** (not random) sequence in `startCelebration()` — intentionally left this way for review; the comment there notes the intended follow-up of switching to `random()`. The current 7-scene rotation (Pac-Man, Invaders, Robotron Family, Robotron/Brain, Q\*bert, Joust, Grunts) was sized to match the real timer's schedule: a full 100/200→10K/20K game triggers exactly 7 celebrations, so each scene shows once per game.

Two animation styles:
- **Horizontal crossing** (Pac-Man, Invaders, Centipede, Dig Dug): sprite(s) drift left-to-right, then `drawDraggedText()`/`beginDragIn()` slides the new value in from the same direction.
- **Vertical rise** (Robotron Family, Grunts, Robotron/Brain, Q\*bert, Joust): driven by the shared `stepRiseCelebration()` helper — old text scrolls up and off, a `RisingSprite` group rises bottom-to-top through the matrix (feet-aligned across different-height members), then the new text fades in in place via `scaleColor565()`. Used for anything taller than the 8px matrix height, since cropping them down reads poorly.

Sprite provenance matters if you're adding more: Pac-Man/Invaders/Brain/Q\*bert/Joust are pixel-perfect crops from spriters-resource.com; Asteroids/the ghost/the dot are hand-plotted (no clean ROM reference existed); the Robotron Family and Grunts sprites are transcribed pixel-by-pixel from photos of fan-made 3D-printed voxel models (not ROM crops, not spriters-resource) — each is documented at its definition.

### ESP-NOW message flow

`OnDataRecv()` runs on the WiFi/ESP-NOW task and is deliberately minimal (just a `memcpy` into `pendingMessage` + a `newMessagePending` flag under `dataMux`) because Strings and most display state aren't safe to touch off the main task. `loop()` drains that flag and calls `processBlindMessage()` (main task) to do all real work. Outbound remote-control uses a separate, much smaller `cmdMsg{uint8_t cmd}` struct broadcast via `sendCmd()` (`CMD_ADVANCE_BLIND`, `CMD_START_PAUSE`) — receive/send structs are asymmetric by design.

### Buttons

- **A** (RTC-capable GPIO, required for deep-sleep wake): short press = sleep/wake; hold 3s = enter OTA mode.
- **B**: short press = advance blind (remote command to the timer); **hold ~1s = toggle local test-cycle mode** (`onAdvanceButtonLongPress()`) — steps through the real 16-level blind schedule locally without touching WiFi/ESP-NOW, for reviewing animations without a live timer. Long-press was chosen over double-tap specifically so normal single-click Advance responsiveness during a real game isn't delayed by OneButton's double-click disambiguation window (see the comment at `Button_Advance`'s setup).
- **C**: cycle small/big color pair, persisted to NVS via `Preferences`.
- **D**: toggle pause/unpause (remote command to the timer).

Separately, `#define WIFI_DISABLED_TEST` near the top of the file (currently `0`) is a compile-time diagnostic: when `1`, WiFi/ESP-NOW never initializes at all and Button B instead drives a small local fake-blind toggle — useful for isolating whether the radio is causing LED flicker. This is distinct from (and predates) the runtime long-press test mode above.

### Digit font

Blind values and the pause symbol use a compact custom font ported from the timer's own MAX72XX digit table (`FontGlyph`/`fontGlyphFor()` — digits, `.`, `K`, `|` only), not the default Adafruit GFX font, because GFX's fixed-width glyphs are too wide to fit most values statically on the 40px matrix. Confirmation flashes ("NEXT", "PAUSE"/"START", "TEST"/"LIVE") use the default GFX font instead since they need full alphabet coverage the digit font doesn't have.

### Hardware constraints

- `MATRIX_WIDTH`/`MATRIX_HEIGHT` (40x8) are for the standard/long BLING; change them for TinyBLING/SoloBLING variants.
- `MAX_BRIGHTNESS` is deliberately capped low (~6% of 255) — raising it significantly risks both eye safety and per-pixel color corruption on this WS2812 matrix under sustained full-white draws (see `showConfirmation()`'s comment on why it avoids pure white).
- Sleep/wake must stay on an RTC-capable GPIO (ESP32-S3: GPIO0–21 only) — this is why sleep/wake is on Button A rather than C/D.
