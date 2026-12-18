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

`DisplayState` (`STATE_IDLE`, `STATE_BLIND_ROLL`, `STATE_CELEBRATION`, `STATE_DRAG_IN`, `STATE_DISPLAY`, `STATE_PAUSED`, `STATE_ALERT`) drives everything from `loop()`, all non-blocking (`millis()`-based, no `delay()` in the animation paths). `processBlindMessage()` is the entry point that decides which state a new blind value transitions into:

- Every real change is announced first: `STATE_ALERT` (`beginBlindAlert()`) keeps the old value up while a three-strike gong plays, and the scene starts `ALERT_LEAD_MS` (3.6 s, defined by `tools/sfx_synth.py` in `sounds.h`) later. A change during the alert just retargets it; a pause cancels it (`cancelBlindAlert()` un-sees the change, so the resume announces it again). The first level of a game (leaving idle) has no alert.
- Any real change of value → `STATE_CELEBRATION`: an arcade scene plays (`CELEBRATE_EVERY_CHANGE = true`). Setting it to `false` restores the older split, where same-width changes do the odometer roll (`STATE_BLIND_ROLL`, only changed digits animate) and only digit-count changes (e.g. `500`→`1K`) celebrate.
- A change that lands mid-transition first snaps the running one to its target via `finishCurrentTransition()`, then animates from there; a pause landing mid-scene does the same, and a change made while paused animates on resume. No change ever cuts in unanimated.
- First real value ever (leaving `STATE_IDLE`) → suits scroll off, then the value drags in from the right.

### Celebrations

`CelebrationId` cycles through a **fixed** (not random) sequence in `startCelebration()` — intentionally left this way for review; the comment there notes the intended follow-up of switching to `random()`. The 15-scene rotation (Pac-Man, Robotron Family, Frogger, Invaders, Q\*bert, Donkey Kong, Galaga, Robotron/Brain, Snake, Joust, Plumber, Centipede, Grunts, Pong, Dig Dug) matches the 15 changes in the real timer's 100/200→10K/20K schedule, so each scene plays exactly once per game. It's ordered so no two vertical-rise scenes are back to back. Asteroids still has code but was reviewed and dropped from the rotation.

Two animation styles:
- **Horizontal crossing** (Pac-Man, Invaders, Dig Dug, Frogger, Galaga, Donkey Kong, Plumber, Snake, Pong, and Centipede, which runs right-to-left): sprite(s) drift across, then `drawDraggedText()`/`beginDragIn()` slides the new value in from the same direction. Newer scenes use the `drawFollowingText()` + `finishCelebration()` helpers to have the text follow the scene at its own speed.
- **Vertical rise** (Robotron Family, Grunts, Robotron/Brain, Q\*bert, Joust): driven by the shared `stepRiseCelebration()` helper — old text scrolls up and off, a `RisingSprite` group rises bottom-to-top through the matrix (feet-aligned across different-height members), then the new text fades in in place via `scaleColor565()`. Used for anything taller than the 8px matrix height, since cropping them down reads poorly.

Sprite provenance matters if you're adding more: Pac-Man/Invaders/Brain/Q\*bert/Joust are pixel-perfect crops from spriters-resource.com; Asteroids/the ghost/the dot are hand-plotted (no clean ROM reference existed); the Frogger, Galaga, Donkey Kong, Plumber, Dig Dug/Pooka, Centipede + mushrooms, Snake and Pong sprites are small original hand-plotted tributes (not crops); the Robotron Family and Grunts sprites are transcribed pixel-by-pixel from photos of fan-made 3D-printed voxel models (not ROM crops, not spriters-resource) — each is documented at its definition.

### ESP-NOW message flow

`OnDataRecv()` runs on the WiFi/ESP-NOW task and is deliberately minimal (just a `memcpy` into `pendingMessage` + a `newMessagePending` flag under `dataMux`) because Strings and most display state aren't safe to touch off the main task. `loop()` drains that flag and calls `processBlindMessage()` (main task) to do all real work. Outbound remote-control uses a separate, much smaller `cmdMsg{uint8_t cmd}` struct broadcast via `sendCmd()` (`CMD_ADVANCE_BLIND`, `CMD_START_PAUSE`) — receive/send structs are asymmetric by design.

