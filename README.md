# Poker Pods - BLING Edition

Firmware for a "Poker Pod" running on the [Unexpected Maker BLING](https://github.com/UnexpectedMaker/bling) board (ESP32-S3 + 40x8 NeoPixel matrix). It receives poker tournament blind levels over ESP-NOW from a companion poker timer and displays them, with odometer-roll and classic-arcade-game celebration animations on blind changes, plus a couple of buttons to remote-control the timer.

Adapted from [bradrblack/poker-pods](https://github.com/bradrblack/poker-pods) (the original LilyGo T-Display S3 / TFT_eSPI pod) to run on the BLING's LED matrix instead of a TFT screen.

## Features

- Receives `{small, big}` blind levels over ESP-NOW from the paired timer ([bradrblack/MAX72XX-LED-Poker-Blind-Timer](https://github.com/bradrblack/MAX72XX-LED-Poker-Blind-Timer), which owns the actual blind schedule).
- Displays "small big" centered in a compact custom digit font, using K-notation (`1000` → `1K`, `2500` → `2.5K`) so most values fit on the 40px matrix without scrolling; falls back to a marquee scroll only if a value is genuinely too wide.
- Blind changes animate rather than cut: same digit count rolls vertically like an odometer; a digit-count change (almost always a K-notation boundary) instead plays a short classic-arcade-game celebration.
- Every ~10 seconds, a brightness "shimmer" sweeps once across the displayed digits so the pod doesn't look inert between changes.
- Idle (before the game starts): four breathing card suits, docked side by side.
- Paused: a breathing amber "||", flanked by the suits.
- Remote control: advance the blind level or toggle pause/unpause on the timer from the pod itself.
- OTA firmware updates over WiFi - no cable needed once it's off the bench.
- A local test-cycle mode to review animations without a live timer connection.

## Celebrations

Seven scenes, cycling in a fixed order (each shows once in a typical full 100/200 → 10K/20K game, which triggers exactly 7 celebrations):

1. **Pac-Man** - ported from Unexpected Maker's own BLING_WAKA example
2. **Space Invaders**
3. **Robotron Family** - Mommy, Daddy (briefcase and all) and Mikey rise bottom-to-top, walking, cropped pixel-for-pixel from the real arcade ROM sprite sheet
4. **Robotron: Brain** enemy
5. **Q\*bert**
6. **Joust**
7. **Robotron: Grunts** - three enemies rising and walking, also a real ROM crop

Pac-Man, Invaders, the Brain, Q\*bert and Joust are exact crops from [The Spriters Resource](https://www.spriters-resource.com/arcade/robotron2084/); the Family and Grunts are too, including their real 3-frame walk cycles (legs alternate, everything above the waist is identical across frames). See the comments above each celebration's sprite data in `src/poker_pod_bling.ino` for exact sourcing.

## Hardware

- Board: [Unexpected Maker BLING](https://github.com/UnexpectedMaker/bling) (ESP32-S3, 40x8 WS2812 matrix). TinyBLING/SoloBLING have different matrix dimensions - adjust `MATRIX_WIDTH`/`MATRIX_HEIGHT` in `src/poker_pod_bling.ino` if you're on one of those.
- Buttons:
  | Button | GPIO | Short press | Long press |
  |---|---|---|---|
  | A | 11 | Sleep / wake | Hold 3s: enter OTA update mode |
  | B | 10 | Advance blind (remote command to the timer) | Hold ~1s: toggle local test-cycle mode |
  | C | 33 | Cycle small/big color pair (saved to NVS) | - |
  | D | 34 | Toggle pause/unpause (remote command to the timer) | - |

## Getting started

Requires [PlatformIO](https://platformio.org/).

1. Copy `include/secrets.h.example` to `include/secrets.h` and fill in your home WiFi credentials (only needed for OTA updates).
2. Build and flash over USB:
   ```sh
   pio run -e bling -t upload
   ```
3. (Optional) Monitor serial output:
   ```sh
   pio device monitor
   ```

Only the `bling` and `bling_ota` environments in `platformio.ini` apply to this board - the others are leftover from the original poker-pods project's other hardware targets.

### OTA updates

Once flashed once over USB, you can update wirelessly:

1. Hold Button A for 3+ seconds to put the device into OTA mode (it'll show "WIFI" then wait for a flash).
2. Run:
   ```sh
   pio run -e bling_ota -t upload
   ```

This targets `poker-bling.local` via mDNS and never touches ESP-NOW, so it can't disturb a game in progress.

### Local test-cycle mode

Hold Button B (Advance) for about a second to toggle local test-cycle mode (flashes "TEST"). While it's on, WiFi/ESP-NOW keeps running in the background as normal, but real broadcasts from the timer are ignored - each short press of Button B instead steps through the real 100/200 → 10K/20K blind schedule locally, so you can review the roll and celebration animations without a live timer. Hold Button B again to leave test mode (flashes "LIVE") and resume showing the timer's real state.

## Related repos

- [bradrblack/poker-pods](https://github.com/bradrblack/poker-pods) - the original TFT-based pod this was adapted from.
- [bradrblack/MAX72XX-LED-Poker-Blind-Timer](https://github.com/bradrblack/MAX72XX-LED-Poker-Blind-Timer) - the companion timer that owns the actual blind schedule and sends it to this pod.
- [UnexpectedMaker/bling](https://github.com/UnexpectedMaker/bling) - the BLING board's own reference firmware and pinout.

See `CLAUDE.md` for a deeper architectural walkthrough, and `CHANGELOG.md` for what's changed recently.
