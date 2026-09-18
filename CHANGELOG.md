# Changelog

All notable changes to this project are documented here. Format loosely follows [Keep a Changelog](https://keepachangelog.com/); this project doesn't currently tag versions, so changes are grouped under `Unreleased` since the initial commit.

## Unreleased

### Added

- **Robotron Family celebration**: Mommy, Daddy and Mikey rise bottom-to-top through the matrix as a group, feet aligned, while the old blind text scrolls up and off and the new value fades in in place.
- **Robotron Grunts celebration**: three enemies rise the same way.
- **Real walk-cycle animation** for the Family and Grunts: each character now cycles through its actual 3-frame ROM walk cycle (legs alternate; everything above the waist is identical across frames) as it rises, instead of a single static pose.
- **Shimmer effect**: while a blind level sits statically displayed, a brightness pulse sweeps once across the digits every ~10 seconds.
- **Local test-cycle mode**: hold Button B (Advance) ~1s to toggle a mode that steps through the real 16-level blind schedule locally on each short press, without touching WiFi/ESP-NOW - lets you review animations without a live timer connection. Real broadcasts are still received in the background and resume being shown the moment test mode is turned back off.

### Changed

- Removed the **Arkanoid** celebration (a plain paddle - the weakest, least game-specific fit once there were stronger scenes to cycle through).
- **Robotron: Brain, Q\*bert, and Joust** now rise bottom-to-top like the Family/Grunts, instead of crossing left-to-right with a scrolling window into a too-tall sprite - reads better for sprites this much taller than the 8px matrix.
- All five "rise" celebrations (Family, Grunts, Brain, Q\*bert, Joust) now share one generic `stepRiseCelebration()` driver instead of five near-duplicate implementations.
- The celebration rotation is now a fixed 7 scenes (Pac-Man, Invaders, Robotron Family, Robotron/Brain, Q\*bert, Joust, Grunts) - sized so a full 100/200 → 10K/20K game, which triggers exactly 7 celebrations, shows every scene once.
- **Grunt and Family sprites** (shape and colors) are now pixel-exact crops from the actual arcade ROM sprite sheets on [The Spriters Resource](https://www.spriters-resource.com/arcade/robotron2084/), replacing an earlier hand-transcription from photos of a fan-made 3D-printed voxel model. The photo version got the overall look right but not every pixel - notably Daddy's briefcase (present in every frame of his real walk cycle) had been mistaken for background clutter and dropped entirely.
- `WIFI_DISABLED_TEST` (a temporary diagnostic flag that disables WiFi/ESP-NOW entirely) is back off - it had been left on, so the pod was ignoring the real timer and running only on a local fake blind toggle.

### Fixed

- **Matrix glitching after Button A sleep/wake**: `goToSleep()` cuts the matrix's power rail before sleeping to save current, so every wake is a genuine cold start for it - unlike every other restart path. The only delay before the first draw on wake was incidental (there for Serial enumeration, not power stabilization), which wasn't always enough settle time before the first bright confirmation flash. Added a dedicated stabilization delay plus a defensive second clear+show() on wake.
- **Shimmer effect causing visible glitching even on a plain static display**: the per-character glow window (250ms) was longer than the stagger between characters starting theirs (70ms), so multiple digits could be near-white simultaneously - the same kind of multi-pixel current draw `showConfirmation()`'s own code comment already warns causes scattered per-pixel color corruption on this matrix. Fixed by making the stagger at least as long as the glow window, so only one character is ever bright at a time regardless of string length.