The receive `msg` is `{int small; int big; bool paused; bool reset; uint8_t reserved[2]; uint32_t level;}` (16 bytes). `level` is the timer's level number; it's only trusted when the sender sends all 16 bytes (`OnDataRecv()` sets `LEVEL_UNKNOWN` otherwise), since older timers send 12 bytes whose last two are undefined padding. A level change with unchanged amounts plays a random scene; with `LEVEL_UNKNOWN` those advances are indistinguishable from the timer's 5-second resend.

### Buttons

- **A** (RTC-capable GPIO, required for deep-sleep wake): short press = sleep/wake; hold 3s = enter OTA mode.
- **B**: short press = advance blind (remote command to the timer); **hold ~1s = toggle local test-cycle mode** (`onAdvanceButtonLongPress()`) — steps through the real 16-level blind schedule, plus two repeated 10K/20K levels (to show the random same-amount scenes), locally without touching WiFi/ESP-NOW, for reviewing animations without a live timer. It auto-advances (`TEST_AUTO_ADVANCE_MS`, 5 s after each level's animation finishes; `stepTestAutoAdvance()`), and a short press of B skips ahead immediately and restarts the countdown. Long-press was chosen over double-tap specifically so normal single-click Advance responsiveness during a real game isn't delayed by OneButton's double-click disambiguation window (see the comment at `Button_Advance`'s setup).
- **C**: cycle small/big color pair, persisted to NVS via `Preferences`.
- **D**: toggle pause/unpause (remote command to the timer).

Separately, `#define WIFI_DISABLED_TEST` near the top of the file (currently `0`) is a compile-time diagnostic: when `1`, WiFi/ESP-NOW never initializes at all and Button B instead drives a small local fake-blind toggle — useful for isolating whether the radio is causing LED flicker. This is distinct from (and predates) the runtime long-press test mode above.

### Sound

Scene sound effects play through the BLING's onboard MAX98357A I2S amp (pins from UM's example: LRC 1, BCLK 2, DOUT 3, amp enable 4) at a fixed `SOUND_VOLUME`. The clips are 16 kHz 16-bit mono arrays in `include/sounds.h`, **generated** by `tools/sfx_synth.py` (edit the script and rerun it; `--preview DIR` also writes a .wav per scene to listen to). The sound effects are original synthesized chip-style sounds, not samples or transcriptions of any game's audio; keep it that way. The one recording is the user-supplied "Shuffle up and deal" announcement (`tools/audio/shuffle_up_and_deal.wav`, 16 kHz mono), played from `processBlindMessage()` when a game's first level arrives (`level` 0, or 100/200 from a timer that doesn't send `level`), so a pod joining mid-game stays quiet. `audioTask()` (core 0) mixes up to 4 clips; the main loop only calls `playSound()`/`stopAllSounds()`. Sounds are fired by animation events (the maze plays WA/ka halves per dot eaten via `stepCelebrationPacman()`), or as one clip timed to the whole scene from `startCelebrationSound()`. `finishCurrentTransition()` cuts sound with the scene. Every scene except the maze has one clip whose events (shots, hops, the pop...) are placed at times the generator computes from the scene's animation constants (`snake_timing()`/`pong_timing()` replicate the firmware's path/ball logic), so **if you change a scene's timing, update its function in `sfx_synth.py` and regenerate**.

### Digit font

Blind values and the pause symbol use a compact custom font ported from the timer's own MAX72XX digit table (`FontGlyph`/`fontGlyphFor()` — digits, `.`, `K`, `|` only), not the default Adafruit GFX font, because GFX's fixed-width glyphs are too wide to fit most values statically on the 40px matrix. Confirmation flashes ("NEXT", "PAUSE"/"START", "TEST"/"LIVE") use the default GFX font instead since they need full alphabet coverage the digit font doesn't have.

### Hardware constraints

- `MATRIX_WIDTH`/`MATRIX_HEIGHT` (40x8) are for the standard/long BLING; change them for TinyBLING/SoloBLING variants.
- `MAX_BRIGHTNESS` is deliberately capped low (12, ~5% of 255) — raising it significantly risks both eye safety and per-pixel color corruption on this WS2812 matrix under sustained full-white draws (see `showConfirmation()`'s comment on why it avoids pure white).
- Sleep/wake must stay on an RTC-capable GPIO (ESP32-S3: GPIO0–21 only) — this is why sleep/wake is on Button A rather than C/D.
