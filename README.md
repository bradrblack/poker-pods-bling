# Poker Pods - BLING Edition

[![A poker pod playing celebration scenes between blind levels](docs/media/demo.gif)](docs/media/demo.mp4)

*Click the preview to watch the full video with sound (1:27).*

Firmware for a "Poker Pod" running on the [Unexpected Maker BLING](https://github.com/UnexpectedMaker/bling) board (ESP32-S3 + 40x8 NeoPixel matrix). It receives poker tournament blind levels over ESP-NOW from a companion poker timer and displays them, with a classic-arcade-game celebration animation on each blind change, plus a couple of buttons to remote-control the timer.

Adapted from [bradrblack/poker-pods](https://github.com/bradrblack/poker-pods) (the original LilyGo T-Display S3 / TFT_eSPI pod) to run on the BLING's LED matrix instead of a TFT screen.

## Features

- Receives `{small, big}` blind levels over ESP-NOW from the paired timer ([bradrblack/MAX72XX-LED-Poker-Blind-Timer](https://github.com/bradrblack/MAX72XX-LED-Poker-Blind-Timer), which owns the actual blind schedule).
- Displays "small big" centered in a compact custom digit font, using K-notation (`1000` → `1K`, `2500` → `2.5K`) so most values fit on the 40px matrix without scrolling; falls back to a marquee scroll only if a value is genuinely too wide.
- Blind changes animate rather than cut: every change plays a short classic-arcade-game celebration (setting `CELEBRATE_EVERY_CHANGE` to `false` restores the odometer roll for same-digit-count changes).
- Sound through the BLING's onboard amp: a game-start announcement, a gong before each blind change, and effects for every celebration.
- Every ~10 seconds, a brightness "shimmer" sweeps once across the displayed digits so the pod doesn't look inert between changes.
- Idle (before the game starts): four breathing card suits, docked side by side.
- Paused: a breathing amber "||", flanked by the suits.
- Remote control: advance the blind level or toggle pause/unpause on the timer from the pod itself.
- OTA firmware updates over WiFi - no cable needed once it's off the bench.
- A local test-cycle mode to review animations without a live timer connection.

## Celebrations

Fifteen scenes, cycling in a fixed order. A full 100/200 → 10K/20K game has 15 blind changes, so each shows once; after the last one the rotation starts over.

1. **Pac-Man** - ported from Unexpected Maker's own BLING_WAKA example, ghost and all
2. **Robotron Family** - Mommy, Daddy (briefcase and all) and Mikey rise bottom-to-top, walking
3. **Frogger** - a car zips past, then the frog hops across the road
4. **Space Invaders** - the marching formation
5. **Q\*bert** - rises bottom-to-top
6. **Donkey Kong** - Jumpman runs along a girder with two barrels rolling after him
7. **Galaga** - the fighter shoots a bee, which bursts
8. **Robotron: Brain** - the enemy rises bottom-to-top
9. **Snake** - slithers a serpentine path, growing as it eats three pellets
10. **Joust** - the bird and knight rise bottom-to-top
11. **Plumber** - a Mario-style hero grabs two coins and stomps a walking mushroom
12. **Centipede** - crawls right-to-left, eating mushrooms in its path
13. **Robotron: Grunts** - three enemies rising and walking
14. **Pong** - a four-hit rally, then the right paddle misses
15. **Dig Dug** - tunnels through the dirt and pumps a Pooka until it pops

Sprite sources: Pac-Man comes from the BLING_WAKA example. Space Invaders, the Family, Grunts, Brain, Q\*bert and Joust (NES version) are crops of the original games' sprites, mostly via [The Spriters Resource](https://www.spriters-resource.com/); the Family and Grunts include their real 3-frame walk cycles. The other scenes use small hand-plotted tributes. See the comments above each scene's sprite data in `src/poker_pod_bling.ino` for exact sourcing.

## Sound

Connect a small speaker to the BLING's LS1 connector. There's no volume control on the pod; the level is set by `SOUND_VOLUME` in `src/poker_pod_bling.ino`.

- **Game start:** a recorded "Shuffle up and deal" plays as the first blinds arrive. A pod that joins at a later level stays quiet.
- **Before each blind change:** a gong strikes three times while the old blinds stay up, and the celebration starts 3.6 seconds after the first strike.
- **Celebrations:** each scene has its own effects, timed to the animation. They're original synthesized arcade-style sounds, not samples from the games.

Pausing or resetting the timer cuts off whatever is playing.

The clips are compiled into the firmware from `include/sounds.h`, which is generated. To change them, edit `tools/sfx_synth.py` (needs Python 3 and NumPy) or replace `tools/audio/shuffle_up_and_deal.wav` (16 kHz, 16-bit mono), then run:

```sh
python3 tools/sfx_synth.py                  # regenerate include/sounds.h
python3 tools/sfx_synth.py --preview DIR    # also write .wav files to listen to
```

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

Hold Button B (Advance) for about a second to toggle local test-cycle mode (flashes "TEST"). While it's on, WiFi/ESP-NOW keeps running in the background as normal, but real broadcasts from the timer are ignored - the pod instead steps through the 100/200 → 10K/20K blind schedule locally, so you can review the animations and sounds without a live timer. It moves to the next level 5 seconds after each animation finishes; a short press of Button B skips ahead right away. The schedule ends with two extra 10K/20K levels, which play a random scene, then starts over. Hold Button B again to leave test mode (flashes "LIVE") and resume showing the timer's real state.

## Related repos

- [bradrblack/poker-pods](https://github.com/bradrblack/poker-pods) - the original TFT-based pod this was adapted from.
- [bradrblack/MAX72XX-LED-Poker-Blind-Timer](https://github.com/bradrblack/MAX72XX-LED-Poker-Blind-Timer) - the companion timer that owns the actual blind schedule and sends it to this pod.
- [UnexpectedMaker/bling](https://github.com/UnexpectedMaker/bling) - the BLING board's own reference firmware and pinout.

See `CLAUDE.md` for a deeper architectural walkthrough, and `CHANGELOG.md` for what's changed recently.
