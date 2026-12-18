/* Poker Pods - BLING Edition
 * Adapted from bradrblack/poker-pods (LilyGo T-Display S3 / TFT_eSPI version)
 * to run on the Unexpected Maker BLING board (ESP32-S3 + 40x8 NeoPixel matrix)
 * https://github.com/bradrblack/poker-pods
 * https://github.com/UnexpectedMaker/bling
 *
 * - Receives blind levels over ESP-NOW protocol (same {small, big} struct as
 *   the original poker-pod, so your existing transmitter needs no changes)
 * - Displays "small big" statically, centered, small and big each in their
 *   own complementary color (see Button C below), using K-notation (100
 *   stays "100", 1000 -> "1K", 2500 -> "2.5K") so most values fit in a
 *   single still frame, e.g. "100 200" or "1K 2K". Rendered with a compact
 *   custom digit font (see DIGIT FONT below) rather than the default GFX
 *   font, so values that would otherwise be too wide to fit statically
 *   usually do. Only falls back to a marquee scroll if a formatted string
 *   is still too wide - nothing is ever clipped. Every blind change
 *   plays a short classic-video-game scene (see STATE_CELEBRATION and
 *   startCelebration() below - 15 scenes in a fixed rotation, one per
 *   change in a full 15-change game), after which the new value slides
 *   or fades in rather than just cutting in. That includes a change that
 *   lands mid-scene (the running scene snaps to its own value, then the
 *   next one plays) and a change made while paused (it plays on resume).
 *   With CELEBRATE_EVERY_CHANGE set to false, same-width changes instead
 *   roll vertically like an odometer, and only digit-count changes (e.g.
 *   500->1K, where there's no digit-for-digit mapping) play a scene.
 * - Button [A] (GPIO 11): short press = sleep / wake (mirrors the original
 *   "Top" button). Puts the board into deep sleep and wakes on next press.
 *   Button A is used rather than C because only GPIO0-21 are RTC GPIOs on the
 *   ESP32-S3, and the deep-sleep wake pin has to be one of them.
 * - Button [C] (GPIO 33): short press = cycle small/big to the next
 *   complementary color pair & save to NVS (mirrors the original "Bottom"
 *   button, which cycled background color and wrote to EEPROM) - small and
 *   big always change together, each to a color that reads clearly
 *   distinct from the other.
 * - Button [B] (GPIO 10) and Button [D] (GPIO 34): remote control of the
 *   main poker clock, each broadcasting a small cmdMsg{uint8_t cmd} over
 *   ESP-NOW - B advances to the next blind level (CMD_ADVANCE_BLIND), D
 *   toggles pause/unpause (CMD_START_PAUSE). Split across two buttons
 *   (rather than single/double-click on one) so there's no double-tap
 *   timing to get right. Each flashes "NEXT" or "PAUSE"/"START" on the
 *   matrix as local confirmation, fading in and out. Requires the timer to
 *   be running a matching ESP-NOW receive handler.
 * - Idle state (boot, and any time before the game has genuinely started):
 *   the four suits sit docked side by side (standard 4-color-deck colors -
 *   spades would be black, which can't be lit, so white stands in), each
 *   breathing up/down in brightness on its own independent phase, so they
 *   pulse out of sync with each other rather than all together. A `paused`
 *   message received before any non-paused message ever has (i.e. before
 *   the game has started - the timer's own `paused` defaults to true at
 *   boot) is treated as still-idle, not as a real pause, so this animation
 *   - not the pause icon - is what shows while everyone's waiting for the
 *   timer to be started. Once the game has genuinely started, the suits
 *   scroll off screen one at a time (each in a randomly-chosen up or down
 *   direction) and don't come back - no suit animation plays again on
 *   later blind changes.
 * - Paused state (only once the game has actually started - see above): a
 *   persistent, slowly breathing amber "||" centered on the matrix,
 *   flanked by all four suits - dim and static, not animating, so the
 *   pause symbol is the only thing moving. Shown for as long as the timer
 *   reports paused - it does not go away on its own. Depends on a `paused`
 *   field in the ESP-NOW message (see the msg struct below) that the main
 *   poker clock does not send yet - until that transmitter-side change is
 *   made, this pod always treats incoming data as "running".
 * - Reset: a `reset` field in the same message (also not sent by the timer
 *   yet) tells this pod the timer itself was just reset/restarted - e.g.
 *   via its own long-press gesture - so it should forget the game was ever
 *   started and go back to the idle entrance animation, rather than
 *   showing a stale blind value or treating the timer's post-restart
 *   `paused` as a real pause.
 * - Level number: an optional `level` field in the same message (not sent by
 *   the timer yet) lets the pod animate level advances that keep the same
 *   amounts - past the end of the timer's schedule, where it stays at
 *   10K/20K. Those play a random scene (never the one just played) instead
 *   of the next in the fixed order. Without `level`, such an advance can't be
 *   told apart from the timer's 5-second resend, so nothing plays.
 *
 * DIGIT FONT:
 * The blind display and pause symbol use a small custom font (digits, '.',
 * 'K', '|', ported from /tmp/fonts.h - the numeric7Seg table the timer's own
 * MAX72XX display uses) instead of the default GFX font, because the
 * default font's fixed 6px-per-character advance is too wide to fit most
 * blind values statically on this 40px matrix. See FontGlyph / fontGlyphFor
 * below. Confirmation flashes ("PAUSE"/"START"/"NEXT") still use the
 * default GFX font since they need full alphabet coverage this font doesn't
 * have.
 *
 * SOUND:
 * Scenes play original synthesized arcade-style sound effects through the
 * BLING's onboard I2S amp and a speaker on its LS1 connector, at a fixed
 * volume (SOUND_VOLUME). The clips live in include/sounds.h, generated by
 * tools/sfx_synth.py, and are started by the animation itself so they stay
 * in sync: the maze scene plays the next half of its chomp each time a dot
 * is eaten, and plays a short run as the chaser leaves; every other scene
 * plays one clip timed to its animation (shots, hits, hops, the pop etc.
 * land on their frames - the generator works the times out from the same
 * constants, so regenerate if a scene's timing changes). Before every blind
 * change (not the first level of a game), the old value stays up while a
 * low gong strikes three times, then the scene starts ALERT_LEAD_MS (3.6 s)
 * later - to turn heads before it plays. A scene cut short by a
 * new change or a pause cuts its sound too. The first level of a game plays
 * a recorded "Shuffle up and deal" announcement over the suits' exit; a pod
 * that joins at a later level stays quiet.
 *
 * NOTE ON BOARD VARIANTS:
 * The standard/long BLING ships a 40x8 matrix (used below). If you're on a
 * TinyBLING or SoloBLING, change MATRIX_WIDTH / MATRIX_HEIGHT to match your
 * panel (check the pinout card for your board in the bling repo).
 *
 * Libraries required (Library Manager):
 *   Adafruit GFX Library
 *   Adafruit NeoMatrix
 *   Adafruit NeoPixel
 *   OneButton
 * Build with: pio run -e bling -t upload
 */

#include <Adafruit_GFX.h>
#include <Adafruit_NeoMatrix.h>
#include <Adafruit_NeoPixel.h>
#include <Preferences.h>
#include <OneButton.h>
#include <math.h>
#include "esp_now.h"
#include "esp_wifi.h"
#include "WiFi.h"
#include <driver/adc.h>   // direct ADC2 reads - see readBatteryVoltage()
#include <esp_adc_cal.h>
#include <driver/i2s.h>   // onboard MAX98357A speaker amp - see the audio section
#include "sounds.h"       // generated by tools/sfx_synth.py
#include <ESPmDNS.h>
#include <ArduinoOTA.h>
#include "secrets.h" // OTA_WIFI_SSID / OTA_WIFI_PASSWORD - gitignored, see secrets.h.example

// ---- BLING hardware pins (from UnexpectedMaker/bling reference firmware) ----
#define LED_PIN           18   // NeoPixel data pin for the RGB matrix
#define MATRIX_POWER_PIN   6   // Must be driven HIGH to power the matrix

// Onboard 1S LiPo voltage sense: BLING divides VBAT down through a fixed
// 442K/160K resistor divider (per the BLING schematic's "SENSE" block)
// before it reaches this ADC pin, so the raw pin reading has to be scaled
// back up by (442+160)/160 to recover the true battery voltage.
#define VBAT_SENSE_PIN    17
// USB/5V sense: reads HIGH while USB power is present (the board has no
// dedicated charger-status pin, so "USB present" is the best "charging" signal).
#define USB_SENSE_PIN     16
const float VBAT_DIVIDER_RATIO = (442.0f + 160.0f) / 160.0f;
// Per-board calibration: set to (multimeter volts / voltage shown on the pod)
// measured at the battery terminals. 1.0 = uncalibrated.
const float VBAT_CAL_SCALE = 1.0f;

// Onboard MAX98357A I2S amplifier (speaker on the LS1 connector) - pins
// from Unexpected Maker's own BLING audio example. AMP_SD_PIN HIGH turns
// the amp on.
#define AMP_LRC_PIN        1
#define AMP_BCLK_PIN       2
#define AMP_DOUT_PIN       3
#define AMP_SD_PIN         4
// Fixed playback volume, 0.0-1.0 of full scale. The amp is strapped for
// 15dB gain and runs off the same 3.3V regulator as the ESP32, so start
// low: if a pod resets or glitches when a sound plays, lower this.
const float SOUND_VOLUME = 0.75f;

#define BUT_A             11
#define BUT_B             10
#define BUT_C             33
#define BUT_D             34

// Button roles.
// Sleep/wake MUST live on an RTC-capable GPIO: on the ESP32-S3 only GPIO0-GPIO21
// are RTC GPIOs, so esp_sleep_enable_ext0_wakeup() cannot wake on BUT_C (33) or
// BUT_D (34) - the board would sleep with no wake source and need a reset.
// BUT_A (11) is RTC-capable, so it takes the "Top" (sleep/wake) role.
#define SLEEP_BUTTON      BUT_A   // mirrors the original "Top" button
#define COLOR_BUTTON      BUT_C   // mirrors the original "Bottom" button
#define ADVANCE_BUTTON    BUT_B   // remote: advance to the next blind level
#define PAUSE_BUTTON      BUT_D   // remote: toggle pause/unpause

// Command sent from this pod to the timer (and any other listening pods),
// broadcast over ESP-NOW so no specific peer MAC needs to be known. Separate
// from - and much smaller than - the {small,big,paused} struct the timer
// sends us, so its receive handler can tell the two apart by length alone.
typedef struct cmdMsg
{
  uint8_t cmd;
} cmdMsg;
#define CMD_START_PAUSE   1   // toggle pause/unpause
#define CMD_ADVANCE_BLIND 2   // advance to the next blind level

uint8_t broadcastMac[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// ---- Matrix geometry (change if using TinyBLING / SoloBLING) ----
#define MATRIX_WIDTH      40
#define MATRIX_HEIGHT      8
#define MAX_BRIGHTNESS     12   // ~5% of 255 - don't raise this much, keep the BLING (and your eyes) safe

// TEMPORARY DIAGNOSTIC FLAG - set to 0 to restore normal operation.
// When 1: WiFi/ESP-NOW is never initialized, and the Advance button (B)
// feeds a fake alternating blind level directly into processBlindMessage()
// instead of sending a command to the timer - so every press reliably
// replays the Pac-Man celebration with the radio fully off, letting you
// repeatedly compare the flicker with WiFi definitely out of the picture.
#define WIFI_DISABLED_TEST 0

// activeLow = false, pullupActive = false: BLING buttons are active HIGH and have
// external pulldowns, so an internal pullup would read as permanently pressed.
OneButton Button_Sleep(SLEEP_BUTTON, false, false);
OneButton Button_Color(COLOR_BUTTON, false, false);
OneButton Button_Advance(ADVANCE_BUTTON, false, false);
OneButton Button_Pause(PAUSE_BUTTON, false, false);

Preferences prefs;

Adafruit_NeoMatrix matrix = Adafruit_NeoMatrix(MATRIX_WIDTH, MATRIX_HEIGHT, LED_PIN,
                              NEO_MATRIX_TOP + NEO_MATRIX_LEFT +
                              NEO_MATRIX_ROWS + NEO_MATRIX_PROGRESSIVE,
                              NEO_GRB + NEO_KHZ800);

// Small/big blind color pairs, cycled together with Button C (replaces the
// original's background-color list, since here the background stays
// black). Each pair is a rough color-wheel complement so small and big
// always read as clearly distinct from each other.
const int numColors = 7;
uint16_t smallColors[numColors];
uint16_t bigColors[numColors];
int currentColor = 0;

// ---- ESP-NOW payload ----
// small/big match the original poker-pod struct so an unmodified transmitter
// still works. `paused` and `reset` are new and optional: OnDataRecv() below
// only copies as many bytes as the sender actually transmitted (via `len`),
// defaulting both to false first, so an older sender missing one or both
// fields is read safely and this pod simply never enters the paused/reset
// handling until the main clock is updated to send them.
//
// `level` (also optional) is the timer's level number, which goes up on
// every advance, including advances past the end of its schedule where
// the amounts stay the same (10K/20K, 10K/20K, ...). Without it those
// advances look exactly like the timer's 5-second resend of an unchanged
// value, so nothing animates. `reserved` is explicit padding that pins
// `level` at byte 12: the 12-byte struct older timers send ends in two
// padding bytes of undefined content, and putting `level` there would let
// that garbage read as level changes. A sender is taken to provide `level`
// only if it sends the whole 16-byte struct (see OnDataRecv()).
const uint32_t LEVEL_UNKNOWN = 0xFFFFFFFF;
typedef struct msg
{
  int small;
  int big;
  bool paused;
  bool reset; // true for one message when the timer itself was just reset/restarted
  uint8_t reserved[2];
  uint32_t level; // LEVEL_UNKNOWN if the sender doesn't provide it
} msg;

msg blindData = {0, 0, false, false, {0, 0}, LEVEL_UNKNOWN};

// True once a non-paused blind message has ever been received - a `paused`
// message before this point (the timer's own `paused` defaults to true at
// boot, before its button is first pressed) is treated as still-idle, not
// as a real pause. Cleared by a `reset` message so the idle animation and
// this "hasn't started yet" grace period both come back after a restart.
bool gameStarted = false;

// Last small/big values actually shown - lets processBlindMessage() tell a
// genuine blind-level change apart from the timer just re-broadcasting the
// same values (it resends unconditionally every 5 seconds), so the roll
// animation and redraw only ever happen when something really changed.
int lastDisplayedSmall = -1;
int lastDisplayedBig = -1;
uint32_t lastDisplayedLevel = LEVEL_UNKNOWN;

// Set by processBlindMessage() for a level advance that keeps the same
// amounts (see msg.level): startCelebration() then picks a random scene
// instead of the next one in the fixed order.
bool pickRandomCelebration = false;

// OnDataRecv() runs on the WiFi/ESP-NOW task, a different FreeRTOS task from
// loop() - it must not touch String objects or other non-trivial shared
// state directly, since a read in loop() could race a concurrent write and
// see a torn/partial value (a plausible cause of stray-colored pixels).
// Instead it only stashes a raw copy here (guarded by a spinlock) and sets a
// flag; all the actual String work happens in processBlindMessage(), called
// from loop() - a single task, so no race.
portMUX_TYPE dataMux = portMUX_INITIALIZER_UNLOCKED;
volatile bool newMessagePending = false;
msg pendingMessage = {0, 0, false, false, {0, 0}, LEVEL_UNKNOWN};

unsigned long lastScrollStep = 0;
const uint8_t SCROLL_INTERVAL_MS = 60;

// ---- Shimmer: while a blind level sits statically displayed, every
// SHIMMER_INTERVAL_MS a brightness pulse sweeps left to right across the
// small+big digits in succession (each one glints toward white and back),
// just to say the display's still alive rather than sitting completely
// inert between blind changes. Restarted (see setDisplayText() below)
// whenever the text actually changes, so a sweep never overlaps the
// roll/celebration/drag-in that a real change already plays.
unsigned long lastShimmerStart = 0;
const unsigned long SHIMMER_INTERVAL_MS = 10000;
const uint16_t SHIMMER_CHAR_MS = 250;    // one character's own glow-up-and-back
// Gap before the next character starts - deliberately >= SHIMMER_CHAR_MS so
// at most one character is ever mid-glow at a time. At the old 70ms stagger,
// a whole word's worth of characters had overlapping glow windows and could
// be several-chars-bright simultaneously, which is exactly the kind of
// multi-pixel near-white current draw showConfirmation()'s own comment
// already warns causes scattered per-pixel color corruption on this
// matrix - this showed up as glitching even on a plain static "numbers
// showing" display once SHIMMER_PEAK below was raised. Capping it to one
// bright character at a time keeps the peak brightness fix without
// reintroducing that.
const uint16_t SHIMMER_STAGGER_MS = 260;
// How far toward white each glint reaches (0..1). Some palette colors (e.g.
// bigColors[3]'s cyan, 0,255,255) pack into RGB565 with 2 of 3 channels
// already at their max value, leaving only one channel any room to move - a
// low peak left those effectively invisible, so this needs to be high enough
// that even a single-channel nudge reads as a clear flash rather than a
// rounding error. Safe now that SHIMMER_STAGGER_MS above guarantees only one
// character reaches it at once.
const float SHIMMER_PEAK = 0.9f;

// ---- Card suit bitmaps (8x8, 1 bit per pixel, MSB first) ----
const uint8_t PROGMEM heartBmp[]   = {0x66, 0xFF, 0xFF, 0xFF, 0x7E, 0x3C, 0x18, 0x00};
const uint8_t PROGMEM diamondBmp[] = {0x18, 0x3C, 0x7E, 0xFF, 0xFF, 0x7E, 0x3C, 0x18};
const uint8_t PROGMEM spadeBmp[]   = {0x18, 0x3C, 0x7E, 0xFF, 0xFF, 0x3C, 0x18, 0x3C};
const uint8_t PROGMEM clubBmp[]    = {0x24, 0x7E, 0xFF, 0x7E, 0x3C, 0x18, 0x18, 0x3C};

const uint8_t *const suitBitmaps[4] = {heartBmp, diamondBmp, spadeBmp, clubBmp};
// Base (full-brightness) colors, stored as raw components rather than a
// packed 16-bit color, so the idle animation can scale each suit's actual
// brightness independently (matrix.setBrightness() is a single global knob
// shared by the whole strip, so it can't do this on its own).
uint8_t suitR[4], suitG[4], suitB[4]; // set in setup()

// ---- Compact digit font, ported from /tmp/fonts.h (the numeric7Seg table
// the timer's own MAX72XX display uses) - much narrower per character than
// the default GFX font, so blind values fit statically far more often.
// Each glyph is a list of column bytes; bit 0 of a column is the top row.
struct FontGlyph { uint8_t width; const uint8_t *cols; };

const uint8_t glyph0Cols[]    = {127, 65, 65, 65, 127};
const uint8_t glyph1Cols[]    = {0, 127, 0};
const uint8_t glyph2Cols[]    = {121, 73, 73, 73, 79};
const uint8_t glyph3Cols[]    = {73, 73, 73, 73, 127};
const uint8_t glyph4Cols[]    = {15, 8, 8, 8, 127};
const uint8_t glyph5Cols[]    = {79, 73, 73, 73, 121};
const uint8_t glyph6Cols[]    = {127, 73, 73, 73, 121};
const uint8_t glyph7Cols[]    = {1, 1, 1, 1, 127};
const uint8_t glyph8Cols[]    = {127, 73, 73, 73, 127};
const uint8_t glyph9Cols[]    = {79, 73, 73, 73, 127};
const uint8_t glyphDotCols[]  = {64};
// K has no blank leading column (the timer's table has one): with it,
// two-digit-K values like "20K 40K" came to 42px and fell back to the
// marquee; without it every value up to "99K 99K" fits the 40px matrix.
const uint8_t glyphKCols[]    = {127, 127, 28, 54, 99, 65};
const uint8_t glyphPipeCols[] = {127};

const FontGlyph digitGlyphs[10] = {
  {5, glyph0Cols}, {3, glyph1Cols}, {5, glyph2Cols}, {5, glyph3Cols}, {5, glyph4Cols},
  {5, glyph5Cols}, {5, glyph6Cols}, {5, glyph7Cols}, {5, glyph8Cols}, {5, glyph9Cols},
};
const FontGlyph dotGlyph   = {1, glyphDotCols};
const FontGlyph kGlyph     = {6, glyphKCols};
const FontGlyph pipeGlyph  = {1, glyphPipeCols};
const FontGlyph spaceGlyph = {1, nullptr}; // a gap - nothing to draw

const FontGlyph *fontGlyphFor(char c)
{
  if (c >= '0' && c <= '9') return &digitGlyphs[c - '0'];
  if (c == '.') return &dotGlyph;
  if (c == 'K') return &kGlyph;
  if (c == '|') return &pipeGlyph;
  return &spaceGlyph; // space, or anything else this font doesn't have
}

// Width of a string in this font, including a 1px gap after every character.
int16_t fontStringWidth(const String &s)
{
  int16_t w = 0;
  for (uint16_t i = 0; i < s.length(); i++)
    w += fontGlyphFor(s[i])->width + 1;
  return w;
}

// yOffset shifts every row down (or, negative, up) from its normal position -
// used by the odometer roll animation to slide a glyph vertically. Rows that
// land outside the matrix are simply skipped (matrix.drawPixel() also
// bounds-checks, but skipping here avoids the call entirely).
void drawFontCharAt(int16_t x, int16_t yOffset, char c, uint16_t color)
{
  const FontGlyph *g = fontGlyphFor(c);
  if (!g->cols)
    return; // space - just a gap
  for (uint8_t col = 0; col < g->width; col++)
  {
    uint8_t bits = g->cols[col];
    for (uint8_t row = 0; row < 7; row++)
    {
      if (!(bits & (1 << row)))
        continue;
      int16_t y = row + yOffset;
      if (y >= 0 && y < MATRIX_HEIGHT)
        matrix.drawPixel(x + col, y, color);
    }
  }
}

void drawFontStringAt(int16_t x, int16_t yOffset, const String &s, uint16_t color)
{
  int16_t cx = x;
  for (uint16_t i = 0; i < s.length(); i++)
  {
    drawFontCharAt(cx, yOffset, s[i], color);
    cx += fontGlyphFor(s[i])->width + 1;
  }
}

void drawFontChar(int16_t x, char c, uint16_t color) { drawFontCharAt(x, 0, c, color); }
void drawFontString(int16_t x, const String &s, uint16_t color) { drawFontStringAt(x, 0, s, color); }

// ---- Display state machine (driven from loop(), all non-blocking) ----
// STATE_IDLE:      before the game has started - suits slide in & breathe.
// STATE_BLIND_ROLL: odometer-style roll from the old blind text to the new.
// STATE_DISPLAY:    "small big" text, static+centered or marquee (see setDisplayText).
// STATE_PAUSED:     breathing "||" + dimmed suits, shown while paused.
// STATE_ALERT:      a blind change is coming - the old value stays up while
//                   the gong alert plays, then the change animates.
enum DisplayState { STATE_IDLE, STATE_BLIND_ROLL, STATE_CELEBRATION, STATE_DRAG_IN, STATE_DISPLAY, STATE_PAUSED, STATE_ALERT };
DisplayState displayState = STATE_IDLE;
// Blind-change alert state - see beginBlindAlert().
String alertSmall, alertBig;
bool alertRandom = false;
unsigned long alertStart = 0;
int alertPrevSmall = -1, alertPrevBig = -1;
uint32_t alertPrevLevel = LEVEL_UNKNOWN;

unsigned long lastIdleFrame = 0;
const uint16_t IDLE_FRAME_MS = 30;          // animation frame rate
const int16_t suitFinalX[4] = {1, 11, 21, 31}; // docked slot for each suit

// Docked, each suit breathes on its own phase (spread evenly across the
// shared breathe period) so they pulse out of sync with each other.
const uint16_t IDLE_SUIT_HOLD_MS = 2200;    // one full breathe cycle
const unsigned long suitPhaseOffsetMs[4] = {0, 550, 1100, 1650};
const float IDLE_MIN_FACTOR = 0.15f;        // dimmest point of the breathe (0..1)

// Once the first blind level arrives, the suits scroll off screen one at a
// time (each in a randomly-chosen up or down direction, decided once per
// suit right when this begins) rather than just cutting away - once all
// four are gone, beginDragIn() takes over to bring the blind text in.
bool idleExiting = false;
unsigned long idleExitStart = 0;
unsigned long lastIdleExitFrame = 0;
const uint16_t IDLE_EXIT_PER_SUIT_MS = 250; // time for one suit to scroll off
bool idleExitDirUp[4];

unsigned long lastPauseFrame = 0;
const uint16_t PAUSE_BREATHE_PERIOD_MS = 1400;
unsigned long pauseAnimStart = 0; // reset every time STATE_PAUSED is entered, so the
                                   // breathe always starts at its dimmest point - matching
                                   // where the "PAUSE" confirmation's fade-out left off,
                                   // instead of jumping into an arbitrary mid-cycle brightness
const float PAUSE_MIN_FACTOR = 0.15f;       // dimmest point of the pause symbol's breathe
uint8_t pauseR, pauseG, pauseB;             // raw amber components - set in setup()

// Paused-screen layout: "||" centered (breathing), flanked by two suits on
// each side (heart, diamond - pause - spade, club) - dim and static, no
// animation, so the breathing pause symbol stays the only moving element.
const int16_t pausedSuitX[4] = {0, 9, 22, 31};
const float PAUSED_SUIT_FACTOR = 0.2f;

// ---------------------------------------------------------------------------
// Forward declarations - the .ino auto-prototype pass does not reach these
// because OnDataRecv() below is wrapped in a preprocessor conditional.
String formatNumber(int value);
int16_t blindLayoutWidth(const String &smallStr, const String &bigStr);
void setDisplayText(const String &smallStr, const String &bigStr);
void startBlindRoll(const String &newSmall, const String &newBig);
void startCelebration();
void beginDragIn(bool fromLeft = false);
void beginIdleExit();
void finishCurrentTransition();
bool drawFollowingText(unsigned long elapsed, unsigned long textStartMs, uint16_t msPerPx);
void finishCelebration();
void drawSprite565(int16_t x, int16_t y, const uint16_t *frame, uint8_t w, uint8_t h);
void processBlindMessage(const msg &m);
void runOtaMode();

// stepRiseCelebration() takes a RisingSprite* - the .ino auto-prototype pass
// generates its prototype up here, before RisingSprite's own definition
// further down, so the type needs to already be known (a forward
// declaration is enough for a pointer parameter) or that generated
// prototype fails to compile.
struct RisingSprite;
void stepRiseCelebration(unsigned long elapsed, const RisingSprite *members, uint8_t count, int16_t groupX, uint8_t gap,
                          uint16_t textExitMs, uint16_t riseMs, uint16_t textFadeMs);
extern String rollFinalSmall, rollFinalBig; // set below; used by processBlindMessage() above them

// Arduino-ESP32 3.x changed the ESP-NOW receive callback signature, so support both.
// Deliberately minimal - see the dataMux comment above for why. Just a raw
// struct copy and a flag; all real handling happens in processBlindMessage(),
// called from loop().
#if ESP_ARDUINO_VERSION_MAJOR >= 3
void OnDataRecv(const esp_now_recv_info_t *info, const uint8_t *incomingData, int len)
#else
void OnDataRecv(const uint8_t *mac, const uint8_t *incomingData, int len)
#endif
{
  // Every pod broadcasts its 1-byte cmdMsg (pause / advance) to everyone,
  // so other pods hear it too. Without this check a pause press on one pod
  // made the others show "1 0" (cmd 1 read as small=1, big=0). Even the
  // oldest timer message carries both ints, so anything shorter is not a
  // blind update.
  if (len < (int)(2 * sizeof(int)))
    return;

  msg incoming = {0, 0, false, false, {0, 0}, LEVEL_UNKNOWN};

  // Copy only as many bytes as were actually sent. A transmitter still on an
  // older, shorter struct sends fewer bytes than sizeof(incoming) now that
  // `paused`/`reset` have been added; copying sizeof(incoming) regardless
  // would read past the end of incomingData.
  size_t copyLen = sizeof(incoming);
  if (len >= 0 && (size_t)len < copyLen)
    copyLen = (size_t)len;
  memcpy(&incoming, incomingData, copyLen);
  if (copyLen < sizeof(incoming))
    incoming.level = LEVEL_UNKNOWN; // an older sender: no level number (see msg)

  portENTER_CRITICAL(&dataMux);
  pendingMessage = incoming;
  newMessagePending = true;
  portEXIT_CRITICAL(&dataMux);
}

// Runs entirely on the main loop() task - safe to touch Strings and the rest
// of the display state here. See the dataMux comment above.
void processBlindMessage(const msg &m)
{
  blindData = m;

  Serial.print("Small Blind: ");
  Serial.println(blindData.small);
  Serial.print("Big Blind: ");
  Serial.println(blindData.big);
  Serial.print("Paused: ");
  Serial.println(blindData.paused);
  Serial.print("Reset: ");
  Serial.println(blindData.reset);

  if (blindData.reset)
  {
    // The timer itself was just reset/restarted - forget the game ever
    // started and go back to the idle suits.
    Serial.println("Timer reset - back to idle");
    stopAllSounds();
    gameStarted = false;
    // Forget what was shown, so a restarted game's first level always
    // leaves idle even if it matches the last value displayed.
    lastDisplayedSmall = -1;
    lastDisplayedBig = -1;
    lastDisplayedLevel = LEVEL_UNKNOWN;
    displayState = STATE_IDLE;
    idleExiting = false; // cancel a scroll-off in progress, if any
    return;
  }

  if (blindData.paused)
  {
    if (!gameStarted)
    {
      // The timer's own `paused` defaults to true at boot, before its
      // button is first pressed - that's not a real pause, just "hasn't
      // started yet", so keep showing the idle animation instead.
      displayState = STATE_IDLE;
    }
    else
    {
      // A pause landing mid-scene would otherwise abandon it with the old
      // value still in smallDisplay/bigDisplay, and the unpause (same value,
      // so no change seen) would then cut straight to the new one. Land the
      // pending value now so the pre-pause text is what's current.
      finishCurrentTransition();
      stopAllSounds(); // the game-start announcement can outlast its transition
      displayState = STATE_PAUSED;
      pauseAnimStart = millis();
    }
    return;
  }

  // The timer resends unconditionally every 5 seconds even when nothing
  // changed - if we're already showing (or mid-transition toward) this
  // exact blind level, there's nothing to animate or redraw. This needs to
  // cover every "already handling this value" state, not just STATE_DISPLAY:
  // a same-value resend landing mid-roll, mid-celebration (e.g. Pac-Man),
  // or mid-drag-in previously fell through to the plain setDisplayText()
  // snap below, cutting that animation short - which is why the roll (and
  // later, celebrations) only sometimes played to completion, breaking
  // exactly when a resend happened to land during their window.
  bool valuesChanged = (blindData.small != lastDisplayedSmall) || (blindData.big != lastDisplayedBig);
  // A level advance that keeps the same amounts (past the end of the
  // timer's schedule) - only knowable from a timer that sends `level`.
  bool levelChanged = blindData.level != LEVEL_UNKNOWN && lastDisplayedLevel != LEVEL_UNKNOWN &&
                      blindData.level != lastDisplayedLevel;
  bool changed = valuesChanged || levelChanged;
  int prevSmall = lastDisplayedSmall, prevBig = lastDisplayedBig; // see beginBlindAlert()
  uint32_t prevLevel = lastDisplayedLevel;
  lastDisplayedSmall = blindData.small;
  lastDisplayedBig = blindData.big;
  lastDisplayedLevel = blindData.level;

  // STATE_IDLE is included too: the suit exit sequence (see beginIdleExit())
  // runs while displayState is still STATE_IDLE, and is just as vulnerable
  // to a same-value resend cutting it short. Safe to include - on the
  // genuine first-ever message, lastDisplayedSmall/Big are still their -1
  // sentinel default, so valuesChanged is always true there regardless.
  bool alreadyShowingThisValue = displayState == STATE_IDLE || displayState == STATE_DISPLAY ||
                                 displayState == STATE_BLIND_ROLL || displayState == STATE_CELEBRATION ||
                                 displayState == STATE_DRAG_IN || displayState == STATE_ALERT;
  if (!changed && alreadyShowingThisValue)
  {
    gameStarted = true;
    return;
  }

  // Suits only ever show before the game has started or while paused - once
  // blinds are being displayed, every later update goes straight to the new
  // text (via an odometer roll if there's something to roll from), no suit
  // animation in between.
  matrix.setBrightness(MAX_BRIGHTNESS); // idle/paused may have left this dimmed
  String newSmall = formatNumber(blindData.small);
  String newBig = formatNumber(blindData.big);

  bool isFirstDisplay = !gameStarted;

  if (isFirstDisplay)
  {
    // Leaving the idle suits for the very first real blind level: they
    // scroll off (see beginIdleExit()), then it slides in from the right
    // rather than cutting to text.
    rollFinalSmall = newSmall;
    rollFinalBig = newBig;
    beginIdleExit();
    // Announce the start of the game - but not when this pod merely joined
    // late (woke up or rebooted mid-game), where the first level it hears
    // isn't the game's first. The timer's level counter starts at 0; without
    // one, go by the schedule's opening amounts.
    bool firstLevel = blindData.level == LEVEL_UNKNOWN
                          ? blindData.small == 100 && blindData.big == 200
                          : blindData.level == 0;
    if (firstLevel)
      playSound(SND_GAME_START);
  }
  else if (!changed)
  {
    // Only reachable from STATE_PAUSED (every other state returned above):
    // resuming at the same level, so there's no change to animate.
    setDisplayText(newSmall, newBig);
    displayState = STATE_DISPLAY;
  }
  else
  {
    // Every real change animates, whatever state it lands in: a change
    // mid-scene (e.g. two quick Advance presses) first lands the scene's
    // own target value, then animates from it; a change made while paused
    // animates from the pre-pause value on resume.
    // Same amounts, new level (see msg.level): a random scene rather than
    // the next in the fixed order, so the run of repeated top levels at the
    // end of a long game doesn't just replay the rotation.
    // Every change is announced first (see beginBlindAlert()); a change
    // landing during the alert just becomes the alert's new target.
    if (displayState == STATE_ALERT)
    {
      alertSmall = newSmall;
      alertBig = newBig;
      alertRandom = !valuesChanged;
    }
    else
    {
      finishCurrentTransition();
      beginBlindAlert(newSmall, newBig, !valuesChanged, prevSmall, prevBig, prevLevel);
    }
  }

  gameStarted = true;
}

// ---- Blind-change alert: before a change animates, the old value stays up
// while a low gong strikes three times, then (ALERT_LEAD_MS after the first
// strike - see tools/sfx_synth.py) the change's scene starts. It's there to
// turn heads before the scene plays. A pause during it cancels it (the old
// value stays, and the change is announced again on resume).

void beginBlindAlert(const String &newSmall, const String &newBig, bool randomScene,
                     int prevSmall, int prevBig, uint32_t prevLevel)
{
  alertSmall = newSmall;
  alertBig = newBig;
  alertRandom = randomScene;
  alertPrevSmall = prevSmall;
  alertPrevBig = prevBig;
  alertPrevLevel = prevLevel;
  stopAllSounds();
  playSound(SND_ALERT_GONG);
  alertStart = millis();
  displayState = STATE_ALERT;
}

void stepBlindAlert()
{
  if (millis() - alertStart < ALERT_LEAD_MS)
  {
    stepDisplay(); // the old value, as normal
    return;
  }
  pickRandomCelebration = alertRandom;
  startBlindRoll(alertSmall, alertBig);
  pickRandomCelebration = false;
}

// Abandons an alert without landing its change: the old value stays, and
// it's forgotten that the change was seen, so the next message carrying it
// (e.g. the resume after a pause) announces and animates it again.
void cancelBlindAlert()
{
  stopAllSounds();
  lastDisplayedSmall = alertPrevSmall;
  lastDisplayedBig = alertPrevBig;
  lastDisplayedLevel = alertPrevLevel;
  displayState = STATE_DISPLAY;
}

// Cuts any in-progress transition (roll, scene, drag-in, or the idle suits'
// exit) straight to its target value, so the next change can animate from
// a settled smallDisplay/bigDisplay. A no-op in any other state.
void finishCurrentTransition()
{
  if (displayState == STATE_ALERT)
  {
    // Nothing has animated yet - see cancelBlindAlert().
    cancelBlindAlert();
    return;
  }
  bool midIdleExit = displayState == STATE_IDLE && idleExiting;
  if (displayState != STATE_BLIND_ROLL && displayState != STATE_CELEBRATION &&
      displayState != STATE_DRAG_IN && !midIdleExit)
    return;
  stopAllSounds(); // a cut-short scene cuts its sound too
  idleExiting = false;
  setDisplayText(rollFinalSmall, rollFinalBig);
  displayState = STATE_DISPLAY;
}

// K-notation number formatting: 100 -> "100", 1000 -> "1K", 2500 -> "2.5K".
// Keeps most blind values inside one still, centered frame instead of
// needing to scroll (see setScrollText()).
String formatNumber(int value)
{
  if (value < 1000)
    return String(value);

  float k = value / 1000.0f;
  float rounded = roundf(k * 10.0f) / 10.0f;

  if (fabsf(rounded - (long)rounded) < 0.01f)
    return String((long)rounded) + "K";

  return String(rounded, 1) + "K";
}


// Sets the small/big blind text to show and decides how: if both fit inside
// the matrix at their natural width (with small and big kept as separate
// strings so they can be colored differently), they're centered and held
// still; only text too wide for that falls back to a single-color marquee
// scroll (with a little trailing gap so it doesn't run straight into its
// own repeat).
bool scrollNeeded = false;
String smallDisplay = "", bigDisplay = "";
int16_t smallDisplayX = 0, bigDisplayX = 0;

String scrollText = "";
int16_t scrollX = MATRIX_WIDTH;
int16_t textPixelWidth = 0;

// Total on-screen width small+gap+big would take, and where each starts if
// centered - shared by setDisplayText() and the roll animation, so a roll
// always lands exactly where the static layout would put it.
int16_t blindLayoutWidth(const String &smallStr, const String &bigStr)
{
  return fontStringWidth(smallStr) + fontStringWidth(" ") + fontStringWidth(bigStr);
}

void setDisplayText(const String &smallStr, const String &bigStr)
{
  int16_t totalWidth = blindLayoutWidth(smallStr, bigStr);
  scrollNeeded = totalWidth > MATRIX_WIDTH;
  lastShimmerStart = millis();

  // Recorded even when it doesn't fit and the marquee takes over: the
  // vertical-rise scenes scroll this "old" text off the top, and need
  // the value actually on screen rather than an older one that fit.
  smallDisplay = smallStr;
  bigDisplay = bigStr;
  smallDisplayX = (MATRIX_WIDTH - totalWidth) / 2;
  bigDisplayX = smallDisplayX + fontStringWidth(smallStr) + fontStringWidth(" ");

  if (scrollNeeded)
  {
    scrollText = smallStr + " " + bigStr + "   ";
    textPixelWidth = fontStringWidth(scrollText);
    scrollX = MATRIX_WIDTH;
  }
}

// Blends a packed RGB565 color toward white by `factor` (0 = unchanged, 1 =
// white) - a brightness "glint" rather than scaleColor565()'s dim-only scale,
// used by the shimmer sweep below.
uint16_t brightenColor565(uint16_t color, float factor)
{
  if (factor <= 0.0f) return color;
  if (factor > 1.0f) factor = 1.0f;
  uint8_t r = (color >> 11) & 0x1F;
  uint8_t g = (color >> 5) & 0x3F;
  uint8_t b = color & 0x1F;
  r += (uint8_t)((31 - r) * factor);
  g += (uint8_t)((63 - g) * factor);
  b += (uint8_t)((31 - b) * factor);
  return (r << 11) | (g << 5) | b;
}

// Draws `s` starting at character index `startIndex` of the combined
// small+big sequence (so a sweep started in smallDisplay continues straight
// into bigDisplay rather than restarting) - each character glints based on
// `shimmerPhase`, the position within the current SHIMMER_INTERVAL_MS cycle.
// Outside its own [0, SHIMMER_CHAR_MS) window a character just draws at
// baseColor, so this is exactly drawFontString() the rest of the time.
void drawShimmerText(int16_t x, const String &s, uint16_t baseColor, uint16_t startIndex, unsigned long shimmerPhase)
{
  int16_t cx = x;
  for (uint16_t i = 0; i < s.length(); i++)
  {
    uint16_t color = baseColor;
    long charElapsed = (long)shimmerPhase - (long)(startIndex + i) * SHIMMER_STAGGER_MS;
    if (charElapsed >= 0 && charElapsed < SHIMMER_CHAR_MS)
    {
      float t = (float)charElapsed / SHIMMER_CHAR_MS;
      float glow = 1.0f - fabsf(1.0f - 2.0f * t); // triangle: 0 -> 1 -> 0
      color = brightenColor565(baseColor, glow * SHIMMER_PEAK);
    }
    drawFontCharAt(cx, 0, s[i], color);
    cx += fontGlyphFor(s[i])->width + 1;
  }
}

void stepDisplay()
{
  if (millis() - lastScrollStep < SCROLL_INTERVAL_MS)
    return;
  lastScrollStep = millis();

  matrix.fillScreen(0);

  if (!scrollNeeded)
  {
    unsigned long shimmerPhase = (millis() - lastShimmerStart) % SHIMMER_INTERVAL_MS;
    drawShimmerText(smallDisplayX, smallDisplay, smallColors[currentColor], 0, shimmerPhase);
    drawShimmerText(bigDisplayX, bigDisplay, bigColors[currentColor], smallDisplay.length(), shimmerPhase);
    matrix.show();
    return; // static: hold in place, nothing to advance
  }

  // Marquee fallback (rare - only when the combined text is too wide to fit
  // statically): single color, since scrolling two independently-colored
  // pieces isn't worth the complexity for this edge case.
  drawFontString(scrollX, scrollText, smallColors[currentColor]);
  matrix.show();

  scrollX--;
  if (scrollX < -textPixelWidth)
    scrollX = MATRIX_WIDTH;
}

// ---- Blind-change "odometer" roll: only the digits that actually changed
// roll up-and-out (old) / up-and-in-from-below (new); unchanged digits (and
// the decimal point, which never rolls) just sit still. Changed digits
// closer to the right start (and finish) sooner, like a mechanical odometer
// where the units wheel spins first and carries propagate leftward. The
// roll always finishes within BLIND_ROLL_TOTAL_MS, but ends as soon as the
// last actually-changed digit lands - a single-digit change (e.g. 100->200)
// finishes in one ROLL_CHAR_MS, it doesn't sit around waiting out a budget
// sized for digits that never moved. Skipped (falls straight to
// setDisplayText()) for the very first display coming out of STATE_IDLE,
// and for anything that needs the marquee fallback - rolling doesn't make
// sense with nothing to roll from, or combine cleanly with horizontal
// scrolling.
unsigned long lastRollFrame = 0;
unsigned long blindRollStart = 0;
unsigned long rollActiveDurationMs = 0; // this specific roll's real duration (<= BLIND_ROLL_TOTAL_MS)
const uint16_t BLIND_ROLL_TOTAL_MS = 2000; // upper bound - see above
const uint16_t ROLL_CHAR_MS = 600;         // each individual digit's own roll - long
                                            // enough that even a single-digit change
                                            // (e.g. 100->200) reads as a real motion,
                                            // not a quick flick

String rollFinalSmall = "", rollFinalBig = ""; // unpadded - committed once the roll ends
String rollOldSmall = "", rollOldBig = "", rollNewSmall = "", rollNewBig = ""; // padded, same length old/new
int16_t rollSmallX = 0, rollBigX = 0;

// When the old and new values don't line up digit-for-digit (the character
// count changed - almost always because K-notation is being entered, left,
// or its decimal precision changed, e.g. 500->1K), a positional per-digit
// roll doesn't make sense - there's no natural "this old digit becomes that
// new digit" mapping, and forcing one looks bad. Those transitions play a
// short celebration animation instead (see STATE_CELEBRATION below), then
// cut to the new text.
bool rollUseCelebration = false;

// true: every blind change plays an arcade scene (the odometer roll is
// unused). false: same-width changes roll and only digit-count changes,
// unchanged-looking text, or values too wide to fit play a scene.
const bool CELEBRATE_EVERY_CHANGE = true;

String padLeftTo(const String &s, uint16_t len)
{
  String out = s;
  while (out.length() < len)
    out = " " + out;
  return out;
}

// A position animates only if the two characters actually differ, and never
// for '.' on either side (a decimal point doesn't roll, it just appears).
bool rollPositionAnimates(char oldC, char newC)
{
  return oldC != newC && oldC != '.' && newC != '.';
}

// How many positions actually animate, and the per-character stagger that
// spreads just those (not the unchanged ones) across up to BLIND_ROLL_TOTAL_MS.
void rollTimingFor(const String &oldStr, const String &newStr, uint16_t &numChanged, uint16_t &staggerMs)
{
  numChanged = 0;
  for (uint16_t i = 0; i < oldStr.length(); i++)
    if (rollPositionAnimates(oldStr[i], newStr[i]))
      numChanged++;
  staggerMs = (numChanged > 1) ? (uint16_t)((BLIND_ROLL_TOTAL_MS - ROLL_CHAR_MS) / (numChanged - 1)) : 0;
}

unsigned long rollDurationFor(const String &oldStr, const String &newStr)
{
  uint16_t numChanged, staggerMs;
  rollTimingFor(oldStr, newStr, numChanged, staggerMs);
  if (numChanged == 0)
    return 0;
  return (unsigned long)(numChanged - 1) * staggerMs + ROLL_CHAR_MS;
}

void startBlindRoll(const String &newSmall, const String &newBig)
{
  rollFinalSmall = newSmall;
  rollFinalBig = newBig;

  bool fits = !scrollNeeded && blindLayoutWidth(newSmall, newBig) <= MATRIX_WIDTH;
  bool textUnchanged = smallDisplay == newSmall && bigDisplay == newBig; // e.g. 1000 -> 1040, both "1K"
  rollUseCelebration = CELEBRATE_EVERY_CHANGE || !fits || textUnchanged ||
                       (smallDisplay.length() != newSmall.length()) ||
                       (bigDisplay.length() != newBig.length());

  if (rollUseCelebration)
  {
    startCelebration();
    return;
  }

  uint16_t smallLen = max((uint16_t)smallDisplay.length(), (uint16_t)newSmall.length());
  uint16_t bigLen = max((uint16_t)bigDisplay.length(), (uint16_t)newBig.length());
  if (smallLen < 1) smallLen = 1;
  if (bigLen < 1) bigLen = 1;

  rollOldSmall = padLeftTo(smallDisplay, smallLen);
  rollNewSmall = padLeftTo(newSmall, smallLen);
  rollOldBig = padLeftTo(bigDisplay, bigLen);
  rollNewBig = padLeftTo(newBig, bigLen);

  // The true resting position, as setDisplayText() will compute it for the
  // final (unpadded) strings. The padded strings are wider (leading-space
  // padding), so each is drawn shifted left by exactly that extra width -
  // otherwise the padding pushes the real digits past where they're meant
  // to land, and they visibly jump back into place the instant the roll
  // ends and the true, unpadded layout takes over.
  int16_t totalWidth = blindLayoutWidth(newSmall, newBig);
  int16_t trueSmallX = (MATRIX_WIDTH - totalWidth) / 2;
  int16_t trueBigX = trueSmallX + fontStringWidth(newSmall) + fontStringWidth(" ");
  rollSmallX = trueSmallX - (fontStringWidth(rollNewSmall) - fontStringWidth(newSmall));
  rollBigX = trueBigX - (fontStringWidth(rollNewBig) - fontStringWidth(newBig));

  rollActiveDurationMs = max(rollDurationFor(rollOldSmall, rollNewSmall),
                             rollDurationFor(rollOldBig, rollNewBig));
  if (rollActiveDurationMs == 0)
    rollActiveDurationMs = 1; // nothing actually differs (shouldn't happen - canRoll implies a change) - end asap

  blindRollStart = millis();
  displayState = STATE_BLIND_ROLL;
}

// Draws one old/new (same-length, padded) string. Only positions where the
// character actually changed (and it isn't '.') roll; everything else is
// drawn once, statically - see the block comment above.
void drawRollingDigits(int16_t x, unsigned long elapsed, const String &oldStr, const String &newStr, uint16_t color)
{
  uint16_t numChanged, staggerMs;
  rollTimingFor(oldStr, newStr, numChanged, staggerMs);

  int16_t cx = x;
  uint16_t changedSeen = 0;
  for (uint16_t i = 0; i < oldStr.length(); i++)
  {
    if (!rollPositionAnimates(oldStr[i], newStr[i]))
    {
      drawFontCharAt(cx, 0, newStr[i], color);
    }
    else
    {
      changedSeen++;
      uint16_t rankFromRight = numChanged - changedSeen; // 0 for the rightmost changed digit
      long charElapsed = (long)elapsed - (long)rankFromRight * staggerMs;
      float progress = (float)charElapsed / (float)ROLL_CHAR_MS;
      if (progress < 0.0f) progress = 0.0f;
      if (progress > 1.0f) progress = 1.0f;

      // offset must reach exactly MATRIX_HEIGHT at progress==1 so the new
      // character's y (MATRIX_HEIGHT - offset) lands on 0, not -1.
      int16_t offset = (int16_t)(progress * MATRIX_HEIGHT);
      drawFontCharAt(cx, -offset, oldStr[i], color);
      drawFontCharAt(cx, MATRIX_HEIGHT - offset, newStr[i], color);
    }
    cx += fontGlyphFor(newStr[i])->width + 1;
  }
}

void stepBlindRoll()
{
  if (millis() - lastRollFrame < IDLE_FRAME_MS)
    return;
  lastRollFrame = millis();

  unsigned long elapsed = millis() - blindRollStart;

  if (elapsed >= rollActiveDurationMs)
  {
    setDisplayText(rollFinalSmall, rollFinalBig);
    displayState = STATE_DISPLAY;
    return;
  }

  matrix.fillScreen(0);
  drawRollingDigits(rollSmallX, elapsed, rollOldSmall, rollNewSmall, smallColors[currentColor]);
  drawRollingDigits(rollBigX, elapsed, rollOldBig, rollNewBig, bigColors[currentColor]);
  matrix.show();
}

// ---- Celebration animations for "structural" blind changes (see
// rollUseCelebration above) - a brief game-themed scene plays instead of a
// plain cut, then the new blind text takes over. CELEBRATION_PACMAN is the
// first; more (see the header comment) can be added the same way: give it
// an id, a start*()/step*() pair, and a case in stepCelebrationAnimation().
//
// Pac-Man sprites and the walk/chomp/ghost-chase mechanic are ported from
// Unexpected Maker's own BLING_WAKA example (github.com/UnexpectedMaker/
// bling, firmware/Arduino/BLING_WAKA) - built for this exact board and this
// exact NeoMatrix API, so the pixel art and RGB565 color packing are used
// as-is. Simplified from that demo's continuous random-mode-switching
// display into a single one-shot crossing to fit a ~2s transition.
enum CelebrationId {
  CELEBRATION_PACMAN, CELEBRATION_INVADERS, CELEBRATION_ASTEROIDS,
  CELEBRATION_CENTIPEDE, CELEBRATION_DIGDUG, CELEBRATION_ROBOTRON,
  CELEBRATION_ROBOTRON_FAMILY, CELEBRATION_QBERT, CELEBRATION_JOUST,
  CELEBRATION_GRUNTS, CELEBRATION_FROGGER, CELEBRATION_GALAGA,
  CELEBRATION_DONKEY_KONG, CELEBRATION_PLUMBER, CELEBRATION_SNAKE, CELEBRATION_PONG,
  NUM_CELEBRATIONS
};

const uint16_t PROGMEM pacmanFrame1_8x8[] = {
  0x0000, 0x0000, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0x0000,
  0x0000, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0x0000, 0x0000, 0x0000,
  0xfe20, 0xfe20, 0xfe20, 0xfe20, 0x0000, 0x0000, 0x0000, 0x0000,
  0xfe20, 0xfe20, 0xfe20, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
  0xfe20, 0xfe20, 0xfe20, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
  0xfe20, 0xfe20, 0xfe20, 0xfe20, 0x0000, 0x0000, 0x0000, 0x0000,
  0x0000, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0x0000, 0x0000, 0x0000,
  0x0000, 0x0000, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0x0000
};
const uint16_t PROGMEM pacmanFrame2_8x8[] = {
  0x0000, 0x0000, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0x0000, 0x0000,
  0x0000, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0x0000,
  0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20,
  0xfe20, 0xfe20, 0xfe20, 0xfe20, 0x0000, 0x0000, 0x0000, 0x0000,
  0xfe20, 0xfe20, 0xfe20, 0xfe20, 0x0000, 0x0000, 0x0000, 0x0000,
  0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20,
  0x0000, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0x0000,
  0x0000, 0x0000, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0x0000, 0x0000
};
const uint16_t PROGMEM pacmanFrame3_8x8[] = {
  0x0000, 0x0000, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0x0000, 0x0000,
  0x0000, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0x0000,
  0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20,
  0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20,
  0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20,
  0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20,
  0x0000, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0x0000,
  0x0000, 0x0000, 0xfe20, 0xfe20, 0xfe20, 0xfe20, 0x0000, 0x0000
};
const uint16_t *const pacmanFrames[4] = {
  pacmanFrame1_8x8, pacmanFrame2_8x8, pacmanFrame3_8x8, pacmanFrame2_8x8 // open/close/open cycle
};

// Ghost body shape - 0xf800 (pure red) marks body pixels, swapped per-play
// for a random color from ghostColorChoices; 0xffff eyes stay put.
const uint16_t PROGMEM ghostBody_8x8[] = {
  0x0000, 0x0000, 0xf800, 0xf800, 0xf800, 0xf800, 0x0000, 0x0000,
  0x0000, 0xf800, 0xf800, 0xf800, 0xf800, 0xf800, 0xf800, 0x0000,
  0x0000, 0xf800, 0xf800, 0x0000, 0xf800, 0xf800, 0x0000, 0xf800,
  0x0000, 0xf800, 0xf800, 0xffff, 0xf800, 0xf800, 0xffff, 0xf800,
  0xf800, 0xf800, 0xf800, 0xf800, 0xf800, 0xf800, 0xf800, 0xf800,
  0xf800, 0xf800, 0xf800, 0xf800, 0xf800, 0xf800, 0xf800, 0xf800,
  0xf800, 0xf800, 0xf800, 0xf800, 0xf800, 0xf800, 0xf800, 0xf800,
  0xf800, 0xf800, 0x0000, 0xf800, 0xf800, 0x0000, 0xf800, 0xf800
};
const uint16_t ghostColorChoices[4] = {0xf800, 0xfba0, 0x261f, 0xfabf}; // red, orange, cyan, pink

// Robotron's Brain enemy, cropped pixel-for-pixel from the real arcade
// sprite sheet at its native 11x15 size - taller than our 8px height, so
// rather than crop it down (which is what didn't read well before) or cross
// left-to-right with a scrolling window, it rises bottom-to-top through the
// matrix like the Family and Grunts below (see stepRiseCelebration()).
const uint8_t BRAIN_WIDTH = 11;
const uint8_t BRAIN_HEIGHT = 15;
const uint16_t PROGMEM brainSprite[] = {
  0x0000, 0x0000, 0x0000, 0x001f, 0x991f, 0x001f, 0x991f, 0x001f, 0x0000, 0x0000, 0x0000,
  0x0000, 0x0000, 0x991f, 0x0001, 0x991f, 0x0001, 0x991f, 0x001f, 0x991f, 0x0000, 0x0000,
  0x0000, 0x001f, 0x991f, 0x001f, 0x991f, 0x991f, 0x0001, 0x991f, 0x991f, 0x001f, 0x0000,
  0x001f, 0x0001, 0x991f, 0x991f, 0x0001, 0x991f, 0x001f, 0x991f, 0x0001, 0x991f, 0x001f,
  0x991f, 0x991f, 0x991f, 0x001f, 0x991f, 0x991f, 0x991f, 0x991f, 0x001f, 0x991f, 0x001f,
  0x001f, 0x001f, 0x001f, 0x001f, 0x991f, 0x991f, 0x001f, 0x991f, 0x0001, 0x991f, 0x991f,
  0x0000, 0x0000, 0x001f, 0x001f, 0x001f, 0x991f, 0x991f, 0x0001, 0x991f, 0x991f, 0x001f,
  0x0000, 0x001f, 0x07e0, 0x07e0, 0x001f, 0x001f, 0x001f, 0x0001, 0x991f, 0x001f, 0x0000,
  0x0000, 0x001f, 0x001f, 0x001f, 0x001f, 0x001f, 0x991f, 0x991f, 0x0000, 0x0000, 0x0000,
  0x0000, 0x0000, 0x001f, 0x001f, 0x001f, 0x001f, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
  0x0000, 0x0000, 0x0000, 0x0000, 0x07e0, 0x001f, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
  0x0000, 0x07e0, 0x07e0, 0x07e0, 0x07e0, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
  0x0000, 0x0000, 0x0000, 0x0000, 0x07e0, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
  0x0000, 0x0000, 0x0000, 0x0000, 0x07e0, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
  0x0000, 0x0000, 0xfb20, 0x07e0, 0x07e0, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
};

// Scales a packed RGB565 color's brightness by `factor` (0..1) - used to
// fade the new blind text in at the end of a rise celebration below, the
// same idea as stepIdleAnimation()'s per-suit breathe, just unpacked/repacked
// since these colors only exist pre-packed (see smallColors/bigColors
// above), not as raw components.
uint16_t scaleColor565(uint16_t color, float factor)
{
  if (factor < 0.0f) factor = 0.0f;
  if (factor > 1.0f) factor = 1.0f;
  uint8_t r = (uint8_t)(((color >> 11) & 0x1F) * factor);
  uint8_t g = (uint8_t)(((color >> 5) & 0x3F) * factor);
  uint8_t b = (uint8_t)((color & 0x1F) * factor);
  return (r << 11) | (g << 5) | b;
}

// One member of a "rise" celebration's group - see stepRiseCelebration()
// below. `frames` is a real walk cycle for the Family and Grunts (each leg
// position cropped from its own ROM sheet frame, everything above the legs
// identical) cycled at WALK_FRAME_MS; a solo non-walker (Brain, Q*bert,
// Joust) is just a 1-element group with a 1-element `frames`.
struct RisingSprite { const uint16_t *const *frames; uint8_t frameCount; uint8_t w; uint8_t h; };
const uint16_t WALK_FRAME_MS = 150; // walk-cycle rate shared by every rising sprite with more than one frame

// Every row of the source maps to a moving on-screen row (unlike a fixed
// scrolling window into a taller source), so the sprite is simply invisible
// once `y` carries it fully off the top or bottom.
void drawRisingSprite(int16_t x, int16_t y, const uint16_t *frame, uint8_t w, uint8_t h)
{
  for (uint8_t row = 0; row < h; row++)
  {
    int16_t py = y + row;
    if (py < 0 || py >= MATRIX_HEIGHT)
      continue;
    for (uint8_t col = 0; col < w; col++)
    {
      uint16_t color = pgm_read_word(&frame[row * w + col]);
      if (color != 0x0000)
        matrix.drawPixel(x + col, py, color);
    }
  }
}

// Shared by every "sprite(s) rise from below the matrix to above it" scene -
// the Family, the Grunts, and (taller than 8px natively, same as those two)
// the Brain, Q*bert and Joust all just supply their own 1-or-more-member
// group and let this drive the shared timing: the old blind text scrolls up
// and off (textExitMs), the group rises bottom-to-top as a whole (riseMs,
// every member's feet aligned on the tallest one - a no-op for a solo
// performer or same-height group), then the new text fades in in place
// (textFadeMs) rather than dragging in from an edge. Always finishes the
// transition itself, so every caller just returns false.
void stepRiseCelebration(unsigned long elapsed, const RisingSprite *members, uint8_t count, int16_t groupX, uint8_t gap,
                          uint16_t textExitMs, uint16_t riseMs, uint16_t textFadeMs)
{
  matrix.fillScreen(0);

  uint8_t maxH = 0;
  for (uint8_t i = 0; i < count; i++)
    if (members[i].h > maxH) maxH = members[i].h;

  if (elapsed < textExitMs)
  {
    float progress = (float)elapsed / textExitMs;
    int16_t yOffset = -(int16_t)(progress * MATRIX_HEIGHT);
    drawFontStringAt(smallDisplayX, yOffset, smallDisplay, smallColors[currentColor]);
    drawFontStringAt(bigDisplayX, yOffset, bigDisplay, bigColors[currentColor]);
  }
  else if (elapsed < textExitMs + riseMs)
  {
    float progress = (float)(elapsed - textExitMs) / riseMs;
    // Travels from fully below the matrix (y == MATRIX_HEIGHT) to fully
    // above it (y == -maxH) - drawRisingSprite()'s row bounds-check means
    // the group is simply invisible at both ends, same as every horizontal
    // celebration starting/ending off-screen.
    int16_t y = MATRIX_HEIGHT - (int16_t)(progress * (MATRIX_HEIGHT + maxH));
    unsigned long riseElapsed = elapsed - textExitMs;
    int16_t cx = groupX;
    for (uint8_t i = 0; i < count; i++)
    {
      const RisingSprite &m = members[i];
      int16_t memberY = y + (maxH - m.h); // feet-aligned: a shorter member is drawn that much lower
      uint8_t frameIdx = (uint8_t)((riseElapsed / WALK_FRAME_MS) % m.frameCount);
      drawRisingSprite(cx, memberY, m.frames[frameIdx], m.w, m.h);
      cx += m.w + gap;
    }
  }
  else
  {
    unsigned long fadeElapsed = elapsed - textExitMs - riseMs;
    float progress = (float)fadeElapsed / textFadeMs;
    if (progress > 1.0f) progress = 1.0f;

    int16_t totalWidth = blindLayoutWidth(rollFinalSmall, rollFinalBig);
    int16_t smallX = (MATRIX_WIDTH - totalWidth) / 2;
    int16_t bigX = smallX + fontStringWidth(rollFinalSmall) + fontStringWidth(" ");
    drawFontString(smallX, rollFinalSmall, scaleColor565(smallColors[currentColor], progress));
    drawFontString(bigX, rollFinalBig, scaleColor565(bigColors[currentColor], progress));
  }

  matrix.show();

  if (elapsed >= textExitMs + riseMs + textFadeMs)
  {
    setDisplayText(rollFinalSmall, rollFinalBig);
    displayState = STATE_DISPLAY;
  }
}

const uint16_t PROGMEM dot_8x8[] = {
  0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
  0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
  0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
  0x0000, 0x0000, 0x0000, 0xffff, 0xffff, 0x0000, 0x0000, 0x0000,
  0x0000, 0x0000, 0x0000, 0xffff, 0xffff, 0x0000, 0x0000, 0x0000,
  0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
  0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
  0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000
};

const int16_t PACMAN_GHOST_OFFSET = 12;  // ghost trails this far behind Pac-Man
const uint16_t PACMAN_SPEED_MS = 45;     // ms per pixel of travel
const uint16_t PACMAN_FRAME_MS = 100;    // mouth chomp frame rate
const int16_t PACMAN_START_X = -8;       // fully off the left edge
const int16_t PACMAN_DOT_X[3] = {8, 20, 32};

unsigned long celebrationStart = 0;
unsigned long lastCelebrationFrame = 0;
CelebrationId activeCelebration = CELEBRATION_PACMAN;
uint16_t celebrationGhostColor = 0xf800;

// Shared by the idle exit sequence and every celebration: once their own
// scene finishes, the new blind text slides in rather than just cutting in
// - each just calls beginDragIn() when done, so this is free for future
// additions too. Direction matches whatever was already moving: celebrations
// that cross left-to-right (Pac-Man, Robotron) continue that motion by
// entering from the left; the idle exit (suits scroll off vertically, no
// established horizontal direction) defaults to entering from the right.
unsigned long lastDragInFrame = 0;
unsigned long dragInStart = 0;
bool dragInFromLeft = false;
const uint16_t DRAG_IN_MS = 450;

void beginDragIn(bool fromLeft)
{
  dragInStart = millis();
  lastDragInFrame = 0;
  dragInFromLeft = fromLeft;
  displayState = STATE_DRAG_IN;
}

// Draws rollFinalSmall/Big at `progress` (0 = fully off-screen, 1 = resting
// position), entering from the left or right - shared by stepDragIn() and
// any celebration that drags the text in as part of its own scene (rather
// than handing off to the separate STATE_DRAG_IN state afterward).
void drawDraggedText(float progress, bool fromLeft)
{
  int16_t offMag = (int16_t)((1.0f - progress) * MATRIX_WIDTH);
  int16_t offset = fromLeft ? -offMag : offMag;

  int16_t totalWidth = blindLayoutWidth(rollFinalSmall, rollFinalBig);
  int16_t smallX = (MATRIX_WIDTH - totalWidth) / 2 + offset;
  int16_t bigX = smallX + fontStringWidth(rollFinalSmall) + fontStringWidth(" ");

  drawFontString(smallX, rollFinalSmall, smallColors[currentColor]);
  drawFontString(bigX, rollFinalBig, bigColors[currentColor]);
}

void stepDragIn()
{
  if (millis() - lastDragInFrame < IDLE_FRAME_MS)
    return;
  lastDragInFrame = millis();

  unsigned long elapsed = millis() - dragInStart;
  if (elapsed >= DRAG_IN_MS)
  {
    setDisplayText(rollFinalSmall, rollFinalBig);
    displayState = STATE_DISPLAY;
    return;
  }

  matrix.fillScreen(0);
  drawDraggedText((float)elapsed / DRAG_IN_MS, dragInFromLeft);
  matrix.show();
}


void drawSprite8x8(int16_t x, const uint16_t *frame)
{
  for (uint8_t row = 0; row < 8; row++)
    for (uint8_t col = 0; col < 8; col++)
    {
      uint16_t color = pgm_read_word(&frame[row * 8 + col]);
      if (color != 0x0000) // 0x0000 is transparent - background is already black
        matrix.drawPixel(x + col, row, color);
    }
}

void drawGhostSprite(int16_t x)
{
  for (uint8_t row = 0; row < 8; row++)
    for (uint8_t col = 0; col < 8; col++)
    {
      uint16_t color = pgm_read_word(&ghostBody_8x8[row * 8 + col]);
      if (color == 0x0000)
        continue;
      if (color == 0xf800)
        color = celebrationGhostColor;
      matrix.drawPixel(x + col, row, color);
    }
}

// ---------------------------------------------------------------------------
// Audio. Scenes play short sound clips (include/sounds.h, generated by
// tools/sfx_synth.py) through the onboard I2S amp. A small task on core 0
// mixes up to AUDIO_VOICES clips and streams them out; the main loop only
// starts/stops clips (playSound()/stopAllSounds()), never blocks on audio.
// Clips are fired by the animation itself at the moment something happens
// (a dot eaten, a scene starting), so sound stays locked to the picture.
// Any scene that gets cut short (finishCurrentTransition()) cuts its sound.
const uint8_t AUDIO_VOICES = 4;
const int AUDIO_FRAMES = 128; // per DMA buffer: 8 ms at 16 kHz
struct Voice { const int16_t *data; uint32_t len; uint32_t pos; uint32_t gen; };
Voice voices[AUDIO_VOICES];
uint32_t voiceGen = 0;
portMUX_TYPE audioMux = portMUX_INITIALIZER_UNLOCKED;
bool audioReady = false;

void playSound(const SoundClip &clip)
{
  if (!audioReady)
    return;
  portENTER_CRITICAL(&audioMux);
  // A free voice, or else steal the one closest to finishing.
  uint8_t slot = 0;
  uint32_t bestLeft = UINT32_MAX;
  for (uint8_t i = 0; i < AUDIO_VOICES; i++)
  {
    if (!voices[i].data)
    {
      slot = i;
      break;
    }
    uint32_t left = voices[i].len - voices[i].pos;
    if (left < bestLeft)
    {
      bestLeft = left;
      slot = i;
    }
  }
  voices[slot] = {clip.data, clip.len, 0, ++voiceGen};
  portEXIT_CRITICAL(&audioMux);
}

void stopAllSounds()
{
  portENTER_CRITICAL(&audioMux);
  for (uint8_t i = 0; i < AUDIO_VOICES; i++)
  {
    voices[i].data = nullptr;
    voices[i].gen = ++voiceGen;
  }
  portEXIT_CRITICAL(&audioMux);
}

void audioTask(void *)
{
  static int32_t mix[AUDIO_FRAMES];
  static int16_t out[AUDIO_FRAMES * 2]; // stereo: same sample both sides
  static Voice snap[AUDIO_VOICES];
  const int32_t gain = (int32_t)(SOUND_VOLUME * 256.0f);
  for (;;)
  {
    // Snapshot under the lock, mix outside it (the clips are read from
    // flash, which shouldn't happen with interrupts held off), then commit
    // the new positions only for voices nobody restarted/stopped meanwhile.
    portENTER_CRITICAL(&audioMux);
    memcpy(snap, voices, sizeof(snap));
    portEXIT_CRITICAL(&audioMux);

    memset(mix, 0, sizeof(mix));
    for (uint8_t v = 0; v < AUDIO_VOICES; v++)
    {
      if (!snap[v].data)
        continue;
      uint32_t n = snap[v].len - snap[v].pos;
      if (n > (uint32_t)AUDIO_FRAMES)
        n = AUDIO_FRAMES;
      const int16_t *src = snap[v].data + snap[v].pos;
      for (uint32_t i = 0; i < n; i++)
        mix[i] += src[i];
      snap[v].pos += n;
    }

    portENTER_CRITICAL(&audioMux);
    for (uint8_t v = 0; v < AUDIO_VOICES; v++)
    {
      if (voices[v].gen != snap[v].gen || !voices[v].data)
        continue;
      voices[v].pos = snap[v].pos;
      if (voices[v].pos >= voices[v].len)
        voices[v].data = nullptr;
    }
    portEXIT_CRITICAL(&audioMux);

    for (int i = 0; i < AUDIO_FRAMES; i++)
    {
      int32_t s = (mix[i] * gain) >> 8;
      if (s > 32767) s = 32767;
      if (s < -32768) s = -32768;
      out[2 * i] = out[2 * i + 1] = (int16_t)s;
    }
    size_t written;
    // Blocks until DMA has room - this is what paces the task.
    i2s_write(I2S_NUM_0, out, sizeof(out), &written, portMAX_DELAY);
  }
}

void setupAudio()
{
  pinMode(AMP_SD_PIN, OUTPUT);
  digitalWrite(AMP_SD_PIN, HIGH);

  i2s_config_t cfg = {};
  cfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
  cfg.sample_rate = SOUND_SAMPLE_RATE;
  cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
  cfg.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
  cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
  cfg.dma_buf_count = 4; // 4 x 8 ms: ~32 ms from playSound() to the speaker
  cfg.dma_buf_len = AUDIO_FRAMES;
  cfg.use_apll = false;
  cfg.tx_desc_auto_clear = true; // play silence, not stale audio, on any underrun
  if (i2s_driver_install(I2S_NUM_0, &cfg, 0, NULL) != ESP_OK)
  {
    Serial.println("Audio: I2S driver install failed - sound disabled");
    return;
  }
  i2s_pin_config_t pins = {};
  pins.mck_io_num = I2S_PIN_NO_CHANGE;
  pins.bck_io_num = AMP_BCLK_PIN;
  pins.ws_io_num = AMP_LRC_PIN;
  pins.data_out_num = AMP_DOUT_PIN;
  pins.data_in_num = I2S_PIN_NO_CHANGE;
  if (i2s_set_pin(I2S_NUM_0, &pins) != ESP_OK)
  {
    Serial.println("Audio: I2S pin setup failed - sound disabled");
    return;
  }
  xTaskCreatePinnedToCore(audioTask, "audio", 4096, NULL, 5, NULL, 0);
  audioReady = true;
}

// Maze scene: each dot eaten plays the next half of the chomp (WA, ka, WA,
// ...), and a short run plays as the chaser leaves. Reset per scene in
// startCelebrationSound(), driven from stepCelebrationPacman().
uint8_t mazeDotsEaten = 0; // bit per PACMAN_DOT_X entry
bool mazeNextIsKa = false;
bool mazeEndPlayed = false;

// Starts the sound for a scene that's just begun. Scenes whose sound is one
// clip timed to the whole animation start it here; event-driven scenes
// (the maze) just reset their state and fire their own clips as they go.
// Takes an int, not CelebrationId:
// the .ino prototype pass would declare it above that enum's definition.
void startCelebrationSound(int id)
{
  stopAllSounds();
  switch ((CelebrationId)id)
  {
    case CELEBRATION_PACMAN:
      mazeDotsEaten = 0;
      mazeNextIsKa = false;
      mazeEndPlayed = false;
      break;
    case CELEBRATION_ROBOTRON_FAMILY: playSound(SND_FAMILY);   break;
    case CELEBRATION_FROGGER:         playSound(SND_FROG);     break;
    case CELEBRATION_INVADERS:        playSound(SND_INVADERS); break;
    case CELEBRATION_QBERT:           playSound(SND_QBERT);    break;
    case CELEBRATION_DONKEY_KONG:     playSound(SND_DONKEY_KONG); break;
    case CELEBRATION_GALAGA:          playSound(SND_GALAGA);   break;
    case CELEBRATION_ROBOTRON:        playSound(SND_ROBOTRON); break;
    case CELEBRATION_SNAKE:           playSound(SND_SNAKE);    break;
    case CELEBRATION_JOUST:           playSound(SND_JOUST);    break;
    case CELEBRATION_PLUMBER:         playSound(SND_PLUMBER);  break;
    case CELEBRATION_CENTIPEDE:       playSound(SND_CENTIPEDE); break;
    case CELEBRATION_GRUNTS:          playSound(SND_GRUNTS);   break;
    case CELEBRATION_PONG:            playSound(SND_PONG);     break;
    case CELEBRATION_DIGDUG:          playSound(SND_DIGDUG);   break;
    default: break; // Asteroids: out of the rotation, no sound
  }
}

void startCelebration()
{
  // Fixed order rather than random, so each Advance press in test mode shows
  // the next scene in sequence (easy to review back to back). Every blind
  // change now plays a scene (see CELEBRATE_EVERY_CHANGE), and a full
  // 100/200 -> 10K/20K game has 15 changes, so these 15 scenes each play
  // exactly once per game. Ordered so no two vertical-rise scenes are back
  // to back. Asteroids (reviewed on-device and not kept) and Arkanoid (a
  // plain paddle, the least game-specific idea) are out. Once everything
  // here is confirmed good, switch this to random.
  static const CelebrationId celebrationSequence[] = {
    CELEBRATION_PACMAN, CELEBRATION_ROBOTRON_FAMILY, CELEBRATION_FROGGER, CELEBRATION_INVADERS,
    CELEBRATION_QBERT, CELEBRATION_DONKEY_KONG, CELEBRATION_GALAGA, CELEBRATION_ROBOTRON,
    CELEBRATION_SNAKE, CELEBRATION_JOUST, CELEBRATION_PLUMBER,
    CELEBRATION_CENTIPEDE, CELEBRATION_GRUNTS, CELEBRATION_PONG, CELEBRATION_DIGDUG,
  };
  const uint8_t sequenceLen = sizeof(celebrationSequence) / sizeof(celebrationSequence[0]);
  static uint8_t celebrationIndex = 0;
  if (pickRandomCelebration)
  {
    // A repeated-amount level: any scene but the one that just played.
    // Doesn't move the fixed order's position.
    CelebrationId previous = activeCelebration;
    do
      activeCelebration = celebrationSequence[random(sequenceLen)];
    while (activeCelebration == previous);
  }
  else
  {
    activeCelebration = celebrationSequence[celebrationIndex];
    celebrationIndex = (celebrationIndex + 1) % sequenceLen;
  }
  celebrationGhostColor = ghostColorChoices[random(4)];
  startCelebrationSound(activeCelebration);
  celebrationStart = millis();
  lastCelebrationFrame = 0;
  displayState = STATE_CELEBRATION;
}

// The blind text starts entering (from the left) a bit before Pac-Man
// himself fully clears the screen, so it follows close behind rather than
// waiting for the whole scene - ghost included - to finish and leaving a
// gap first. It travels a shorter distance than the full matrix width too
// (there's no need for it to start a full screen away just because Pac-Man
// did), at the same ms-per-pixel rate he used, so the two read as one
// continuous motion. Because of that overlap, this handles its own finish
// (setDisplayText() + STATE_DISPLAY) rather than signaling "done" for the
// generic beginDragIn() handoff - it always returns false.
const int16_t PACMAN_TEXT_LEAD_PX = 16;   // start the text this many px before Pac-Man fully exits

bool stepCelebrationPacman(unsigned long elapsed)
{
  int16_t pacmanX = PACMAN_START_X + (int16_t)(elapsed / PACMAN_SPEED_MS);
  int16_t ghostX = pacmanX - PACMAN_GHOST_OFFSET;
  bool pacmanGone = pacmanX > MATRIX_WIDTH;
  bool ghostGone = ghostX > MATRIX_WIDTH;

  // drawDraggedText() always crosses the full MATRIX_WIDTH regardless of when
  // it starts, so its duration must be computed from that same distance at
  // Pac-Man's ms-per-pixel rate - anything shorter makes the text visibly
  // outrun him and catch up. PACMAN_TEXT_LEAD_PX only controls when the text
  // starts (how tightly it follows), never how fast it travels once started.
  const unsigned long PACMAN_TEXT_MS = (unsigned long)MATRIX_WIDTH * PACMAN_SPEED_MS;
  unsigned long textStartElapsed = (unsigned long)(MATRIX_WIDTH - PACMAN_TEXT_LEAD_PX - PACMAN_START_X) * PACMAN_SPEED_MS;
  bool textStarted = elapsed >= textStartElapsed;
  unsigned long textElapsed = textStarted ? elapsed - textStartElapsed : 0;
  bool textDone = textStarted && textElapsed >= PACMAN_TEXT_MS;

  matrix.fillScreen(0);

  // Sound: a dot is eaten the frame it stops being drawn (below: drawn
  // while PACMAN_DOT_X > pacmanX); each one plays the next chomp half.
  for (uint8_t i = 0; i < 3; i++)
  {
    if (!(mazeDotsEaten & (1 << i)) && PACMAN_DOT_X[i] <= pacmanX)
    {
      mazeDotsEaten |= 1 << i;
      playSound(mazeNextIsKa ? SND_MAZE_KA : SND_MAZE_WA);
      mazeNextIsKa = !mazeNextIsKa;
    }
  }
  if (ghostGone && !mazeEndPlayed)
  {
    mazeEndPlayed = true;
    playSound(SND_MAZE_END);
  }

  if (!pacmanGone)
  {
    for (uint8_t i = 0; i < 3; i++)
      if (PACMAN_DOT_X[i] > pacmanX)
        drawSprite8x8(PACMAN_DOT_X[i], dot_8x8);
    uint8_t frameIndex = (millis() / PACMAN_FRAME_MS) % 4;
    drawSprite8x8(pacmanX, pacmanFrames[frameIndex]);
  }
  if (!ghostGone)
    drawGhostSprite(ghostX);

  if (textStarted)
  {
    // Keep drawing at the resting position (progress clamped to 1) once the
    // text arrives, even if the ghost is still finishing its own exit -
    // otherwise the text would vanish for that gap rather than holding in
    // place while it waits.
    float progress = (float)textElapsed / PACMAN_TEXT_MS;
    if (progress > 1.0f) progress = 1.0f;
    drawDraggedText(progress, true);
  }

  matrix.show();

  if (ghostGone && textDone)
  {
    setDisplayText(rollFinalSmall, rollFinalBig);
    displayState = STATE_DISPLAY;
  }
  return false;
}

// Space Invaders: real sprite data cropped pixel-for-pixel from the original
// arcade ROM graphics (via the "Game Graphics and Color Overlays" sheet on
// spriters-resource.com's Space Invaders page), not redrawn - same approach
// as the Pac-Man sprites. All three enemy sizes happen to already fill the
// full 8px height with no cropping needed, unlike Robotron. Each has the
// game's original 2-frame "legs open/closed" march animation.
const uint8_t PROGMEM invaderSmallA[] = { 0x18, 0x3c, 0x7e, 0xdb, 0xff, 0x24, 0x5a, 0xa5 };
const uint8_t PROGMEM invaderSmallB[] = { 0x18, 0x3c, 0x7e, 0xdb, 0xff, 0x5a, 0x81, 0x42 };
const uint8_t PROGMEM invaderMidA[]   = { 0x20, 0x80, 0x91, 0x20, 0xbf, 0xa0, 0xee, 0xe0, 0xff, 0xe0, 0x7f, 0xc0, 0x20, 0x80, 0x40, 0x40 };
const uint8_t PROGMEM invaderMidB[]   = { 0x20, 0x80, 0x11, 0x00, 0x3f, 0x80, 0x6e, 0xc0, 0xff, 0xe0, 0xbf, 0xa0, 0xa0, 0xa0, 0x1b, 0x00 };
const uint8_t PROGMEM invaderLargeA[] = { 0x0f, 0x00, 0x7f, 0xe0, 0xff, 0xf0, 0xe6, 0x70, 0xff, 0xf0, 0x19, 0x80, 0x36, 0xc0, 0xc0, 0x30 };
const uint8_t PROGMEM invaderLargeB[] = { 0x0f, 0x00, 0x7f, 0xe0, 0xff, 0xf0, 0xe6, 0x70, 0xff, 0xf0, 0x39, 0xc0, 0x66, 0x60, 0x30, 0xc0 };

// Two sprites (not all three) back to back with a 1px gap - dropped the
// small one to cut how many pixels are lit at once during the moment the
// whole formation is fully on screen, which was triggering the same
// current-related pixel corruption seen elsewhere (a stray lit pixel
// completely disconnected from anything the formation itself draws).
struct InvaderSprite { const uint8_t *frameA; const uint8_t *frameB; uint8_t width; };
const InvaderSprite invaderFormation[2] = {
  { invaderLargeA, invaderLargeB, 12 },
  { invaderMidA,   invaderMidB,   11 },
};
const int16_t INVADERS_FORMATION_WIDTH = 12 + 1 + 11; // = 24
// 45ms/px (not the global 30ms redraw interval itself) so a 1px step has
// slack to land within - at 30, every single redraw had to land exactly on
// time with zero room for jitter, and any hiccup showed up as a stutter.
// Also matches the blind text's own rate below, so the hand-off reads as
// one continuous motion.
const uint16_t INVADERS_SPEED_MS = 45;   // ms per pixel of travel
const uint16_t INVADERS_STEP_MS = 300;   // ms between marching-leg frame swaps
const int16_t INVADERS_TEXT_LEAD_PX = 16; // start the text this many px before the formation fully exits

// Self-handles the blind-text hand-off exactly like stepCelebrationPacman()
// does, for the same reason: the text needs to start before the formation
// has fully cleared (tight follow) and travel at this scene's own px/ms
// rate rather than a separate fixed duration, or the two motions visibly
// mismatch. Always returns false; sets STATE_DISPLAY itself when both the
// formation and the text are done.
bool stepCelebrationInvaders(unsigned long elapsed)
{
  int16_t formationX = -INVADERS_FORMATION_WIDTH + (int16_t)(elapsed / INVADERS_SPEED_MS);
  bool formationGone = formationX > MATRIX_WIDTH;

  const unsigned long INVADERS_TEXT_MS = (unsigned long)MATRIX_WIDTH * INVADERS_SPEED_MS;
  unsigned long textStartElapsed = (unsigned long)(MATRIX_WIDTH - INVADERS_TEXT_LEAD_PX + INVADERS_FORMATION_WIDTH) * INVADERS_SPEED_MS;
  bool textStarted = elapsed >= textStartElapsed;
  unsigned long textElapsed = textStarted ? elapsed - textStartElapsed : 0;
  bool textDone = textStarted && textElapsed >= INVADERS_TEXT_MS;

  matrix.fillScreen(0);

  if (!formationGone)
  {
    uint16_t invaderColor = matrix.Color(0, 255, 70);
    bool frameB = (elapsed / INVADERS_STEP_MS) % 2 == 1;
    int16_t x = formationX;
    for (uint8_t i = 0; i < 2; i++)
    {
      const InvaderSprite &s = invaderFormation[i];
      matrix.drawBitmap(x, 0, frameB ? s.frameB : s.frameA, s.width, 8, invaderColor);
      x += s.width + 1;
    }
  }

  if (textStarted)
  {
    // Hold at the resting position once fully arrived, rather than vanish,
    // in case it finishes before the formation's own tail is done.
    float progress = (float)textElapsed / INVADERS_TEXT_MS;
    if (progress > 1.0f) progress = 1.0f;
    drawDraggedText(progress, true);
  }

  matrix.show();

  if (formationGone && textDone)
  {
    setDisplayText(rollFinalSmall, rollFinalBig);
    displayState = STATE_DISPLAY;
  }
  return false;
}

// Asteroids: the ship and the UFO, both crossing together (ship leading,
// UFO trailing behind, same pairing style as Pac-Man + ghost). Asteroids
// was a vector game with no ROM sprite bitmaps to crop the way Pac-Man's
// or the invaders' were, so these are hand-plotted to match the real
// vector shapes' proportions (a nose-to-tail triangle for the ship; a
// hexagonal hull with a domed cabin for the UFO), traced from an actual
// gameplay screenshot rather than invented from scratch.
const uint8_t SHIP_WIDTH = 8;
const uint8_t PROGMEM shipSprite[] = { 0x00, 0x80, 0xe0, 0xfc, 0xff, 0xfc, 0xe0, 0x80 };
const uint8_t UFO_WIDTH = 14;
const uint8_t PROGMEM ufoSprite[] = {
  0x00, 0x00, 0x07, 0x80, 0x07, 0x80, 0x1f, 0xe0, 0x3f, 0xf0, 0xff, 0xfc, 0x3f, 0xf0, 0x1f, 0xe0,
};

// 1 bit per pixel, MSB first, rows padded to whole bytes (Adafruit GFX
// drawBitmap() format). These were once declared uint16_t[], which stored
// each row byte as two bytes and made drawBitmap() read every other row as
// blank: the "thin lines" look that kept Asteroids out of the rotation.
void drawMonoSprite(int16_t x, const uint8_t *bitmap, uint8_t w, uint16_t color)
{
  matrix.drawBitmap(x, 0, bitmap, w, 8, color);
}

const uint16_t ASTEROIDS_SPEED_MS = 45; // matches the blind text's rate, same as other celebrations
const int16_t ASTEROIDS_UFO_OFFSET = 14; // how far behind the ship the UFO trails
const int16_t ASTEROIDS_TEXT_LEAD_PX = 16;

bool stepCelebrationAsteroids(unsigned long elapsed)
{
  int16_t shipX = -SHIP_WIDTH + (int16_t)(elapsed / ASTEROIDS_SPEED_MS);
  int16_t ufoX = shipX - ASTEROIDS_UFO_OFFSET;
  bool shipGone = shipX > MATRIX_WIDTH;
  bool ufoGone = ufoX > MATRIX_WIDTH;

  const unsigned long ASTEROIDS_TEXT_MS = (unsigned long)MATRIX_WIDTH * ASTEROIDS_SPEED_MS;
  unsigned long textStartElapsed = (unsigned long)(MATRIX_WIDTH - ASTEROIDS_TEXT_LEAD_PX + SHIP_WIDTH) * ASTEROIDS_SPEED_MS;
  bool textStarted = elapsed >= textStartElapsed;
  unsigned long textElapsed = textStarted ? elapsed - textStartElapsed : 0;
  bool textDone = textStarted && textElapsed >= ASTEROIDS_TEXT_MS;

  matrix.fillScreen(0);

  if (!shipGone)
    drawMonoSprite(shipX, shipSprite, SHIP_WIDTH, matrix.Color(255, 255, 255));
  if (!ufoGone)
    drawMonoSprite(ufoX, ufoSprite, UFO_WIDTH, matrix.Color(150, 255, 150));

  if (textStarted)
  {
    float progress = (float)textElapsed / ASTEROIDS_TEXT_MS;
    if (progress > 1.0f) progress = 1.0f;
    drawDraggedText(progress, true);
  }

  matrix.show();

  if (ufoGone && textDone)
  {
    setDisplayText(rollFinalSmall, rollFinalBig);
    displayState = STATE_DISPLAY;
  }
  return false;
}

// Centipede: one full-height row - a red-eyed head leading a chain of
// chunky green segments, legs wiggling - crawls right to left, eating the
// few mushrooms (green caps, red outline) in its path as it reaches them
// (not what the arcade's does, but crawling over them read wrong). The
// new value follows it in from the right (the one scene that runs this
// way). Hand-plotted (see tools/sprite_art.py); replaces the earlier 16x8
// ROM-crop segment pair, whose spindly legs didn't read at this size.
const uint8_t CENT_W = 6, CENT_H = 8, MUSHROOM_W = 5, MUSHROOM_H = 5;
// 6x8
const uint16_t PROGMEM centBodyASprite[] = {
  0x0000, 0x94b2, 0x0000, 0x0000, 0x94b2, 0x0000,
  0x0000, 0x0000, 0x0725, 0x0725, 0x0000, 0x0000,
  0x0000, 0x0725, 0x0725, 0x0725, 0x0725, 0x0000,
  0x0725, 0x0725, 0x0725, 0x0725, 0x0725, 0x0725,
  0x0725, 0x0725, 0x0725, 0x0725, 0x0725, 0x0725,
  0x0000, 0x0725, 0x0725, 0x0725, 0x0725, 0x0000,
  0x0000, 0x0000, 0x0725, 0x0725, 0x0000, 0x0000,
  0x0000, 0x94b2, 0x0000, 0x0000, 0x94b2, 0x0000,
};
// 6x8
const uint16_t PROGMEM centBodyBSprite[] = {
  0x94b2, 0x0000, 0x0000, 0x0000, 0x0000, 0x94b2,
  0x0000, 0x0000, 0x0725, 0x0725, 0x0000, 0x0000,
  0x0000, 0x0725, 0x0725, 0x0725, 0x0725, 0x0000,
  0x0725, 0x0725, 0x0725, 0x0725, 0x0725, 0x0725,
  0x0725, 0x0725, 0x0725, 0x0725, 0x0725, 0x0725,
  0x0000, 0x0725, 0x0725, 0x0725, 0x0725, 0x0000,
  0x0000, 0x0000, 0x0725, 0x0725, 0x0000, 0x0000,
  0x94b2, 0x0000, 0x0000, 0x0000, 0x0000, 0x94b2,
};
// 6x8
const uint16_t PROGMEM centHeadASprite[] = {
  0x0000, 0x94b2, 0x0000, 0x0000, 0x94b2, 0x0000,
  0x0000, 0x0000, 0x0725, 0x0725, 0x0000, 0x0000,
  0x0000, 0xe000, 0x0725, 0x0725, 0x0725, 0x0000,
  0xe000, 0x0725, 0x0725, 0x0725, 0x0725, 0x0725,
  0xe000, 0x0725, 0x0725, 0x0725, 0x0725, 0x0725,
  0x0000, 0xe000, 0x0725, 0x0725, 0x0725, 0x0000,
  0x0000, 0x0000, 0x0725, 0x0725, 0x0000, 0x0000,
  0x0000, 0x94b2, 0x0000, 0x0000, 0x94b2, 0x0000,
};
// 6x8
const uint16_t PROGMEM centHeadBSprite[] = {
  0x94b2, 0x0000, 0x0000, 0x0000, 0x0000, 0x94b2,
  0x0000, 0x0000, 0x0725, 0x0725, 0x0000, 0x0000,
  0x0000, 0xe000, 0x0725, 0x0725, 0x0725, 0x0000,
  0xe000, 0x0725, 0x0725, 0x0725, 0x0725, 0x0725,
  0xe000, 0x0725, 0x0725, 0x0725, 0x0725, 0x0725,
  0x0000, 0xe000, 0x0725, 0x0725, 0x0725, 0x0000,
  0x0000, 0x0000, 0x0725, 0x0725, 0x0000, 0x0000,
  0x94b2, 0x0000, 0x0000, 0x0000, 0x0000, 0x94b2,
};
// 5x5
const uint16_t PROGMEM mushroomSprite[] = {
  0x0000, 0xe000, 0xe000, 0xe000, 0x0000,
  0xe000, 0x0725, 0x0725, 0x0725, 0xe000,
  0xe000, 0xe000, 0xe000, 0xe000, 0xe000,
  0x0000, 0xe000, 0x0725, 0xe000, 0x0000,
  0x0000, 0xe000, 0xe000, 0xe000, 0x0000,
};
const uint8_t CENT_SEGS = 9;               // head + 8 body segments, touching point to point
const uint16_t CENT_MS_PER_PX = 25;
const uint16_t CENT_LEG_MS = 120;          // leg wiggle rate
const int16_t CENT_MUSHROOM_X[3] = {5, 18, 31};
const int16_t CENT_MUSHROOM_Y = 2;
const int16_t CENT_CHAIN_W = CENT_SEGS * CENT_W;
const int16_t CENT_TEXT_LEAD_PX = 16;      // text starts when the tail's right edge is this far in
const unsigned long CENT_TEXT_START_MS =
    (unsigned long)(MATRIX_WIDTH + CENT_CHAIN_W - (MATRIX_WIDTH - CENT_TEXT_LEAD_PX)) * CENT_MS_PER_PX;

bool stepCelebrationCentipede(unsigned long elapsed)
{
  int16_t headX = MATRIX_WIDTH - (int16_t)(elapsed / CENT_MS_PER_PX);
  bool centipedeGone = headX + CENT_CHAIN_W <= 0;

  matrix.fillScreen(0);

  // Text progress, and the mushrooms fading out under it.
  float textProgress = 0.0f;
  if (elapsed >= CENT_TEXT_START_MS)
  {
    textProgress = (float)(elapsed - CENT_TEXT_START_MS) / ((unsigned long)MATRIX_WIDTH * CENT_MS_PER_PX);
    if (textProgress > 1.0f) textProgress = 1.0f;
  }
  // The head eats each mushroom as it reaches it (headX <= the mushroom's
  // x) - it disappears for good. tools/sfx_synth.py plays a crunch at the
  // same moments, (MATRIX_WIDTH - CENT_MUSHROOM_X[m]) * CENT_MS_PER_PX.
  if (textProgress < 1.0f)
    for (uint8_t m = 0; m < 3; m++)
    {
      if (headX <= CENT_MUSHROOM_X[m])
        continue; // eaten
      for (uint8_t row = 0; row < MUSHROOM_H; row++)
        for (uint8_t col = 0; col < MUSHROOM_W; col++)
        {
          uint16_t c = pgm_read_word(&mushroomSprite[row * MUSHROOM_W + col]);
          if (c)
            matrix.drawPixel(CENT_MUSHROOM_X[m] + col, CENT_MUSHROOM_Y + row, scaleColor565(c, 1.0f - textProgress));
        }
    }

  // The chain (drawn after the mushrooms, so it covers one as it eats it).
  if (!centipedeGone)
  {
    bool legsB = (elapsed / CENT_LEG_MS) % 2;
    for (uint8_t k = 0; k < CENT_SEGS; k++)
    {
      int16_t x = headX + k * CENT_W;
      if (x >= MATRIX_WIDTH || x <= -CENT_W)
        continue;
      bool b = legsB ^ (k % 2); // neighbors' legs out of step, so it ripples
      const uint16_t *frame = (k == 0) ? (b ? centHeadBSprite : centHeadASprite)
                                       : (b ? centBodyBSprite : centBodyASprite);
      drawSprite565(x, 0, frame, CENT_W, CENT_H);
    }
  }

  if (elapsed >= CENT_TEXT_START_MS)
    drawDraggedText(textProgress, false); // in from the right, behind the tail
  matrix.show();

  if (centipedeGone && textProgress >= 1.0f)
    finishCelebration();
  return false;
}

// Robotron: the Brain enemy rises bottom-to-top through the matrix - see
// stepRiseCelebration() above.
const uint16_t *const brainFrames[1] = { brainSprite };
const RisingSprite brainMembers[1] = { { brainFrames, 1, BRAIN_WIDTH, BRAIN_HEIGHT } };
const int16_t BRAIN_GROUP_X = (MATRIX_WIDTH - BRAIN_WIDTH) / 2;
const uint16_t ROBOTRON_TEXT_EXIT_MS = 450;
const uint16_t ROBOTRON_RISE_MS = (MATRIX_HEIGHT + BRAIN_HEIGHT) * 100; // ~100ms/px, same rate as the Family/Grunts rise
const uint16_t ROBOTRON_TEXT_FADE_MS = 500;

bool stepCelebrationRobotron(unsigned long elapsed)
{
  stepRiseCelebration(elapsed, brainMembers, 1, BRAIN_GROUP_X, 0, ROBOTRON_TEXT_EXIT_MS, ROBOTRON_RISE_MS, ROBOTRON_TEXT_FADE_MS);
  return false;
}

// Robotron Family: Mommy, Daddy and Mikey - the family unit the whole game
// is about rescuing. Cropped pixel-for-pixel from the actual arcade ROM
// sprite sheet ("Human Family" on The Spriters Resource,
// spriters-resource.com/arcade/robotron2084/asset/173042), at each
// character's own native size - like the Grunt below, this supersedes an
// earlier hand-transcription from a fan-made 3D-printed voxel photo.
// Checking the two against each other was worthwhile: Mikey's photo-derived
// shape turned out pixel-identical to the ROM crop, but Mommy's silhouette
// and Daddy's width were both off, and Daddy's briefcase - present in every
// single frame of his ROM animation - had been mistaken for unrelated
// background clutter and dropped entirely from the photo version. Colors
// below are also now the exact ROM values rather than photo-under-indoor-
// lighting estimates. Each character gets a real 3-frame walk cycle too -
// the sheet lays out three near-identical poses per character differing
// only below the waist (everything from the head down to the hips is
// pixel-identical across all three; only legs/feet move), which is exactly
// a stand + two alternating strides, so frame0/1/2 below are that cycle
// rather than three redundant crops. Every other celebration crosses
// left-to-right; this one leans into being taller than it is wide by moving
// vertically instead - the old blind text scrolls up and off, the family
// rises bottom-to-top through the matrix as a group, walking in place as
// they go (feet aligned on one baseline - Mikey is shorter, so he hangs
// from the same line his parents' feet do rather than lining up at the
// head), then the new blind text fades in in place rather than dragging in
// from an edge.
const uint16_t FAM_YELLOW = 0xFFE0;
const uint16_t FAM_ORANGE = 0xFA20;
const uint16_t FAM_PINK   = 0xF81F;
const uint16_t FAM_GREEN  = 0x07E0;
const uint16_t FAM_WHITE  = 0xFFFF;
const uint16_t FAM_RED    = 0xF800;
const uint16_t FAM_BLUE   = 0x001F;
const uint16_t FAM_GRAY   = 0x9CD5; // Daddy's briefcase/collar accent only
#define F_ 0x0000 // transparent - background is already black

const uint8_t MOMMY_W = 7, MOMMY_H = 13;
const uint16_t PROGMEM mommyFrame0[MOMMY_W * MOMMY_H] = {
  F_,         F_,         FAM_YELLOW, FAM_YELLOW, FAM_YELLOW, F_,         F_,
  F_,         FAM_YELLOW, FAM_ORANGE, FAM_ORANGE, FAM_ORANGE, FAM_YELLOW, F_,
  F_,         FAM_YELLOW, FAM_GREEN,  FAM_ORANGE, FAM_GREEN,  FAM_YELLOW, F_,
  FAM_YELLOW, FAM_YELLOW, FAM_ORANGE, FAM_ORANGE, FAM_ORANGE, FAM_YELLOW, FAM_YELLOW,
  FAM_PINK,   FAM_PINK,   FAM_PINK,   FAM_PINK,   FAM_PINK,   FAM_PINK,   FAM_PINK,
  FAM_ORANGE, F_,         FAM_PINK,   FAM_PINK,   FAM_PINK,   F_,         FAM_ORANGE,
  FAM_ORANGE, F_,         F_,         FAM_PINK,   F_,         F_,         FAM_ORANGE,
  FAM_WHITE,  F_,         FAM_PINK,   FAM_PINK,   FAM_PINK,   F_,         FAM_WHITE,
  FAM_GREEN,  FAM_PINK,   FAM_PINK,   FAM_PINK,   FAM_PINK,   FAM_PINK,   F_,
  FAM_GREEN,  F_,         FAM_WHITE,  F_,         FAM_WHITE,  F_,         F_,
  F_,         F_,         FAM_WHITE,  F_,         FAM_WHITE,  F_,         F_,
  F_,         F_,         FAM_WHITE,  F_,         FAM_WHITE,  F_,         F_,
  F_,         FAM_PINK,   FAM_PINK,   F_,         FAM_PINK,   FAM_PINK,   F_,
};
const uint16_t PROGMEM mommyFrame1[MOMMY_W * MOMMY_H] = {
  F_,         F_,         FAM_YELLOW, FAM_YELLOW, FAM_YELLOW, F_,         F_,
  F_,         FAM_YELLOW, FAM_ORANGE, FAM_ORANGE, FAM_ORANGE, FAM_YELLOW, F_,
  F_,         FAM_YELLOW, FAM_GREEN,  FAM_ORANGE, FAM_GREEN,  FAM_YELLOW, F_,
  FAM_YELLOW, FAM_YELLOW, FAM_ORANGE, FAM_ORANGE, FAM_ORANGE, FAM_YELLOW, FAM_YELLOW,
  FAM_PINK,   FAM_PINK,   FAM_PINK,   FAM_PINK,   FAM_PINK,   FAM_PINK,   FAM_PINK,
  FAM_ORANGE, F_,         FAM_PINK,   FAM_PINK,   FAM_PINK,   F_,         FAM_ORANGE,
  FAM_WHITE,  F_,         F_,         FAM_PINK,   F_,         F_,         FAM_ORANGE,
  FAM_GREEN,  F_,         FAM_PINK,   FAM_PINK,   FAM_PINK,   F_,         FAM_WHITE,
  FAM_GREEN,  FAM_PINK,   FAM_PINK,   FAM_PINK,   FAM_PINK,   FAM_PINK,   F_,
  F_,         F_,         FAM_WHITE,  F_,         FAM_WHITE,  F_,         F_,
  F_,         F_,         FAM_WHITE,  F_,         FAM_WHITE,  F_,         F_,
  F_,         F_,         FAM_WHITE,  F_,         FAM_PINK,   FAM_PINK,   F_,
  F_,         F_,         FAM_PINK,   F_,         F_,         F_,         F_,
};
const uint16_t PROGMEM mommyFrame2[MOMMY_W * MOMMY_H] = {
  F_,         F_,         FAM_YELLOW, FAM_YELLOW, FAM_YELLOW, F_,         F_,
  F_,         FAM_YELLOW, FAM_ORANGE, FAM_ORANGE, FAM_ORANGE, FAM_YELLOW, F_,
  F_,         FAM_YELLOW, FAM_GREEN,  FAM_ORANGE, FAM_GREEN,  FAM_YELLOW, F_,
  FAM_YELLOW, FAM_YELLOW, FAM_ORANGE, FAM_ORANGE, FAM_ORANGE, FAM_YELLOW, FAM_YELLOW,
  FAM_PINK,   FAM_PINK,   FAM_PINK,   FAM_PINK,   FAM_PINK,   FAM_PINK,   FAM_PINK,
  FAM_ORANGE, F_,         FAM_PINK,   FAM_PINK,   FAM_PINK,   F_,         FAM_ORANGE,
  FAM_ORANGE, F_,         F_,         FAM_PINK,   F_,         F_,         FAM_WHITE,
  FAM_WHITE,  F_,         FAM_PINK,   FAM_PINK,   FAM_PINK,   F_,         F_,
  FAM_GREEN,  FAM_PINK,   FAM_PINK,   FAM_PINK,   FAM_PINK,   FAM_PINK,   F_,
  FAM_GREEN,  F_,         FAM_WHITE,  F_,         FAM_WHITE,  F_,         F_,
  F_,         F_,         FAM_WHITE,  F_,         FAM_WHITE,  F_,         F_,
  F_,         FAM_PINK,   FAM_PINK,   F_,         FAM_WHITE,  F_,         F_,
  F_,         F_,         F_,         F_,         FAM_PINK,   F_,         F_,
};
const uint16_t *const mommyFrames[3] = { mommyFrame0, mommyFrame1, mommyFrame2 };

const uint8_t DADDY_W = 8, DADDY_H = 12;
const uint16_t PROGMEM daddyFrame0[DADDY_W * DADDY_H] = {
  F_,         F_,         FAM_ORANGE, FAM_ORANGE, FAM_ORANGE, F_,         F_,         F_,
  F_,         F_,         FAM_WHITE,  FAM_ORANGE, FAM_WHITE,  F_,         F_,         F_,
  F_,         F_,         FAM_ORANGE, FAM_ORANGE, FAM_ORANGE, F_,         F_,         F_,
  FAM_BLUE,   FAM_BLUE,   FAM_GRAY,   FAM_RED,    FAM_GRAY,   FAM_BLUE,   FAM_BLUE,   F_,
  FAM_BLUE,   FAM_BLUE,   FAM_BLUE,   FAM_RED,    FAM_BLUE,   FAM_BLUE,   FAM_BLUE,   F_,
  FAM_BLUE,   F_,         FAM_BLUE,   FAM_RED,    FAM_BLUE,   F_,         FAM_BLUE,   F_,
  FAM_BLUE,   F_,         FAM_BLUE,   FAM_RED,    FAM_BLUE,   F_,         FAM_BLUE,   F_,
  FAM_ORANGE, F_,         FAM_BLUE,   FAM_BLUE,   FAM_BLUE,   F_,         FAM_ORANGE, F_,
  F_,         F_,         FAM_BLUE,   F_,         FAM_BLUE,   F_,         FAM_GRAY,   FAM_GRAY,
  F_,         F_,         FAM_BLUE,   F_,         FAM_BLUE,   F_,         FAM_GRAY,   FAM_GRAY,
  F_,         F_,         FAM_BLUE,   F_,         FAM_BLUE,   F_,         FAM_GRAY,   FAM_GRAY,
  F_,         FAM_ORANGE, FAM_ORANGE, F_,         FAM_ORANGE, FAM_ORANGE, F_,         F_,
};
const uint16_t PROGMEM daddyFrame1[DADDY_W * DADDY_H] = {
  F_,         F_,         FAM_ORANGE, FAM_ORANGE, FAM_ORANGE, F_,         F_,         F_,
  F_,         F_,         FAM_WHITE,  FAM_ORANGE, FAM_WHITE,  F_,         F_,         F_,
  F_,         F_,         FAM_ORANGE, FAM_ORANGE, FAM_ORANGE, F_,         F_,         F_,
  FAM_BLUE,   FAM_BLUE,   FAM_GRAY,   FAM_RED,    FAM_GRAY,   FAM_BLUE,   FAM_BLUE,   F_,
  FAM_BLUE,   FAM_BLUE,   FAM_BLUE,   FAM_RED,    FAM_BLUE,   FAM_BLUE,   FAM_BLUE,   F_,
  FAM_BLUE,   F_,         FAM_BLUE,   FAM_RED,    FAM_BLUE,   F_,         FAM_BLUE,   F_,
  FAM_ORANGE, F_,         FAM_BLUE,   FAM_RED,    FAM_BLUE,   F_,         FAM_BLUE,   F_,
  F_,         F_,         FAM_BLUE,   FAM_BLUE,   FAM_BLUE,   F_,         FAM_ORANGE, F_,
  F_,         F_,         FAM_BLUE,   F_,         FAM_BLUE,   F_,         FAM_GRAY,   FAM_GRAY,
  F_,         F_,         FAM_BLUE,   F_,         FAM_BLUE,   F_,         FAM_GRAY,   FAM_GRAY,
  F_,         F_,         FAM_BLUE,   F_,         FAM_ORANGE, FAM_ORANGE, FAM_GRAY,   FAM_GRAY,
  F_,         F_,         FAM_ORANGE, F_,         F_,         F_,         F_,         F_,
};
const uint16_t PROGMEM daddyFrame2[DADDY_W * DADDY_H] = {
  F_,         F_,         FAM_ORANGE, FAM_ORANGE, FAM_ORANGE, F_,         F_,         F_,
  F_,         F_,         FAM_WHITE,  FAM_ORANGE, FAM_WHITE,  F_,         F_,         F_,
  F_,         F_,         FAM_ORANGE, FAM_ORANGE, FAM_ORANGE, F_,         F_,         F_,
  FAM_BLUE,   FAM_BLUE,   FAM_GRAY,   FAM_RED,    FAM_GRAY,   FAM_BLUE,   FAM_BLUE,   F_,
  FAM_BLUE,   FAM_BLUE,   FAM_BLUE,   FAM_RED,    FAM_BLUE,   FAM_BLUE,   FAM_BLUE,   F_,
  FAM_BLUE,   F_,         FAM_BLUE,   FAM_RED,    FAM_BLUE,   F_,         FAM_BLUE,   F_,
  FAM_BLUE,   F_,         FAM_BLUE,   FAM_RED,    FAM_BLUE,   F_,         FAM_ORANGE, F_,
  FAM_ORANGE, F_,         FAM_BLUE,   FAM_BLUE,   FAM_BLUE,   F_,         FAM_GRAY,   FAM_GRAY,
  F_,         F_,         FAM_BLUE,   F_,         FAM_BLUE,   F_,         FAM_GRAY,   FAM_GRAY,
  F_,         F_,         FAM_BLUE,   F_,         FAM_BLUE,   F_,         F_,         F_,
  F_,         FAM_ORANGE, FAM_ORANGE, F_,         FAM_BLUE,   F_,         F_,         F_,
  F_,         F_,         F_,         F_,         FAM_ORANGE, F_,         F_,         F_,
};
const uint16_t *const daddyFrames[3] = { daddyFrame0, daddyFrame1, daddyFrame2 };

const uint8_t MIKEY_W = 5, MIKEY_H = 10; // photo-derived shape confirmed pixel-identical to the ROM crop - unchanged
const uint16_t PROGMEM mikeyFrame0[MIKEY_W * MIKEY_H] = {
  F_,        FAM_ORANGE, FAM_ORANGE, FAM_ORANGE, F_,
  F_,        FAM_WHITE,  FAM_ORANGE, FAM_WHITE,  F_,
  F_,        FAM_ORANGE, FAM_WHITE,  FAM_ORANGE, F_,
  F_,        F_,         FAM_ORANGE, F_,         F_,
  FAM_RED,   FAM_RED,    FAM_RED,    FAM_RED,    FAM_RED,
  FAM_WHITE, FAM_RED,    FAM_RED,    FAM_RED,    FAM_WHITE,
  FAM_WHITE, FAM_RED,    FAM_RED,    FAM_RED,    FAM_WHITE,
  F_,        FAM_RED,    F_,         FAM_RED,    F_,
  F_,        FAM_RED,    F_,         FAM_RED,    F_,
  FAM_WHITE, FAM_WHITE,  F_,         FAM_WHITE,  FAM_WHITE,
};
const uint16_t PROGMEM mikeyFrame1[MIKEY_W * MIKEY_H] = {
  F_,        FAM_ORANGE, FAM_ORANGE, FAM_ORANGE, F_,
  F_,        FAM_WHITE,  FAM_ORANGE, FAM_WHITE,  F_,
  F_,        FAM_ORANGE, FAM_WHITE,  FAM_ORANGE, F_,
  F_,        F_,         FAM_ORANGE, F_,         F_,
  FAM_WHITE, FAM_RED,    FAM_RED,    FAM_RED,    FAM_RED,
  FAM_WHITE, FAM_RED,    FAM_RED,    FAM_RED,    FAM_WHITE,
  F_,        FAM_RED,    FAM_RED,    FAM_RED,    FAM_WHITE,
  F_,        FAM_RED,    F_,         FAM_RED,    F_,
  F_,        FAM_RED,    F_,         FAM_WHITE,  FAM_WHITE,
  F_,        FAM_RED,    F_,         F_,         F_,
};
const uint16_t PROGMEM mikeyFrame2[MIKEY_W * MIKEY_H] = {
  F_,        FAM_ORANGE, FAM_ORANGE, FAM_ORANGE, F_,
  F_,        FAM_WHITE,  FAM_ORANGE, FAM_WHITE,  F_,
  F_,        FAM_ORANGE, FAM_WHITE,  FAM_ORANGE, F_,
  F_,        F_,         FAM_ORANGE, F_,         F_,
  FAM_RED,   FAM_RED,    FAM_RED,    FAM_RED,    FAM_WHITE,
  FAM_WHITE, FAM_RED,    FAM_RED,    FAM_RED,    FAM_WHITE,
  FAM_WHITE, FAM_RED,    FAM_RED,    FAM_RED,    F_,
  F_,        FAM_RED,    F_,         FAM_RED,    F_,
  FAM_WHITE, FAM_WHITE,  F_,         FAM_RED,    F_,
  F_,        F_,         F_,         FAM_RED,    F_,
};
const uint16_t *const mikeyFrames[3] = { mikeyFrame0, mikeyFrame1, mikeyFrame2 };
#undef F_

const uint8_t FAMILY_COUNT = 3;
const RisingSprite familyMembers[FAMILY_COUNT] = {
  { mommyFrames, 3, MOMMY_W, MOMMY_H },
  { daddyFrames, 3, DADDY_W, DADDY_H },
  { mikeyFrames, 3, MIKEY_W, MIKEY_H },
};
const uint8_t FAMILY_GAP = 2;
const int16_t FAMILY_GROUP_WIDTH = MOMMY_W + FAMILY_GAP + DADDY_W + FAMILY_GAP + MIKEY_W; // 24 of the matrix's 40
const int16_t FAMILY_GROUP_X = (MATRIX_WIDTH - FAMILY_GROUP_WIDTH) / 2;
const uint16_t FAMILY_TEXT_EXIT_MS = 450;
const uint16_t FAMILY_RISE_MS = 2000; // longer than the crossing celebrations - these sprites are taller and have farther to travel
const uint16_t FAMILY_TEXT_FADE_MS = 500;

bool stepCelebrationRobotronFamily(unsigned long elapsed)
{
  stepRiseCelebration(elapsed, familyMembers, FAMILY_COUNT, FAMILY_GROUP_X, FAMILY_GAP,
                       FAMILY_TEXT_EXIT_MS, FAMILY_RISE_MS, FAMILY_TEXT_FADE_MS);
  return false;
}

// Q*bert: cropped pixel-for-pixel from the arcade General Sprites sheet on
// spriters-resource.com at its native 15x14 size - rises bottom-to-top like
// the Brain above (see stepRiseCelebration()).
const uint8_t QBERT_WIDTH = 15;
const uint8_t QBERT_HEIGHT = 14;
const uint16_t PROGMEM qbertSprite[] = {
  0x0000, 0x0000, 0x0000, 0x0000, 0xeaa0, 0xeaa0, 0xeaa0, 0xeaa0, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
  0x0000, 0x0000, 0xeaa0, 0xeaa0, 0xeaa0, 0xe884, 0xe884, 0xe884, 0xe884, 0xe884, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
  0x0000, 0xe884, 0xe884, 0xeaa0, 0xe884, 0x0001, 0x0001, 0xe884, 0x0001, 0x0001, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
  0xe884, 0xe884, 0xeaa0, 0xeaa0, 0xe884, 0xffff, 0x0001, 0xe884, 0xffff, 0x0001, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
  0xe884, 0xe884, 0xe884, 0xeaa0, 0xe884, 0xe884, 0xe884, 0xe884, 0xe884, 0xe884, 0xfba0, 0x0000, 0x0000, 0x0000, 0x0000,
  0xe884, 0xe884, 0xeaa0, 0xeaa0, 0xeaa0, 0xe884, 0xe884, 0xeaa0, 0xeaa0, 0xeaa0, 0xeaa0, 0xfba0, 0xfba0, 0x0000, 0x0000,
  0xe884, 0xe884, 0xe884, 0xeaa0, 0xeaa0, 0xeaa0, 0xeaa0, 0xeaa0, 0xeaa0, 0xeaa0, 0xeaa0, 0xeaa0, 0xeaa0, 0xfba0, 0x0000,
  0xe884, 0xe884, 0xeaa0, 0xe884, 0xeaa0, 0xe884, 0xeaa0, 0xe884, 0xeaa0, 0xe884, 0xe884, 0xe884, 0xeaa0, 0xeaa0, 0xfba0,
  0x0000, 0xe884, 0xe884, 0xe884, 0xe884, 0xe884, 0xeaa0, 0xe884, 0xe884, 0x0000, 0xe884, 0xe884, 0x0001, 0x0001, 0xeaa0,
  0x0000, 0x0000, 0xe884, 0xe884, 0xe884, 0xe884, 0xe884, 0xe884, 0x0000, 0x0000, 0x0000, 0xe884, 0x0001, 0x0001, 0xe884,
  0x0000, 0x0000, 0x0000, 0xe884, 0xe884, 0xe884, 0xe884, 0xe884, 0x0000, 0x0000, 0x0000, 0x0000, 0xe884, 0xe884, 0x0000,
  0x0000, 0x0000, 0x0000, 0x0000, 0xe884, 0x0000, 0x0000, 0xe884, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
  0x0000, 0x0000, 0xeaa0, 0xeaa0, 0xeaa0, 0x0000, 0x0000, 0xe884, 0xeaa0, 0xeaa0, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
  0x0000, 0x0000, 0x0000, 0xe884, 0xeaa0, 0xfba0, 0xfba0, 0x0000, 0x0000, 0xe884, 0xeaa0, 0xfba0, 0x0000, 0x0000, 0x0000,
};

const uint16_t *const qbertFrames[1] = { qbertSprite };
const RisingSprite qbertMembers[1] = { { qbertFrames, 1, QBERT_WIDTH, QBERT_HEIGHT } };
const int16_t QBERT_GROUP_X = (MATRIX_WIDTH - QBERT_WIDTH) / 2;
const uint16_t QBERT_TEXT_EXIT_MS = 450;
const uint16_t QBERT_RISE_MS = (MATRIX_HEIGHT + QBERT_HEIGHT) * 100;
const uint16_t QBERT_TEXT_FADE_MS = 500;

bool stepCelebrationQbert(unsigned long elapsed)
{
  stepRiseCelebration(elapsed, qbertMembers, 1, QBERT_GROUP_X, 0, QBERT_TEXT_EXIT_MS, QBERT_RISE_MS, QBERT_TEXT_FADE_MS);
  return false;
}

// Joust: the bird + knight, cropped pixel-for-pixel from the Characters &
// Enemies sheet on spriters-resource.com (NES port - no dedicated arcade
// sheet exists there, but the NES version kept the same look) at its
// native 18x22 size - rises bottom-to-top like the Brain and Q*bert above.
const uint8_t JOUST_WIDTH = 18;
const uint8_t JOUST_HEIGHT = 22;
const uint16_t PROGMEM joustSprite[] = {
  0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0xb184, 0xb184, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001,
  0x0001, 0x0001, 0x0001, 0x0001, 0xb184, 0xb184, 0xb184, 0xb184, 0xb184, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001,
  0x0001, 0x0001, 0x0001, 0x0001, 0xb184, 0xb184, 0xb184, 0xb184, 0x0001, 0xb184, 0xb184, 0xb184, 0xb184, 0xb184, 0xb184, 0xb184, 0x0001, 0x0001,
  0x0001, 0x0001, 0x0001, 0x0001, 0xb184, 0xb184, 0xb184, 0xb184, 0xb184, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001,
  0x0001, 0x0001, 0x0001, 0x0001, 0xb184, 0xb184, 0xb184, 0xb184, 0xb184, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001,
  0x0001, 0x0001, 0x0001, 0x0001, 0xb184, 0x0001, 0x0001, 0x0001, 0xb184, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001,
  0x0001, 0x0001, 0x0001, 0x0001, 0x8ea0, 0x8ea0, 0x8ea0, 0x8ea0, 0x8ea0, 0x8ea0, 0x0001, 0x0001, 0x9a40, 0x9a40, 0x0001, 0x0001, 0x0001, 0x0001,
  0x0001, 0x0001, 0x8ea0, 0x8ea0, 0x8ea0, 0x8ea0, 0x8ea0, 0x0001, 0x8ea0, 0x8ea0, 0x8ea0, 0x0001, 0x9a40, 0xb184, 0x9a40, 0x9a40, 0x0001, 0x0001,
  0x0001, 0x0001, 0x8ea0, 0x8ea0, 0x8ea0, 0x8ea0, 0x8ea0, 0x0001, 0x8ea0, 0x8ea0, 0x8ea0, 0x0001, 0x0001, 0x9a40, 0x0001, 0x9a40, 0x0001, 0x0001,
  0x0001, 0x8ea0, 0x8ea0, 0x8ea0, 0x8ea0, 0x8ea0, 0x8ea0, 0x0001, 0x8ea0, 0x8ea0, 0x0001, 0x0001, 0x0001, 0x9a40, 0x0001, 0x0001, 0x0001, 0x8ea0,
  0x0001, 0x8ea0, 0x8ea0, 0x8ea0, 0x8ea0, 0x8ea0, 0x8ea0, 0x0001, 0x8ea0, 0x8ea0, 0x9a40, 0x0001, 0x9a40, 0x9a40, 0x0001, 0x0001, 0x0001, 0x8ea0,
  0x8ea0, 0x8ea0, 0x8ea0, 0x0001, 0x8ea0, 0x8ea0, 0x0001, 0x8ea0, 0x8ea0, 0x0001, 0x0001, 0x9a40, 0x9a40, 0x0001, 0x0001, 0x0001, 0x8ea0, 0x8ea0,
  0x0001, 0x8ea0, 0x0001, 0x8ea0, 0x8ea0, 0x0001, 0x8ea0, 0x8ea0, 0x8ea0, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x8ea0,
  0x8ea0, 0x0001, 0x8ea0, 0x8ea0, 0x8ea0, 0x8ea0, 0x8ea0, 0x9a40, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x8ea0, 0x0001,
  0x0001, 0x8ea0, 0x8ea0, 0x9a40, 0x9a40, 0x0001, 0x9a40, 0x9a40, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x8ea0,
  0x0001, 0x0001, 0x0001, 0x9a40, 0x0001, 0x0001, 0x9a40, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001,
  0x0001, 0x0001, 0x9a40, 0x0001, 0x0001, 0x9a40, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001,
  0x0001, 0x9a40, 0x0001, 0x0001, 0x0001, 0x9a40, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001,
  0x0001, 0x0001, 0x9a40, 0x0001, 0x0001, 0x0001, 0x9a40, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001,
  0x0001, 0x0001, 0x9a40, 0x9a40, 0x0001, 0x0001, 0x0001, 0x9a40, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001,
  0x0001, 0x9a40, 0x0001, 0x0001, 0x9a40, 0x0001, 0x0001, 0x9a40, 0x9a40, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001,
  0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x9a40, 0x0001, 0x9a40, 0x9a40, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001, 0x0001,
};

const uint16_t *const joustFrames[1] = { joustSprite };
const RisingSprite joustMembers[1] = { { joustFrames, 1, JOUST_WIDTH, JOUST_HEIGHT } };
const int16_t JOUST_GROUP_X = (MATRIX_WIDTH - JOUST_WIDTH) / 2;
const uint16_t JOUST_TEXT_EXIT_MS = 450;
const uint16_t JOUST_RISE_MS = (MATRIX_HEIGHT + JOUST_HEIGHT) * 100;
const uint16_t JOUST_TEXT_FADE_MS = 500;

bool stepCelebrationJoust(unsigned long elapsed)
{
  stepRiseCelebration(elapsed, joustMembers, 1, JOUST_GROUP_X, 0, JOUST_TEXT_EXIT_MS, JOUST_RISE_MS, JOUST_TEXT_FADE_MS);
  return false;
}

// Grunts: three identical basic Robotron enemies. Cropped pixel-for-pixel
// from the actual arcade ROM sprite sheet ("Robotrons" on The Spriters
// Resource, spriters-resource.com/arcade/robotron2084/asset/173041) at its
// native 9x12 size - a real ROM crop like the Brain/Q*bert/Joust above,
// superseding the earlier hand-transcription from a fan-made 3D-printed
// voxel photo (which got the gestalt right but not every pixel; this is the
// ground truth it was approximating). GRUNT_PURPLE reuses the same 0x991f
// the Brain sprite above already uses for its own purple accents - both
// crops landed on the same packed value for what's the same in-game color.
// Reuses the same stepRiseCelebration() as the Family, Brain, Q*bert and
// Joust. Kept as its own celebration rather than folded into the Family
// scene since the Grunts chasing the family they're meant to catch would
// need its own timing pass to read as a "just missed them" beat rather than
// a coincidence.
// Real 3-frame walk cycle, same idea as the Family above: the sheet's three
// side-by-side Grunts are pixel-identical above the waist and only differ in
// the legs/feet, i.e. a stand + two alternating strides.
const uint16_t GRUNT_GREEN  = 0x07E0;
const uint16_t GRUNT_PURPLE = 0x991F;
#define F_ 0x0000

const uint8_t GRUNT_W = 9, GRUNT_H = 12;
const uint16_t PROGMEM gruntFrame0[GRUNT_W * GRUNT_H] = {
  F_,        F_,        F_,        FAM_RED,   FAM_RED,   FAM_RED,   F_,        F_,        F_,
  F_,        F_,        GRUNT_GREEN,GRUNT_GREEN,GRUNT_GREEN,GRUNT_GREEN,GRUNT_GREEN,F_,     F_,
  F_,        F_,        GRUNT_PURPLE,GRUNT_PURPLE,GRUNT_PURPLE,GRUNT_PURPLE,GRUNT_PURPLE,F_,F_,
  F_,        F_,        F_,        FAM_RED,   FAM_RED,   FAM_RED,   F_,        F_,        F_,
  FAM_RED,   FAM_RED,   FAM_WHITE, FAM_RED,   FAM_RED,   FAM_RED,   FAM_WHITE, FAM_RED,   FAM_RED,
  FAM_YELLOW,FAM_RED,   FAM_RED,   FAM_WHITE, FAM_WHITE, FAM_WHITE, FAM_RED,   FAM_RED,   FAM_YELLOW,
  FAM_YELLOW,F_,        FAM_RED,   FAM_RED,   FAM_WHITE, FAM_RED,   FAM_RED,   F_,        FAM_YELLOW,
  FAM_YELLOW,F_,        F_,        FAM_RED,   FAM_RED,   FAM_RED,   F_,        F_,        FAM_YELLOW,
  F_,        F_,        F_,        FAM_RED,   FAM_RED,   FAM_RED,   F_,        F_,        F_,
  F_,        F_,        FAM_RED,   FAM_RED,   F_,        FAM_RED,   FAM_RED,   F_,        F_,
  F_,        F_,        FAM_RED,   FAM_RED,   F_,        FAM_RED,   FAM_RED,   F_,        F_,
  F_,        FAM_YELLOW,FAM_YELLOW,FAM_YELLOW,F_,        FAM_YELLOW,FAM_YELLOW,FAM_YELLOW,F_,
};
const uint16_t PROGMEM gruntFrame1[GRUNT_W * GRUNT_H] = {
  F_,        F_,        F_,        FAM_RED,   FAM_RED,   FAM_RED,   F_,        F_,        F_,
  F_,        F_,        GRUNT_GREEN,GRUNT_GREEN,GRUNT_GREEN,GRUNT_GREEN,GRUNT_GREEN,F_,     F_,
  F_,        F_,        GRUNT_PURPLE,GRUNT_PURPLE,GRUNT_PURPLE,GRUNT_PURPLE,GRUNT_PURPLE,F_,F_,
  F_,        F_,        F_,        FAM_RED,   FAM_RED,   FAM_RED,   F_,        F_,        F_,
  FAM_RED,   FAM_RED,   FAM_WHITE, FAM_RED,   FAM_RED,   FAM_RED,   FAM_WHITE, FAM_RED,   FAM_RED,
  FAM_YELLOW,FAM_RED,   FAM_RED,   FAM_WHITE, FAM_WHITE, FAM_WHITE, FAM_RED,   FAM_RED,   FAM_YELLOW,
  FAM_YELLOW,F_,        FAM_RED,   FAM_RED,   FAM_WHITE, FAM_RED,   FAM_RED,   F_,        FAM_YELLOW,
  FAM_YELLOW,F_,        F_,        FAM_RED,   FAM_RED,   FAM_RED,   F_,        F_,        FAM_YELLOW,
  F_,        F_,        FAM_RED,   FAM_RED,   FAM_RED,   FAM_RED,   F_,        F_,        F_,
  F_,        F_,        FAM_RED,   FAM_RED,   F_,        FAM_RED,   FAM_RED,   F_,        F_,
  FAM_YELLOW,FAM_YELLOW,FAM_YELLOW,F_,        F_,        FAM_RED,   FAM_RED,   F_,        F_,
  F_,        F_,        F_,        F_,        F_,        FAM_RED,   FAM_RED,   F_,        F_,
};
const uint16_t PROGMEM gruntFrame2[GRUNT_W * GRUNT_H] = {
  F_,        F_,        F_,        FAM_RED,   FAM_RED,   FAM_RED,   F_,        F_,        F_,
  F_,        F_,        GRUNT_GREEN,GRUNT_GREEN,GRUNT_GREEN,GRUNT_GREEN,GRUNT_GREEN,F_,     F_,
  F_,        F_,        GRUNT_PURPLE,GRUNT_PURPLE,GRUNT_PURPLE,GRUNT_PURPLE,GRUNT_PURPLE,F_,F_,
  F_,        F_,        F_,        FAM_RED,   FAM_RED,   FAM_RED,   F_,        F_,        F_,
  FAM_RED,   FAM_RED,   FAM_WHITE, FAM_RED,   FAM_RED,   FAM_RED,   FAM_WHITE, FAM_RED,   FAM_RED,
  FAM_YELLOW,FAM_RED,   FAM_RED,   FAM_WHITE, FAM_WHITE, FAM_WHITE, FAM_RED,   FAM_RED,   FAM_YELLOW,
  FAM_YELLOW,F_,        FAM_RED,   FAM_RED,   FAM_WHITE, FAM_RED,   FAM_RED,   F_,        FAM_YELLOW,
  FAM_YELLOW,F_,        F_,        FAM_RED,   FAM_RED,   FAM_RED,   F_,        F_,        FAM_YELLOW,
  F_,        F_,        F_,        F_,        FAM_RED,   FAM_RED,   FAM_RED,   F_,        F_,
  F_,        F_,        FAM_RED,   FAM_RED,   F_,        FAM_RED,   FAM_RED,   F_,        F_,
  F_,        F_,        FAM_RED,   FAM_RED,   F_,        FAM_YELLOW,FAM_YELLOW,FAM_YELLOW,F_,
  F_,        F_,        FAM_RED,   FAM_RED,   F_,        F_,        F_,        F_,        F_,
};
const uint16_t *const gruntFrames[3] = { gruntFrame0, gruntFrame1, gruntFrame2 };
#undef F_

const uint8_t GRUNT_COUNT = 3;
const RisingSprite gruntMembers[GRUNT_COUNT] = {
  { gruntFrames, 3, GRUNT_W, GRUNT_H }, { gruntFrames, 3, GRUNT_W, GRUNT_H }, { gruntFrames, 3, GRUNT_W, GRUNT_H },
};
const uint8_t GRUNT_GAP = 2;
const int16_t GRUNT_GROUP_WIDTH = GRUNT_COUNT * GRUNT_W + (GRUNT_COUNT - 1) * GRUNT_GAP; // 31 of the matrix's 40
const int16_t GRUNT_GROUP_X = (MATRIX_WIDTH - GRUNT_GROUP_WIDTH) / 2;

const uint16_t GRUNTS_TEXT_EXIT_MS = 450;
const uint16_t GRUNTS_RISE_MS = 2000;
const uint16_t GRUNTS_TEXT_FADE_MS = 500;

bool stepCelebrationGrunts(unsigned long elapsed)
{
  stepRiseCelebration(elapsed, gruntMembers, GRUNT_COUNT, GRUNT_GROUP_X, GRUNT_GAP,
                       GRUNTS_TEXT_EXIT_MS, GRUNTS_RISE_MS, GRUNTS_TEXT_FADE_MS);
  return false;
}

// ===========================================================================
// Scenes added so that every blind change (not only the digit-count ones)
// gets an arcade scene - 15 in rotation, one per change in a full game. Unlike the ROM crops above,
// every sprite in this section (Frogger, Galaga, Donkey Kong, the plumber,
// the Dig Dug/Pooka pair, Snake, Pong) is hand-plotted: small original
// tributes drawn to fit 8px of height, not copies of the arcade art. The
// RGB565 arrays are generated from string art in tools/sprite_art.py (which
// also renders a zoomed preview PNG); 0x0001 = "black but not transparent".
// ===========================================================================

// Shared helpers for the scenes below. drawRisingSprite() (above) already is
// a general clipped RGB565 blit, so it is reused for every sprite here.
void drawSprite565(int16_t x, int16_t y, const uint16_t *frame, uint8_t w, uint8_t h)
{
  drawRisingSprite(x, y, frame, w, h);
}

// The new blind text sliding in from the left behind a left-to-right scene,
// starting at textStartMs and moving at msPerPx (the scene's own speed, so the
// two read as one motion - see stepCelebrationPacman()). Draws nothing before
// it starts; holds at rest once it arrives. Returns true once fully arrived.
bool drawFollowingText(unsigned long elapsed, unsigned long textStartMs, uint16_t msPerPx)
{
  if (elapsed < textStartMs)
    return false;
  float progress = (float)(elapsed - textStartMs) / ((unsigned long)MATRIX_WIDTH * msPerPx);
  if (progress > 1.0f) progress = 1.0f;
  drawDraggedText(progress, true);
  return progress >= 1.0f;
}

void finishCelebration()
{
  setDisplayText(rollFinalSmall, rollFinalBig);
  displayState = STATE_DISPLAY;
}

// A small radial burst (Galaga's bee, the Pooka pop): 8 sparks flying out
// from (cx, cy), alternating red/yellow/white, `progress` 0..1.
void drawBurst(int16_t cx, int16_t cy, float progress)
{
  static const int8_t dx[8] = {1, 1, 0, -1, -1, -1, 0, 1};
  static const int8_t dy[8] = {0, 1, 1, 1, 0, -1, -1, -1};
  static const uint16_t colors[3] = {0xf800, 0xff20, 0xdefb};
  int16_t r = 1 + (int16_t)(progress * 4.0f);
  for (uint8_t i = 0; i < 8; i++)
    matrix.drawPixel(cx + dx[i] * r, cy + dy[i] * r, colors[i % 3]);
}

// ---- Frogger: a car zips past right-to-left, then the frog hops across
// the road (dashed lane lines on the top and bottom rows) once it's clear.
const uint8_t FROG_W = 7, FROG_H = 6, CAR_W = 9, CAR_H = 6;
// 7x6
const uint16_t PROGMEM frogSitSprite[] = {
  0x0725, 0x0725, 0x0000, 0x0000, 0x0725, 0x0725, 0x0000,
  0x0000, 0x0725, 0x0725, 0x0725, 0x0725, 0x0000, 0x0000,
  0x0000, 0x0725, 0x0725, 0x0725, 0x0725, 0x0725, 0xff20,
  0x0000, 0x0725, 0x0725, 0x0725, 0x0725, 0x0725, 0xff20,
  0x0000, 0x0725, 0x0725, 0x0725, 0x0725, 0x0000, 0x0000,
  0x0725, 0x0725, 0x0000, 0x0000, 0x0725, 0x0725, 0x0000,
};
// 7x6
const uint16_t PROGMEM frogHopSprite[] = {
  0x0725, 0x0725, 0x0725, 0x0000, 0x0000, 0x0725, 0x0000,
  0x0000, 0x0000, 0x0725, 0x0725, 0x0725, 0x0725, 0x0000,
  0x0000, 0x0000, 0x0725, 0x0725, 0x0725, 0x0725, 0xff20,
  0x0000, 0x0000, 0x0725, 0x0725, 0x0725, 0x0725, 0xff20,
  0x0000, 0x0000, 0x0725, 0x0725, 0x0725, 0x0725, 0x0000,
  0x0725, 0x0725, 0x0725, 0x0000, 0x0000, 0x0725, 0x0000,
};
// 9x6
const uint16_t PROGMEM carSprite[] = {
  0x0000, 0x0000, 0xdefb, 0x0000, 0x0000, 0x0000, 0xdefb, 0x0000, 0x0000,
  0x0000, 0xe014, 0xe014, 0xe014, 0xe014, 0xe014, 0xe014, 0xe014, 0xe014,
  0xff20, 0xe014, 0xe014, 0x065f, 0x065f, 0xe014, 0xe014, 0xe014, 0xe014,
  0xff20, 0xe014, 0xe014, 0x065f, 0x065f, 0xe014, 0xe014, 0xe014, 0xe014,
  0x0000, 0xe014, 0xe014, 0xe014, 0xe014, 0xe014, 0xe014, 0xe014, 0xe014,
  0x0000, 0x0000, 0xdefb, 0x0000, 0x0000, 0x0000, 0xdefb, 0x0000, 0x0000,
};
const uint16_t FROGGER_CAR_MS_PER_PX = 18;
const uint16_t FROGGER_FROG_START_MS = 950;  // after the car has fully cleared
const uint16_t FROGGER_HOP_MS = 240;         // one hop + rest
const uint16_t FROGGER_HOP_MOVE_MS = 120;    // the airborne part of a hop
const int16_t FROGGER_HOP_PX = 7;
const uint16_t FROGGER_TEXT_MS_PER_PX = 30;
const unsigned long FROGGER_TEXT_START_MS = FROGGER_FROG_START_MS + 4UL * FROGGER_HOP_MS;

bool stepCelebrationFrogger(unsigned long elapsed)
{
  matrix.fillScreen(0);

  // Lane lines fade out as the new value slides in (its top row would
  // otherwise land on the top lane line).
  float laneFade = 1.0f;
  if (elapsed > FROGGER_TEXT_START_MS)
  {
    laneFade = 1.0f - (float)(elapsed - FROGGER_TEXT_START_MS) / ((unsigned long)MATRIX_WIDTH * FROGGER_TEXT_MS_PER_PX);
    if (laneFade < 0.0f) laneFade = 0.0f;
  }
  uint16_t laneColor = scaleColor565(matrix.Color(70, 70, 70), laneFade);
  if (laneFade > 0.0f)
    for (int16_t x = 0; x < MATRIX_WIDTH; x += 4)
    {
      matrix.drawFastHLine(x, 0, 2, laneColor);
      matrix.drawFastHLine(x + 2, MATRIX_HEIGHT - 1, 2, laneColor);
    }

  int16_t carX = MATRIX_WIDTH - (int16_t)(elapsed / FROGGER_CAR_MS_PER_PX);
  if (carX > -CAR_W)
    drawSprite565(carX, 1, carSprite, CAR_W, CAR_H);

  bool frogGone = false;
  if (elapsed >= FROGGER_FROG_START_MS)
  {
    unsigned long frogElapsed = elapsed - FROGGER_FROG_START_MS;
    unsigned long hop = frogElapsed / FROGGER_HOP_MS;
    unsigned long inHop = frogElapsed % FROGGER_HOP_MS;
    bool airborne = inHop < FROGGER_HOP_MOVE_MS;
    int16_t partial = airborne ? (int16_t)(inHop * FROGGER_HOP_PX / FROGGER_HOP_MOVE_MS) : FROGGER_HOP_PX;
    int16_t frogX = -FROG_W + (int16_t)hop * FROGGER_HOP_PX + partial;
    frogGone = frogX >= MATRIX_WIDTH;
    if (!frogGone)
      drawSprite565(frogX, airborne ? 0 : 1, airborne ? frogHopSprite : frogSitSprite, FROG_W, FROG_H);
  }

  bool textDone = drawFollowingText(elapsed, FROGGER_TEXT_START_MS, FROGGER_TEXT_MS_PER_PX);
  matrix.show();

  if (frogGone && textDone)
    finishCelebration();
  return false;
}

// ---- Galaga: the fighter slides in on the left, a bee flutters in on the
// right, one shot, the bee bursts, and the fighter flies off to the right
// with the new value following it.
const uint8_t FIGHTER_W = 8, FIGHTER_H = 7, BEE_W = 7, BEE_H = 7;
// 8x7
const uint16_t PROGMEM fighterSprite[] = {
  0xe000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
  0xdefb, 0xdefb, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
  0x0000, 0xdefb, 0xdefb, 0x01ff, 0xdefb, 0x0000, 0x0000, 0x0000,
  0xe000, 0xdefb, 0xdefb, 0xdefb, 0xdefb, 0xdefb, 0xdefb, 0xdefb,
  0x0000, 0xdefb, 0xdefb, 0x01ff, 0xdefb, 0x0000, 0x0000, 0x0000,
  0xdefb, 0xdefb, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
  0xe000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
};
// 7x7
const uint16_t PROGMEM beeASprite[] = {
  0x0000, 0x0000, 0x01ff, 0x0000, 0x0000, 0x01ff, 0x0000,
  0x0000, 0x01ff, 0x01ff, 0x0000, 0x01ff, 0x01ff, 0x0000,
  0x0000, 0x0000, 0xff20, 0xff20, 0xff20, 0x0000, 0x0000,
  0xe000, 0xe000, 0xff20, 0xff20, 0xff20, 0xff20, 0x0000,
  0x0000, 0x0000, 0xff20, 0xff20, 0xff20, 0x0000, 0x0000,
  0x0000, 0x01ff, 0x01ff, 0x0000, 0x01ff, 0x01ff, 0x0000,
  0x0000, 0x0000, 0x01ff, 0x0000, 0x0000, 0x01ff, 0x0000,
};
// 7x7
const uint16_t PROGMEM beeBSprite[] = {
  0x0000, 0x01ff, 0x0000, 0x0000, 0x01ff, 0x0000, 0x0000,
  0x01ff, 0x01ff, 0x0000, 0x01ff, 0x01ff, 0x0000, 0x0000,
  0x0000, 0x0000, 0xff20, 0xff20, 0xff20, 0x0000, 0x0000,
  0xe000, 0xe000, 0xff20, 0xff20, 0xff20, 0xff20, 0x0000,
  0x0000, 0x0000, 0xff20, 0xff20, 0xff20, 0x0000, 0x0000,
  0x01ff, 0x01ff, 0x0000, 0x01ff, 0x01ff, 0x0000, 0x0000,
  0x0000, 0x01ff, 0x0000, 0x0000, 0x01ff, 0x0000, 0x0000,
};
const int16_t GALAGA_FIGHTER_REST_X = 1;
const int16_t GALAGA_BEE_REST_X = 30;
const uint16_t GALAGA_FIRE_MS = 700;
const uint16_t GALAGA_BULLET_MS_PER_PX = 12;
const unsigned long GALAGA_HIT_MS = GALAGA_FIRE_MS +
    (unsigned long)(GALAGA_BEE_REST_X - (GALAGA_FIGHTER_REST_X + FIGHTER_W)) * GALAGA_BULLET_MS_PER_PX;
const uint16_t GALAGA_BURST_MS = 450;
const unsigned long GALAGA_FLYOFF_MS = GALAGA_HIT_MS + GALAGA_BURST_MS;
const uint16_t GALAGA_FLY_MS_PER_PX = 30;
const unsigned long GALAGA_TEXT_START_MS = GALAGA_FLYOFF_MS + 23UL * GALAGA_FLY_MS_PER_PX;

bool stepCelebrationGalaga(unsigned long elapsed)
{
  matrix.fillScreen(0);

  // Fighter: slide in, hold while firing, then fly off to the right.
  int16_t fighterX;
  if (elapsed < 405)
    fighterX = -FIGHTER_W + (int16_t)(elapsed / 45);
  else if (elapsed < GALAGA_FLYOFF_MS)
    fighterX = GALAGA_FIGHTER_REST_X;
  else
    fighterX = GALAGA_FIGHTER_REST_X + (int16_t)((elapsed - GALAGA_FLYOFF_MS) / GALAGA_FLY_MS_PER_PX);
  bool fighterGone = fighterX >= MATRIX_WIDTH;
  if (!fighterGone)
    drawSprite565(fighterX, 0, fighterSprite, FIGHTER_W, FIGHTER_H);

  // Bee: flutter in from the right (bobbing a pixel), hover, then burst.
  if (elapsed < GALAGA_HIT_MS)
  {
    int16_t beeX = MATRIX_WIDTH - (int16_t)(elapsed / 60);
    if (beeX < GALAGA_BEE_REST_X) beeX = GALAGA_BEE_REST_X;
    bool flap = (elapsed / 150) % 2;
    int16_t beeY = (beeX > GALAGA_BEE_REST_X && flap) ? 1 : 0;
    drawSprite565(beeX, beeY, flap ? beeBSprite : beeASprite, BEE_W, BEE_H);
  }
  else if (elapsed < GALAGA_FLYOFF_MS)
  {
    drawBurst(GALAGA_BEE_REST_X + 3, 3, (float)(elapsed - GALAGA_HIT_MS) / GALAGA_BURST_MS);
  }

  // The shot: a 2px yellow streak along the fighter's centerline.
  if (elapsed >= GALAGA_FIRE_MS && elapsed < GALAGA_HIT_MS)
  {
    int16_t bx = GALAGA_FIGHTER_REST_X + FIGHTER_W + (int16_t)((elapsed - GALAGA_FIRE_MS) / GALAGA_BULLET_MS_PER_PX);
    matrix.drawFastHLine(bx, 3, 2, 0xff20);
  }

  bool textDone = drawFollowingText(elapsed, GALAGA_TEXT_START_MS, GALAGA_FLY_MS_PER_PX);
  matrix.show();

  if (fighterGone && textDone)
    finishCelebration();
  return false;
}

// ---- Donkey Kong: Jumpman runs along a red girder (bottom row) with two
// barrels rolling after him, gaining a little but never catching him. The
// girder fades out as the new value slides in behind the barrels.
const uint8_t JUMPMAN_W = 6, JUMPMAN_H = 7, BARREL_W = 6, BARREL_H = 6;
// 6x7
const uint16_t PROGMEM jumpASprite[] = {
  0x0000, 0x0000, 0xe000, 0xe000, 0xe000, 0x0000,
  0x0000, 0xe000, 0xe000, 0xe000, 0xe000, 0xe000,
  0x0000, 0x89e1, 0xfd4d, 0xfd4d, 0x28a0, 0x0000,
  0x0000, 0x0000, 0xfd4d, 0xfd4d, 0xfd4d, 0xfd4d,
  0x0000, 0x01ff, 0xe000, 0x01ff, 0x0000, 0x0000,
  0x01ff, 0x01ff, 0x01ff, 0x01ff, 0x01ff, 0x0000,
  0x89e1, 0x0000, 0x0000, 0x0000, 0x89e1, 0x0000,
};
// 6x7
const uint16_t PROGMEM jumpBSprite[] = {
  0x0000, 0x0000, 0xe000, 0xe000, 0xe000, 0x0000,
  0x0000, 0xe000, 0xe000, 0xe000, 0xe000, 0xe000,
  0x0000, 0x89e1, 0xfd4d, 0xfd4d, 0x28a0, 0x0000,
  0x0000, 0x0000, 0xfd4d, 0xfd4d, 0xfd4d, 0xfd4d,
  0x0000, 0x01ff, 0xe000, 0x01ff, 0x0000, 0x0000,
  0x0000, 0x01ff, 0x01ff, 0x01ff, 0x0000, 0x0000,
  0x0000, 0x0000, 0x89e1, 0x89e1, 0x0000, 0x0000,
};
// 6x6
const uint16_t PROGMEM barrel0Sprite[] = {
  0x0000, 0xfbc0, 0xfbc0, 0xfbc0, 0xfbc0, 0x0000,
  0xfbc0, 0x89e1, 0x89e1, 0x89e1, 0x89e1, 0xfbc0,
  0xfbc0, 0xfbc0, 0xfbc0, 0xfbc0, 0xfbc0, 0xfbc0,
  0xfbc0, 0x89e1, 0x89e1, 0x89e1, 0x89e1, 0xfbc0,
  0xfbc0, 0xfbc0, 0xfbc0, 0xfbc0, 0xfbc0, 0xfbc0,
  0x0000, 0xfbc0, 0xfbc0, 0xfbc0, 0xfbc0, 0x0000,
};
// 6x6
const uint16_t PROGMEM barrel1Sprite[] = {
  0x0000, 0xfbc0, 0x89e1, 0x89e1, 0xfbc0, 0x0000,
  0xfbc0, 0xfbc0, 0xfbc0, 0xfbc0, 0xfbc0, 0xfbc0,
  0xfbc0, 0x89e1, 0x89e1, 0x89e1, 0x89e1, 0xfbc0,
  0xfbc0, 0xfbc0, 0xfbc0, 0xfbc0, 0xfbc0, 0xfbc0,
  0xfbc0, 0x89e1, 0x89e1, 0x89e1, 0x89e1, 0xfbc0,
  0x0000, 0xfbc0, 0xfbc0, 0xfbc0, 0xfbc0, 0x0000,
};
const uint16_t DK_JUMPMAN_MS_PER_PX = 40;
const uint16_t DK_BARREL_MS_PER_PX = 36;
const int16_t DK_BARREL_START_X[2] = {-20, -34};
const unsigned long DK_TEXT_START_MS = (unsigned long)(24 - DK_BARREL_START_X[1]) * DK_BARREL_MS_PER_PX;

bool stepCelebrationDonkeyKong(unsigned long elapsed)
{
  matrix.fillScreen(0);

  // Girder: red with a gap every 4th pixel, fading out under the text.
  float girderFade = 1.0f;
  if (elapsed > DK_TEXT_START_MS)
  {
    girderFade = 1.0f - (float)(elapsed - DK_TEXT_START_MS) / ((unsigned long)MATRIX_WIDTH * DK_BARREL_MS_PER_PX);
    if (girderFade < 0.0f) girderFade = 0.0f;
  }
  uint16_t girderColor = scaleColor565(matrix.Color(200, 0, 40), girderFade);
  if (girderFade > 0.0f)
    for (int16_t x = 0; x < MATRIX_WIDTH; x++)
      if (x % 4 != 3)
        matrix.drawPixel(x, MATRIX_HEIGHT - 1, girderColor);

  int16_t jumpX = -JUMPMAN_W + (int16_t)(elapsed / DK_JUMPMAN_MS_PER_PX);
  if (jumpX < MATRIX_WIDTH)
    drawSprite565(jumpX, 0, ((elapsed / 120) % 2) ? jumpBSprite : jumpASprite, JUMPMAN_W, JUMPMAN_H);

  bool barrelsGone = true;
  for (uint8_t i = 0; i < 2; i++)
  {
    int16_t bx = DK_BARREL_START_X[i] + (int16_t)(elapsed / DK_BARREL_MS_PER_PX);
    if (bx < MATRIX_WIDTH)
    {
      barrelsGone = false;
      drawSprite565(bx, 1, ((elapsed / 100 + i) % 2) ? barrel1Sprite : barrel0Sprite, BARREL_W, BARREL_H);
    }
  }

  bool textDone = drawFollowingText(elapsed, DK_TEXT_START_MS, DK_BARREL_MS_PER_PX);
  matrix.show();

  if (barrelsGone && textDone)
    finishCelebration();
  return false;
}

// ---- Plumber: a mustached plumber (a generic platformer hero, not a crop)
// runs in grabbing two spinning coins, hops onto a walking mushroom, flattens
// it, and runs off with the new value following.
const uint8_t PLUMBER_W = 5, PLUMBER_H = 6, GOOMBA_W = 5, GOOMBA_H = 4;
// 5x6
const uint16_t PROGMEM plumberASprite[] = {
  0x0000, 0xe000, 0xe000, 0xe000, 0x0000,
  0xe000, 0xe000, 0xe000, 0xe000, 0xe000,
  0x89e1, 0xfd4d, 0xfd4d, 0x28a0, 0x0000,
  0x0000, 0xfd4d, 0xfd4d, 0xfd4d, 0x0000,
  0xe000, 0x01ff, 0xe000, 0x01ff, 0x0000,
  0x89e1, 0x0000, 0x0000, 0x89e1, 0x0000,
};
// 5x6
const uint16_t PROGMEM plumberBSprite[] = {
  0x0000, 0xe000, 0xe000, 0xe000, 0x0000,
  0xe000, 0xe000, 0xe000, 0xe000, 0xe000,
  0x89e1, 0xfd4d, 0xfd4d, 0x28a0, 0x0000,
  0x0000, 0xfd4d, 0xfd4d, 0xfd4d, 0x0000,
  0x0000, 0x01ff, 0xe000, 0x01ff, 0x0000,
  0x0000, 0x89e1, 0x89e1, 0x0000, 0x0000,
};
// 5x4
const uint16_t PROGMEM goombaSprite[] = {
  0x0000, 0x89e1, 0x89e1, 0x89e1, 0x0000,
  0x89e1, 0xdefb, 0x89e1, 0xdefb, 0x89e1,
  0x89e1, 0x89e1, 0x89e1, 0x89e1, 0x89e1,
  0x0000, 0xfd4d, 0xfd4d, 0xfd4d, 0x0000,
};
// 5x2
const uint16_t PROGMEM goombaFlatSprite[] = {
  0x89e1, 0xdefb, 0x89e1, 0xdefb, 0x89e1,
  0x0000, 0xfd4d, 0xfd4d, 0xfd4d, 0x0000,
};
const uint16_t PLUMBER_MS_PER_PX = 40;
const uint16_t PLUMBER_GOOMBA_MS_PER_PX = 80;
const uint16_t PLUMBER_JUMP_START_MS = 950;
const uint16_t PLUMBER_JUMP_MS = 400;
const unsigned long PLUMBER_STOMP_MS = PLUMBER_JUMP_START_MS + PLUMBER_JUMP_MS * 3UL / 4;
const uint16_t PLUMBER_SQUASH_SHOW_MS = 400;
const int16_t PLUMBER_COIN_X[2] = {6, 14};
const unsigned long PLUMBER_TEXT_START_MS = 29UL * PLUMBER_MS_PER_PX;

bool stepCelebrationPlumber(unsigned long elapsed)
{
  matrix.fillScreen(0);

  int16_t plumberX = -PLUMBER_W + (int16_t)(elapsed / PLUMBER_MS_PER_PX);

  // Coins spin (2px -> 1px -> 2px wide) until he runs through them.
  for (uint8_t i = 0; i < 2; i++)
  {
    if (plumberX + PLUMBER_W - 1 >= PLUMBER_COIN_X[i])
      continue;
    bool edgeOn = ((elapsed / 120 + i) % 3) == 1;
    matrix.drawFastVLine(PLUMBER_COIN_X[i], 3, 3, 0xff20);
    if (!edgeOn)
      matrix.drawFastVLine(PLUMBER_COIN_X[i] + 1, 3, 3, 0xfd00);
  }

  // The mushroom walks in from the right until stomped, then lies flat.
  int16_t goombaStopX = MATRIX_WIDTH - (int16_t)(PLUMBER_STOMP_MS / PLUMBER_GOOMBA_MS_PER_PX);
  if (elapsed < PLUMBER_STOMP_MS)
  {
    int16_t gx = MATRIX_WIDTH - (int16_t)(elapsed / PLUMBER_GOOMBA_MS_PER_PX);
    drawSprite565(gx, MATRIX_HEIGHT - GOOMBA_H, goombaSprite, GOOMBA_W, GOOMBA_H);
  }
  else if (elapsed < PLUMBER_STOMP_MS + PLUMBER_SQUASH_SHOW_MS)
    drawSprite565(goombaStopX, MATRIX_HEIGHT - 2, goombaFlatSprite, GOOMBA_W, 2);

  // The plumber: running frames, and a 3px-high hop (sin arc) for the stomp.
  int16_t plumberY = MATRIX_HEIGHT - PLUMBER_H;
  if (elapsed >= PLUMBER_JUMP_START_MS && elapsed < PLUMBER_JUMP_START_MS + PLUMBER_JUMP_MS)
  {
    float p = (float)(elapsed - PLUMBER_JUMP_START_MS) / PLUMBER_JUMP_MS;
    plumberY -= (int16_t)(3.0f * sinf(p * (float)M_PI) + 0.5f);
  }
  bool plumberGone = plumberX >= MATRIX_WIDTH;
  if (!plumberGone)
    drawSprite565(plumberX, plumberY, ((elapsed / 120) % 2) ? plumberBSprite : plumberASprite, PLUMBER_W, PLUMBER_H);

  bool textDone = drawFollowingText(elapsed, PLUMBER_TEXT_START_MS, PLUMBER_MS_PER_PX);
  matrix.show();

  if (plumberGone && textDone)
    finishCelebration();
  return false;
}

// ---- Snake: a snake on a 2x2-pixel grid (20x4 cells) slithers a fixed
// serpentine path left to right, eating three pellets (growing by two cells
// each), and leaves off the right edge; then the value drags in.
const uint8_t SNAKE_BASE_LEN = 5;
const uint8_t SNAKE_GROWTH = 2;
const uint16_t SNAKE_STEP_MS = 45;
const uint8_t SNAKE_MAX_PATH = 80;
const uint8_t SNAKE_PELLETS = 3;
const int8_t SNAKE_PELLET_CX[SNAKE_PELLETS] = {6, 10, 15};
const int8_t SNAKE_PELLET_CY[SNAKE_PELLETS] = {3, 0, 2};
int8_t snakePathX[SNAKE_MAX_PATH], snakePathY[SNAKE_MAX_PATH];
uint8_t snakePathLen = 0;
uint8_t snakePelletStep[SNAKE_PELLETS]; // path index where each pellet sits

// Builds the path once from waypoints (axis-aligned runs between them).
void buildSnakePath()
{
  if (snakePathLen)
    return;
  // Starts one cell off the left edge (the body grows in from the edge, as
  // cells before the path's start aren't drawn) and ends one cell past the
  // right; the scene ends as soon as no body cell is on screen.
  const int8_t wpX[] = {-1, 3, 3, 8, 8, 13, 13, 17, 17, (int8_t)(MATRIX_WIDTH / 2)};
  const int8_t wpY[] = {1, 1, 3, 3, 0, 0, 2, 2, 1, 1};
  int8_t x = wpX[0], y = wpY[0];
  snakePathX[snakePathLen] = x; snakePathY[snakePathLen] = y; snakePathLen++;
  for (uint8_t w = 1; w < sizeof(wpX) && snakePathLen < SNAKE_MAX_PATH; w++)
    while ((x != wpX[w] || y != wpY[w]) && snakePathLen < SNAKE_MAX_PATH)
    {
      x += (wpX[w] > x) - (wpX[w] < x);
      y += (wpY[w] > y) - (wpY[w] < y);
      snakePathX[snakePathLen] = x; snakePathY[snakePathLen] = y; snakePathLen++;
    }
  for (uint8_t p = 0; p < SNAKE_PELLETS; p++)
    for (uint8_t i = 0; i < snakePathLen; i++)
      if (snakePathX[i] == SNAKE_PELLET_CX[p] && snakePathY[i] == SNAKE_PELLET_CY[p])
      {
        snakePelletStep[p] = i;
        break;
      }
}

bool stepCelebrationSnake(unsigned long elapsed)
{
  buildSnakePath();
  uint16_t head = elapsed / SNAKE_STEP_MS;

  uint8_t len = SNAKE_BASE_LEN;
  for (uint8_t p = 0; p < SNAKE_PELLETS; p++)
    if (head >= snakePelletStep[p])
      len += SNAKE_GROWTH;

  matrix.fillScreen(0);
  for (uint8_t p = 0; p < SNAKE_PELLETS; p++)
    if (head < snakePelletStep[p])
      matrix.fillRect(SNAKE_PELLET_CX[p] * 2, SNAKE_PELLET_CY[p] * 2, 2, 2, matrix.Color(230, 0, 0));

  bool anyVisible = false;
  for (uint8_t k = 0; k < len; k++)
  {
    int16_t i = (int16_t)head - k;
    if (i < 0 || i >= snakePathLen)
      continue;
    if (snakePathX[i] >= 0 && snakePathX[i] < MATRIX_WIDTH / 2)
      anyVisible = true;
    uint16_t color = (k == 0) ? matrix.Color(160, 255, 60) : matrix.Color(0, 170, 30);
    matrix.fillRect(snakePathX[i] * 2, snakePathY[i] * 2, 2, 2, color);
  }
  if (!anyVisible && head > 0)
    return true; // tail has left the right edge: hand off to the generic drag-in
  matrix.show();
  return false;
}

// ---- Pong: dashed net, two paddles tracking a ball through a four-hit
// rally; on the fifth crossing the right paddle guesses wrong, the ball goes
// out, and the new value drags in.
const uint16_t PONG_MS_PER_PX = 14;
const int16_t PONG_CROSS_PX = MATRIX_WIDTH - 3; // ball x runs 1..38, between the paddles
const uint8_t PONG_RALLY_CROSSINGS = 4;

int16_t pongBallY(unsigned long s)
{
  // Vertical bounce off the top/bottom walls at its own rate (5 rows of
  // travel per 9px across), so the ball doesn't trace the same line twice.
  unsigned long ys = (s * 5) / 9;
  unsigned long period = (MATRIX_HEIGHT - 1) * 2;
  unsigned long ph = ys % period;
  return (int16_t)(ph < (unsigned long)(MATRIX_HEIGHT - 1) ? ph : period - ph);
}

int16_t pongTrackY(int16_t ballY)
{
  int16_t y = ballY - 1;
  if (y < 0) y = 0;
  if (y > MATRIX_HEIGHT - 3) y = MATRIX_HEIGHT - 3;
  return y;
}

bool stepCelebrationPong(unsigned long elapsed)
{
  unsigned long s = elapsed / PONG_MS_PER_PX;
  unsigned long crossing = s / PONG_CROSS_PX;
  int16_t p = (int16_t)(s % PONG_CROSS_PX);

  int16_t ballX;
  if (crossing < PONG_RALLY_CROSSINGS)
    ballX = (crossing % 2 == 0) ? 1 + p : PONG_CROSS_PX + 1 - p;
  else
    ballX = 1 + (int16_t)(s - PONG_RALLY_CROSSINGS * PONG_CROSS_PX); // the miss: keeps going
  if (ballX > MATRIX_WIDTH + 1)
    return true;
  int16_t ballY = pongBallY(s);

  int16_t leftY = pongTrackY(ballY);
  int16_t rightY = pongTrackY(ballY);
  if (crossing >= PONG_RALLY_CROSSINGS)
  {
    // Drift toward the wrong half of the court over the final crossing.
    unsigned long endS = (PONG_RALLY_CROSSINGS + 1) * PONG_CROSS_PX;
    int16_t wrongY = (pongBallY(endS) >= MATRIX_HEIGHT / 2) ? 0 : MATRIX_HEIGHT - 3;
    float f = (float)p / PONG_CROSS_PX;
    if (ballX > PONG_CROSS_PX) f = 1.0f;
    int16_t startY = pongTrackY(pongBallY(PONG_RALLY_CROSSINGS * PONG_CROSS_PX));
    rightY = startY + (int16_t)((wrongY - startY) * f);
  }

  matrix.fillScreen(0);
  uint16_t netColor = matrix.Color(60, 60, 60);
  for (int16_t y = 0; y < MATRIX_HEIGHT; y += 2)
    matrix.drawPixel(MATRIX_WIDTH / 2 - 1, y, netColor);
  uint16_t paddleColor = matrix.Color(170, 170, 170);
  matrix.drawFastVLine(0, leftY, 3, paddleColor);
  matrix.drawFastVLine(MATRIX_WIDTH - 1, rightY, 3, paddleColor);
  matrix.drawPixel(ballX, ballY, matrix.Color(230, 230, 230));
  matrix.show();
  return false;
}

// ---- Dig Dug: the digger tunnels in through speckled, color-banded dirt
// (generated from x/y, so no stored grid), stops and pumps the Pooka waiting
// in its pocket ahead until it swells and pops, then digs off to the right.
// Replaces the earlier 2x2-square placeholder digger.
const uint8_t DIGDUG_W = 6, DIGDUG_H = 6, POOKA_W = 6, POOKA_H = 5;
// 6x6
const uint16_t PROGMEM digdugSprite[] = {
  0x0000, 0xdefb, 0xdefb, 0xdefb, 0x0000, 0x0000,
  0xdefb, 0xdefb, 0xdefb, 0xdefb, 0x01ff, 0x0000,
  0xdefb, 0xdefb, 0xfd4d, 0xfd4d, 0x01ff, 0x0000,
  0x0000, 0xdefb, 0xdefb, 0xdefb, 0xdefb, 0x0000,
  0x0000, 0x01ff, 0xdefb, 0xdefb, 0x01ff, 0x0000,
  0x0000, 0x01ff, 0x0000, 0x0000, 0x01ff, 0x0000,
};
// 6x5
const uint16_t PROGMEM pookaASprite[] = {
  0x0000, 0xe000, 0xe000, 0xe000, 0xe000, 0x0000,
  0xe000, 0xdefb, 0xdefb, 0xdefb, 0xdefb, 0xe000,
  0xe000, 0xdefb, 0x28a0, 0xdefb, 0x28a0, 0xe000,
  0xe000, 0xe000, 0xe000, 0xe000, 0xe000, 0xe000,
  0x0000, 0xff20, 0x0000, 0x0000, 0xff20, 0x0000,
};
const uint16_t DIGDUG_MS_PER_PX = 40;
const int16_t DIGDUG_STOP_X = 12;
const unsigned long DIGDUG_STOP_MS = (unsigned long)(DIGDUG_STOP_X + DIGDUG_W) * DIGDUG_MS_PER_PX;
const uint16_t DIGDUG_PUMP_MS = 200;
const uint16_t DIGDUG_INFLATE_MS = 600; // three swell stages
const uint16_t DIGDUG_POP_MS = 250;
const unsigned long DIGDUG_RESUME_MS = DIGDUG_STOP_MS + DIGDUG_PUMP_MS + DIGDUG_INFLATE_MS + DIGDUG_POP_MS;
const int16_t POOKA_X = 30, POOKA_Y = 2;

bool dirtAt(int16_t x, int16_t y)
{
  return ((x * 7 + y * 13) % 5) == 0;
}

bool stepCelebrationDigdug(unsigned long elapsed)
{
  int16_t digX;
  if (elapsed < DIGDUG_STOP_MS)
    digX = -DIGDUG_W + (int16_t)(elapsed / DIGDUG_MS_PER_PX);
  else if (elapsed < DIGDUG_RESUME_MS)
    digX = DIGDUG_STOP_X;
  else
    digX = DIGDUG_STOP_X + (int16_t)((elapsed - DIGDUG_RESUME_MS) / DIGDUG_MS_PER_PX);
  if (digX >= MATRIX_WIDTH)
    return true; // hand off to the generic drag-in

  matrix.fillScreen(0);

  // Dirt: yellow topsoil, orange middle, red-brown deep - cleared wherever
  // the digger has been (whole columns, so the tunnel reads at 8px tall)
  // and in the Pooka's pocket.
  uint16_t strata[3] = {matrix.Color(200, 150, 0), matrix.Color(200, 80, 0), matrix.Color(140, 30, 10)};
  for (int16_t x = digX + DIGDUG_W; x < MATRIX_WIDTH; x++)
  {
    if (x >= POOKA_X - 1 && x <= POOKA_X + POOKA_W)
      continue;
    for (int16_t y = 0; y < MATRIX_HEIGHT; y++)
      if (dirtAt(x, y))
        matrix.drawPixel(x, y, strata[y < 2 ? 0 : (y < 5 ? 1 : 2)]);
  }

  // The Pooka: sits, swells in three stages once the pump connects, pops.
  int16_t pookaCX = POOKA_X + POOKA_W / 2;
  unsigned long pumpHitMs = DIGDUG_STOP_MS + DIGDUG_PUMP_MS;
  unsigned long popMs = pumpHitMs + DIGDUG_INFLATE_MS;
  if (elapsed < pumpHitMs)
    drawRisingSprite(POOKA_X, POOKA_Y, pookaASprite, POOKA_W, POOKA_H);
  else if (elapsed < popMs)
  {
    int16_t r = 3 + (int16_t)((elapsed - pumpHitMs) / (DIGDUG_INFLATE_MS / 3));
    matrix.fillCircle(pookaCX, 4, r, matrix.Color(220, 0, 0));
    matrix.drawPixel(pookaCX - 1, 3, matrix.Color(200, 200, 200)); // goggles
    matrix.drawPixel(pookaCX + 1, 3, matrix.Color(200, 200, 200));
  }
  else if (elapsed < DIGDUG_RESUME_MS)
    drawBurst(pookaCX, 4, (float)(elapsed - popMs) / DIGDUG_POP_MS);

  // The pump line: shoots out from the digger's nose, holds while inflating.
  if (elapsed >= DIGDUG_STOP_MS && elapsed < popMs)
  {
    int16_t startX = DIGDUG_STOP_X + DIGDUG_W;
    int16_t fullLen = POOKA_X - startX;
    int16_t len = (int16_t)((elapsed - DIGDUG_STOP_MS) * fullLen / DIGDUG_PUMP_MS);
    if (len > fullLen) len = fullLen;
    matrix.drawFastHLine(startX, 3, len, matrix.Color(150, 150, 255));
  }

  drawRisingSprite(digX, 1, digdugSprite, DIGDUG_W, DIGDUG_H);
  matrix.show();
  return false;
}

void stepCelebrationAnimation()
{
  if (millis() - lastCelebrationFrame < IDLE_FRAME_MS)
    return;
  lastCelebrationFrame = millis();

  unsigned long elapsed = millis() - celebrationStart;
  bool sceneDone = false;

  switch (activeCelebration)
  {
    case CELEBRATION_PACMAN:    sceneDone = stepCelebrationPacman(elapsed);    break;
    case CELEBRATION_INVADERS:  sceneDone = stepCelebrationInvaders(elapsed);  break;
    case CELEBRATION_ASTEROIDS: sceneDone = stepCelebrationAsteroids(elapsed); break;
    case CELEBRATION_CENTIPEDE: sceneDone = stepCelebrationCentipede(elapsed); break;
    case CELEBRATION_DIGDUG:    sceneDone = stepCelebrationDigdug(elapsed);    break;
    case CELEBRATION_ROBOTRON:  sceneDone = stepCelebrationRobotron(elapsed); break;
    case CELEBRATION_ROBOTRON_FAMILY: sceneDone = stepCelebrationRobotronFamily(elapsed); break;
    case CELEBRATION_QBERT:     sceneDone = stepCelebrationQbert(elapsed);    break;
    case CELEBRATION_JOUST:     sceneDone = stepCelebrationJoust(elapsed);    break;
    case CELEBRATION_GRUNTS:    sceneDone = stepCelebrationGrunts(elapsed);   break;
    case CELEBRATION_FROGGER:   sceneDone = stepCelebrationFrogger(elapsed);  break;
    case CELEBRATION_GALAGA:    sceneDone = stepCelebrationGalaga(elapsed);   break;
    case CELEBRATION_DONKEY_KONG: sceneDone = stepCelebrationDonkeyKong(elapsed); break;
    case CELEBRATION_PLUMBER:   sceneDone = stepCelebrationPlumber(elapsed);  break;
    case CELEBRATION_SNAKE:     sceneDone = stepCelebrationSnake(elapsed);    break;
    case CELEBRATION_PONG:      sceneDone = stepCelebrationPong(elapsed);     break;
    default: sceneDone = true; break;
  }

  if (sceneDone)
    beginDragIn(true); // continue the celebration's left-to-right motion
}

// Begins the exit sequence (see stepIdleExit() below): call once, when the
// first real blind level arrives.
void beginIdleExit()
{
  idleExiting = true;
  idleExitStart = millis();
  lastIdleExitFrame = 0;
  for (uint8_t i = 0; i < 4; i++)
    idleExitDirUp[i] = random(2) == 0;
}

// Suits scroll off screen one at a time, each in the up/down direction
// chosen for it in beginIdleExit() - once the last one has fully exited,
// hands off to beginDragIn() to bring the blind text in. They don't come
// back; this plays once.
void stepIdleExit()
{
  if (millis() - lastIdleExitFrame < IDLE_FRAME_MS)
    return;
  lastIdleExitFrame = millis();

  unsigned long elapsed = millis() - idleExitStart;
  bool allDone = true;

  matrix.fillScreen(0);
  for (uint8_t i = 0; i < 4; i++)
  {
    long localElapsed = (long)elapsed - (long)i * IDLE_EXIT_PER_SUIT_MS;
    if (localElapsed >= (long)IDLE_EXIT_PER_SUIT_MS)
      continue; // this suit has already fully scrolled off - nothing to draw

    allDone = false;
    int16_t y = 0;
    if (localElapsed > 0)
    {
      float progress = (float)localElapsed / IDLE_EXIT_PER_SUIT_MS;
      int16_t travel = (int16_t)(progress * (MATRIX_HEIGHT + 8)); // enough to fully clear either edge
      y = idleExitDirUp[i] ? -travel : travel;
    }
    // localElapsed <= 0: this suit's turn hasn't come up yet - still docked at y=0.

    uint16_t color = matrix.Color(suitR[i], suitG[i], suitB[i]);
    matrix.drawBitmap(suitFinalX[i], y, suitBitmaps[i], 8, 8, color);
  }
  matrix.show();

  if (allDone)
  {
    idleExiting = false;
    beginDragIn();
  }
}

// Idle: shown from boot until the first blind level arrives. Suits sit
// docked in their slots and breathe independently (own phase offset per
// suit) so they pulse out of sync with each other. Brightness is scaled
// per-suit by computing a dimmed color directly, since matrix.setBrightness()
// is one global knob shared by the whole strip and can't vary suit to suit.
// Non-blocking, called every loop() while displayState == STATE_IDLE - hands
// off to stepIdleExit() once beginIdleExit() has been called.
void stepIdleAnimation()
{
  if (idleExiting)
  {
    stepIdleExit();
    return;
  }

  if (millis() - lastIdleFrame < IDLE_FRAME_MS)
    return;
  lastIdleFrame = millis();

  matrix.fillScreen(0);
  for (uint8_t i = 0; i < 4; i++)
  {
    unsigned long phase = (millis() + suitPhaseOffsetMs[i]) % IDLE_SUIT_HOLD_MS;
    float progress = (float)phase / (float)IDLE_SUIT_HOLD_MS;
    float breathe = 1.0f - fabsf(1.0f - 2.0f * progress); // triangle wave: 0 -> 1 -> 0
    float factor = IDLE_MIN_FACTOR + breathe * (1.0f - IDLE_MIN_FACTOR);

    uint16_t color = matrix.Color((uint8_t)(suitR[i] * factor),
                                   (uint8_t)(suitG[i] * factor),
                                   (uint8_t)(suitB[i] * factor));
    matrix.drawBitmap(suitFinalX[i], 0, suitBitmaps[i], 8, 8, color);
  }
  matrix.show();
}

// Paused animation: a persistent, slowly breathing amber "||" centered on
// the matrix, flanked by all four suits - dim and static (no animation of
// their own), so the breathing pause symbol is the only thing moving.
// Shown for as long as the timer reports paused, never timing out on its
// own. Brightness is scaled by computing a dimmed color directly (as in the
// idle animation) rather than matrix.setBrightness(). Non-blocking, called
// every loop() while displayState == STATE_PAUSED.
void stepPausedAnimation()
{
  if (millis() - lastPauseFrame < IDLE_FRAME_MS)
    return;
  lastPauseFrame = millis();

  unsigned long pausePhase = (millis() - pauseAnimStart) % PAUSE_BREATHE_PERIOD_MS;
  float pauseProgress = (float)pausePhase / (float)PAUSE_BREATHE_PERIOD_MS;
  float pauseBreathe = 1.0f - fabsf(1.0f - 2.0f * pauseProgress);
  float pauseFactor = PAUSE_MIN_FACTOR + pauseBreathe * (1.0f - PAUSE_MIN_FACTOR);
  uint16_t pauseColorNow = matrix.Color((uint8_t)(pauseR * pauseFactor),
                                         (uint8_t)(pauseG * pauseFactor),
                                         (uint8_t)(pauseB * pauseFactor));

  matrix.fillScreen(0);

  for (uint8_t i = 0; i < 4; i++)
  {
    uint16_t color = matrix.Color((uint8_t)(suitR[i] * PAUSED_SUIT_FACTOR),
                                   (uint8_t)(suitG[i] * PAUSED_SUIT_FACTOR),
                                   (uint8_t)(suitB[i] * PAUSED_SUIT_FACTOR));
    matrix.drawBitmap(pausedSuitX[i], 0, suitBitmaps[i], 8, 8, color);
  }

  const char *pauseSymbol = "||";
  int16_t pauseX = (MATRIX_WIDTH - fontStringWidth(pauseSymbol)) / 2;
  drawFontString(pauseX, pauseSymbol, pauseColorNow);
  matrix.show();
}

// ---------------------------------------------------------------------------
void loadColor()
{
  prefs.begin("pokerpod", true);
  currentColor = prefs.getUInt("color", 0);
  prefs.end();
  if (currentColor < 0 || currentColor >= numColors)
    currentColor = 0;
}

void saveColor()
{
  prefs.begin("pokerpod", false);
  prefs.putUInt("color", currentColor);
  prefs.end();
  Serial.printf("Saved color index: %d\n", currentColor);
}

// ---------------------------------------------------------------------------
void goToSleep()
{
  Serial.println("Going to sleep now");
  stopAllSounds();
  digitalWrite(AMP_SD_PIN, LOW); // amp off while asleep
  matrix.fillScreen(0);
  matrix.show();
  delay(200);

  // Cut power to the matrix to save current while asleep
  digitalWrite(MATRIX_POWER_PIN, LOW);

  // Wake when the sleep button is pressed again (active HIGH on BLING)
  if (esp_sleep_enable_ext0_wakeup((gpio_num_t)SLEEP_BUTTON, 1) != ESP_OK)
  {
    // No wake source could be armed - stay awake rather than sleeping forever.
    Serial.println("Could not arm wake source, staying awake");
    digitalWrite(MATRIX_POWER_PIN, HIGH);
    digitalWrite(AMP_SD_PIN, HIGH);
    return;
  }
  esp_deep_sleep_start();
}

// ---- Button callbacks ----
void onSleepButtonPress()
{
  goToSleep(); // BLING wakes via deep-sleep wake, re-running setup()
}

// Holding Button A for 3+ seconds during normal (already-awake) operation
// enters OTA update mode directly - no sleep/wake cycle involved, since that
// path depends on hardware deep-sleep wake behavior that's proven unreliable
// in practice. runOtaMode() itself falls back to normal operation on its own
// if it can't reach WiFi, so triggering this by accident is harmless.
void onSleepButtonLongPress()
{
  runOtaMode();
}

void onColorButtonPress()
{
  currentColor = (currentColor + 1) % numColors;
  saveColor();
  Serial.printf("Color change -> %d\n", currentColor);
}

void sendCmd(uint8_t cmd)
{
  cmdMsg m;
  m.cmd = cmd;
  esp_err_t result = esp_now_send(broadcastMac, (uint8_t *)&m, sizeof(m));
  Serial.println(result == ESP_OK ? "Command sent" : "Failed to send command");
}

// Flashes a short confirmation word, centered, as feedback for a remote
// command: fades in, holds, fades out - nothing snaps on/off abruptly.
// Blocking is fine here - it's a short, deliberate one-off, and whatever
// loop() would normally show resumes right after.
void showConfirmation(const char *text, uint16_t colorOverride = 0)
{
  int16_t w = strlen(text) * 6;
  int16_t x = (MATRIX_WIDTH - w) / 2;
  // Not pure white - all-channels-maxed white is the highest current-draw
  // color a pixel can show (see the blind-display palette's off-white/gold
  // pair, toned down for the same reason), and a solid word's worth of them
  // lit at once was showing up as scattered per-pixel color corruption even
  // with a proper power supply.
  uint16_t color = colorOverride ? colorOverride : matrix.Color(210, 210, 210);

  const uint16_t FADE_MS = 250;
  const uint16_t HOLD_MS = 900;
  const uint16_t STEP_MS = 20;

  auto drawFrame = [&](uint8_t brightness) {
    matrix.setBrightness(brightness);
    matrix.fillScreen(0);
    matrix.setCursor(x, 0);
    matrix.setTextColor(color);
    matrix.print(text);
    matrix.show();
  };

  for (uint16_t t = 0; t <= FADE_MS; t += STEP_MS)
  {
    drawFrame((uint8_t)((float)t / FADE_MS * MAX_BRIGHTNESS));
    delay(STEP_MS);
  }

  drawFrame(MAX_BRIGHTNESS);
  delay(HOLD_MS);

  for (uint16_t t = 0; t <= FADE_MS; t += STEP_MS)
  {
    drawFrame((uint8_t)(MAX_BRIGHTNESS - (float)t / FADE_MS * MAX_BRIGHTNESS));
    delay(STEP_MS);
  }

  matrix.setBrightness(MAX_BRIGHTNESS); // restore for whatever renders next
}

// Reads the battery voltage, or returns a negative value if no valid ADC
// sample could be taken.
//
// GPIO17 is on ADC2 (ADC2_CHANNEL_6), which the ESP32-S3 shares with the
// WiFi radio - and ESP-NOW keeps WiFi running the whole game. When WiFi wins
// the hardware arbitration, adc2_get_raw() returns an error, but Arduino core
// 2.0.7's analogRead()/analogReadMilliVolts() ignore that and return a junk
// sample (0, or 0xFFFF) that the old 16-sample average blended straight into
// the result. So this reads ADC2 directly, throws away every failed sample,
// and takes the median of the good ones.
//
// Also:
// - 6dB attenuation (~0-1750mV range) instead of the 11dB default: a full
//   pack puts only ~1.12V on the pin, which sits in 6dB's most linear,
//   best-calibrated region.
// - The 442K/160K divider has no filter capacitor, so the source is ~117K
//   and the ADC's sample capacitor needs time to recharge between
//   conversions; samples are spaced out and the first few are discarded.
float readBatteryVoltage()
{
  static bool adcReady = false;
  static adc2_channel_t channel;
  static esp_adc_cal_characteristics_t adcChars;
  if (!adcReady)
  {
    channel = (adc2_channel_t)(digitalPinToAnalogChannel(VBAT_SENSE_PIN) - SOC_ADC_MAX_CHANNEL_NUM);
    adc2_config_channel_atten(channel, ADC_ATTEN_DB_6);
    esp_adc_cal_characterize(ADC_UNIT_2, ADC_ATTEN_DB_6, ADC_WIDTH_BIT_12, 1100, &adcChars);
    adcReady = true;
  }

  const uint8_t WANTED = 31;   // odd, so the median is a single sample
  const uint8_t DISCARD = 3;   // first samples after the pin settles
  const uint16_t MAX_TRIES = 200;
  int samples[WANTED];
  uint8_t good = 0;
  uint8_t warm = 0;
  uint16_t failed = 0;
  for (uint16_t t = 0; t < MAX_TRIES && good < WANTED; t++)
  {
    int raw = 0;
    esp_err_t err = adc2_get_raw(channel, ADC_WIDTH_BIT_12, &raw);
    delayMicroseconds(300);
    if (err != ESP_OK || raw < 0 || raw > 4095)
    {
      failed++;
      continue;
    }
    if (warm < DISCARD)
    {
      warm++;
      continue;
    }
    samples[good++] = raw;
  }
  if (good == 0)
  {
    Serial.printf("Battery: no valid ADC2 samples (%u failed)\n", failed);
    return -1.0f;
  }

  // Insertion sort; good <= 31, so this is trivial.
  for (uint8_t i = 1; i < good; i++)
  {
    int v = samples[i];
    int8_t j = i - 1;
    while (j >= 0 && samples[j] > v)
    {
      samples[j + 1] = samples[j];
      j--;
    }
    samples[j + 1] = v;
  }
  int medianRaw = samples[good / 2];
  uint32_t pinMv = esp_adc_cal_raw_to_voltage(medianRaw, &adcChars);
  float volts = (pinMv * VBAT_DIVIDER_RATIO * VBAT_CAL_SCALE) / 1000.0f;

  // For calibration: compare this against a multimeter at the battery
  // terminals and set VBAT_CAL_SCALE = meter / reported.
  Serial.printf("Battery: raw median %d (min %d max %d, %u good, %u failed), pin %umV, %.3fV\n",
                medianRaw, samples[0], samples[good - 1], good, failed, pinMv, volts);
  return volts;
}

// Typical 1S LiPo discharge curve (voltage under light load -> remaining
// charge). Top end is deliberately generous: the charger terminates at 4.20V
// but the ADC/divider tolerance and LED load sag mean a full pack reads ~4.10-
// 4.15V here, so 4.15V+ counts as 100%. Bottom end is 3.30V = 0%: below that
// the pack is effectively empty (the knee drops fast) and the protection
// circuit / brownout is close.
uint8_t batteryPercentFromVoltage(float v)
{
  struct Point { float volts; uint8_t pct; };
  static const Point curve[] = {
    {3.30f, 0},  {3.60f, 5},  {3.69f, 10}, {3.71f, 15}, {3.73f, 20},
    {3.75f, 25}, {3.77f, 30}, {3.79f, 35}, {3.80f, 40}, {3.82f, 45},
    {3.84f, 50}, {3.85f, 55}, {3.87f, 60}, {3.91f, 65}, {3.95f, 70},
    {3.98f, 75}, {4.02f, 80}, {4.08f, 85}, {4.11f, 90}, {4.15f, 100},
  };
  const uint8_t N = sizeof(curve) / sizeof(curve[0]);
  if (v <= curve[0].volts) return 0;
  if (v >= curve[N - 1].volts) return 100;
  for (uint8_t i = 1; i < N; i++)
  {
    if (v <= curve[i].volts)
    {
      float span = curve[i].volts - curve[i - 1].volts;
      float frac = (v - curve[i - 1].volts) / span;
      return curve[i - 1].pct + (uint8_t)(frac * (curve[i].pct - curve[i - 1].pct));
    }
  }
  return 100;
}

// Briefly flashes the battery's voltage, then its estimated charge
// percentage - reuses showConfirmation()'s existing fade in/hold/fade out.
void showBatteryStatus()
{
  float volts = readBatteryVoltage();
  if (volts < 0)
  {
    showConfirmation("BAT ?");
    return;
  }

  char voltText[8];
  snprintf(voltText, sizeof(voltText), "%.2fV", volts);
  showConfirmation(voltText);

  // On USB the charger holds the battery near its charge voltage, so the
  // reading says nothing about how full the pack is - skip the percentage.
  if (digitalRead(USB_SENSE_PIN) == HIGH)
  {
    showConfirmation("CHARGE", matrix.Color(255, 0, 0));
    return;
  }

  char pctText[6];
  snprintf(pctText, sizeof(pctText), "%d%%", batteryPercentFromVoltage(volts));
  showConfirmation(pctText);
}

// ---------------------------------------------------------------------------
// Wireless firmware updates. Fill in your home network's credentials in
// include/secrets.h (gitignored - copy secrets.h.example if it's missing).
// Entered by holding Button A for 3+ seconds during normal operation (see
// onSleepButtonLongPress()) - deliberately not tied to the sleep/wake cycle,
// since deep-sleep EXT0 wake on this board has proven unreliable in practice
// and getting stuck there is much harder to recover from than a stray long
// press while awake. It joins that network, advertises itself as
// poker-bling.local via mDNS, and waits for an OTA flash from PlatformIO
// ("Upload" with upload_protocol = espota, or `pio run -t upload --upload-port
// poker-bling.local`) - no USB cable needed once it's off the bench. Deliberately
// separate from normal boot (rather than always-on) so ESP-NOW's channel,
// which the timer also relies on, is never disturbed during a real game -
// joining a home WiFi network can move the radio to whatever channel the
// router uses, and this mode never runs the ESP-NOW game logic at all.
// Returns to normal operation on its own if WiFi can't be reached within
// 20 seconds; once actually connected and waiting for a flash, it's resident
// until either an OTA upload completes or the board is reset.
const char *OTA_HOSTNAME = "poker-bling";

// Uses the standard built-in GFX font (matrix.print()), not the custom
// digit font (drawFontString/fontStringWidth) used for blind values - that
// font only defines 0-9, '.', 'K' and '|', so words like "WIFI" or "READY"
// would silently render as blank space (every letter falls back to a space
// glyph) rather than actually show anything.
void showOtaText(const char *text, uint16_t color)
{
  int16_t x = (MATRIX_WIDTH - (int16_t)strlen(text) * 6) / 2;
  matrix.fillScreen(0);
  matrix.setCursor(x, 0);
  matrix.setTextColor(color);
  matrix.print(text);
  matrix.show();
}

// How long to wait, once ready, for an actual OTA upload to start before
// giving up and resuming normal operation on its own.
const unsigned long OTA_READY_TIMEOUT_MS = 120000; // 2 minutes

// Bails out of OTA mode back to normal operation - shared by the button-
// cancel and both timeout paths below.
void cancelOtaMode(const char *text, uint16_t color, unsigned long holdMs)
{
  showOtaText(text, color);
  Serial.println("OTA mode: cancelled - resuming normal operation.");
  delay(holdMs);
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
}

void runOtaMode()
{
  uint16_t cyan = matrix.Color(0, 200, 255);
  uint16_t red = matrix.Color(255, 0, 0);
  uint16_t green = matrix.Color(0, 255, 0);

  stopAllSounds();

  // The long press that got us here is likely still being held at this
  // exact moment - wait for release before treating any further press as a
  // fresh "cancel", or this would immediately cancel itself.
  matrix.fillScreen(0);
  matrix.show();
  while (digitalRead(BUT_A) == HIGH)
    delay(10);

  showOtaText("WIFI", cyan);
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  WiFi.begin(OTA_WIFI_SSID, OTA_WIFI_PASSWORD);

  unsigned long startAttempt = millis();
  while (WiFi.status() != WL_CONNECTED)
  {
    if (digitalRead(BUT_A) == HIGH)
      return cancelOtaMode("CANCEL", red, 800);

    delay(300);
    if (millis() - startAttempt > 20000)
    {
      // Give up and fall back into normal operation rather than halting
      // forever - there's no power switch to recover a stuck battery-powered
      // board with, so an unrecoverable hang here would need a hardware
      // reset (or a USB reflash) just to use the device again.
      return cancelOtaMode("NO WIFI", red, 1500);
    }
  }
  Serial.print("OTA mode connected, IP: ");
  Serial.println(WiFi.localIP());

  ArduinoOTA.setHostname(OTA_HOSTNAME);

  int lastShownTenPct = -1; // forces the first (0%) redraw below to happen
  bool otaInProgress = false; // once true, an actual flash is underway - stop
                               // checking for cancel/timeout until it settles

  ArduinoOTA.onStart([&]() { otaInProgress = true; showOtaText("FLASH", cyan); });
  ArduinoOTA.onEnd([&]() { showOtaText("DONE", green); });
  ArduinoOTA.onError([&](ota_error_t error) { otaInProgress = false; showOtaText("ERROR", red); });
  ArduinoOTA.onProgress([&](unsigned int progress, unsigned int total) {
    // Only redraw every 10% - onProgress fires far more often than that
    // (once per data chunk), and redrawing on every call was both needless
    // and gave the flicker far more chances to show up on a fast-changing
    // display.
    int tenPct = (int)((progress * 100) / total) / 10;
    if (tenPct == lastShownTenPct)
      return;
    lastShownTenPct = tenPct;
    char pctText[6];
    snprintf(pctText, sizeof(pctText), "%d%%", tenPct * 10);
    showOtaText(pctText, cyan);
  });

  ArduinoOTA.begin(); // also starts mDNS - advertises poker-bling.local

  showOtaText("READY", green);
  Serial.printf("OTA ready - hostname: %s.local\n", OTA_HOSTNAME);

  unsigned long readyStart = millis();
  while (true)
  {
    ArduinoOTA.handle();
    if (!otaInProgress)
    {
      if (digitalRead(BUT_A) == HIGH)
        return cancelOtaMode("CANCEL", red, 800);
      if (millis() - readyStart > OTA_READY_TIMEOUT_MS)
        return cancelOtaMode("TIMEOUT", red, 1500);
    }
  }
}

void onPauseButtonPress()
{
#if !WIFI_DISABLED_TEST
  sendCmd(CMD_START_PAUSE);
#endif
  // Before the game has started this press can only mean "start" - and
  // with no timer around (or before its first broadcast) blindData is still
  // its {0, 0} default, so guessing the result here used to cut to "0 0".
  // Just ask the timer to start, show the battery while at it, and let the
  // timer's own broadcast move the display off the idle suits.
  if (!gameStarted)
  {
    showConfirmation("START");
    showBatteryStatus();
    return;
  }
  bool willBePaused = !blindData.paused;
  showConfirmation(willBePaused ? "PAUSE" : "START");
  if (willBePaused)
    showBatteryStatus();

  // Assume the command took effect immediately rather than briefly falling
  // back to the old (stale) display until the timer's own broadcast catches
  // up - which, since the timer only resends every 5 seconds, could
  // otherwise mean several seconds of showing the wrong thing.
  blindData.paused = willBePaused;
  if (willBePaused)
  {
    if (gameStarted)
    {
      finishCurrentTransition(); // same as a pause arriving from the timer
      displayState = STATE_PAUSED;
      pauseAnimStart = millis();
    }
  }
  else
  {
    // Resume exactly as if the timer had sent it: shows the value, or - if
    // a change arrived while paused or interrupted an alert - announces and
    // animates it.
    msg resumed = blindData;
    resumed.paused = false;
    processBlindMessage(resumed);
  }
}

// Local test-cycle mode: long-press Advance to step through the real blind
// schedule (the same 100/200 -> 10K/20K progression the paired
// MAX72XX-LED-Poker-Blind-Timer's own blinds[] table uses) locally, without
// touching WiFi/ESP-NOW at all - the radio keeps running and receiving real
// timer broadcasts exactly as normal, but while this is on, those broadcasts
// are received and silently dropped rather than applied (see loop() below),
// so a real update can't interrupt a review session; the next one after
// leaving test mode resyncs the display as usual. Toggled by a long-press
// specifically, not a double-tap, so a normal single Advance press during a
// real game never gains the wait-and-see delay attachDoubleClick() would add
// - see the comment by Button_Advance's setup below for why double-click is
// avoided everywhere else.
bool localTestMode = false;
uint8_t testLevelIndex = 0;
// Test mode feeds its fake levels through processBlindMessage(), which
// overwrites blindData/gameStarted - so the timer's real latest message is
// kept here (updated by loop() even while testing) and restored on exit.
msg liveBlindData = {0, 0, false, false, {0, 0}, LEVEL_UNKNOWN};
bool liveGameStarted = false;
// The timer's real 16 levels, then two more at 10K/20K to exercise the
// "advanced past the end of the schedule, same amounts" case (a random
// scene each - see msg.level). Fake messages carry the index as `level`.
const int testLevelSmall[] = {100, 200, 300, 400, 500, 600, 800, 1000, 1500, 2000, 3000, 4000, 5000, 6000, 8000, 10000, 10000, 10000};
const int testLevelBig[]   = {200, 400, 600, 800, 1000, 1200, 1600, 2000, 3000, 4000, 6000, 8000, 10000, 12000, 16000, 20000, 20000, 20000};
const uint8_t testLevelCount = sizeof(testLevelSmall) / sizeof(testLevelSmall[0]);
// Test mode auto-advances: once a level's animation has finished and the
// value is sitting on screen, it holds this long and then steps to the next
// level on its own. A short press of Advance skips ahead immediately, and the
// hold restarts from the new level. Pausing (Button D) holds the cycle,
// since it only counts down while in STATE_DISPLAY.
const unsigned long TEST_AUTO_ADVANCE_MS = 5000;
unsigned long testHoldStart = 0; // 0 = not yet counting for this level

void advanceTestLevel()
{
  testLevelIndex = (testLevelIndex + 1) % testLevelCount;
  testHoldStart = 0;
  msg fake = {testLevelSmall[testLevelIndex], testLevelBig[testLevelIndex], false, false, {0, 0}, testLevelIndex};
  processBlindMessage(fake);
}

// Called every loop(): runs the auto-advance countdown while in test mode.
void stepTestAutoAdvance()
{
  if (!localTestMode || displayState != STATE_DISPLAY)
  {
    testHoldStart = 0; // animating, paused, or not testing - don't count
    return;
  }
  if (testHoldStart == 0)
    testHoldStart = millis() | 1; // | 1 keeps it non-zero
  else if (millis() - testHoldStart >= TEST_AUTO_ADVANCE_MS)
    advanceTestLevel();
}

void onAdvanceButtonLongPress()
{
  localTestMode = !localTestMode;
  if (localTestMode)
  {
    testLevelIndex = 0;
    testHoldStart = 0;
    liveGameStarted = gameStarted;
    showConfirmation("TEST");
    msg fake = {testLevelSmall[0], testLevelBig[0], false, false, {0, 0}, 0};
    processBlindMessage(fake);
  }
  else
  {
    stopAllSounds();
    showConfirmation("LIVE");
    // Cut straight back to the timer's real last-known state (blinds and
    // paused flag) rather than leaving the final test level on screen -
    // and in blindData - until the next broadcast happens to arrive.
    blindData = liveBlindData;
    gameStarted = liveGameStarted;
    idleExiting = false;
    if (!gameStarted)
    {
      lastDisplayedSmall = -1;
      lastDisplayedBig = -1;
      lastDisplayedLevel = LEVEL_UNKNOWN;
      displayState = STATE_IDLE;
      return;
    }
    lastDisplayedSmall = blindData.small;
    lastDisplayedBig = blindData.big;
    lastDisplayedLevel = blindData.level;
    setDisplayText(formatNumber(blindData.small), formatNumber(blindData.big));
    displayState = blindData.paused ? STATE_PAUSED : STATE_DISPLAY;
    pauseAnimStart = millis();
  }
}

void onAdvanceButtonPress()
{
  if (localTestMode)
  {
    advanceTestLevel();
    return;
  }
#if WIFI_DISABLED_TEST
  // Bypass the timer round-trip entirely and cycle through a fixed sequence
  // instead of a single toggle, so repeated presses exercise both animation
  // paths: 100->150 and 300->100 keep the same digit count (plain odometer
  // roll), while 150->1000 and 1000->300 cross the K-notation digit-count
  // boundary (celebration).
  static const int fakeSmall[] = {100, 150, 1000, 300};
  static const int fakeBig[]   = {200, 300, 2000, 600};
  static uint8_t fakeIndex = 0;
  fakeIndex = (fakeIndex + 1) % 4;
  msg fake = {fakeSmall[fakeIndex], fakeBig[fakeIndex], false, false, {0, 0}, LEVEL_UNKNOWN};
  processBlindMessage(fake);
  return;
#endif
  // Don't advance before the timer has started the game (it reports paused
  // until its first start, but check gameStarted directly too, in case no
  // timer message has arrived yet) or while it's paused.
  if (!gameStarted || blindData.paused)
    return;
  sendCmd(CMD_ADVANCE_BLIND);
  showConfirmation("NEXT");
}

// ---------------------------------------------------------------------------
void setup(void)
{
  // The BLING's 320 LEDs are the documented source of running hot on this
  // board - CPU clock isn't the main driver of that heat, but dropping it
  // costs nothing here (no heavy computation, timing is all millis()-based)
  // so it's a safe, free reduction in the SoC's own contribution.
  setCpuFrequencyMhz(80);

  pinMode(MATRIX_POWER_PIN, OUTPUT);
  digitalWrite(MATRIX_POWER_PIN, HIGH);
  // goToSleep() cuts this pin to LOW before sleeping (to save current), so
  // every wake-from-deep-sleep re-run of setup() is a genuine cold start for
  // the matrix's power rail - unlike every other "restart" path (power
  // cycle, OTA reboot, a timer reset message), none of which ever touch this
  // pin. Give the rail a moment to settle before the first real draw; the
  // delay(200) below exists for Serial enumeration and isn't a substitute -
  // it's incidental timing, not a deliberate settle time for this.
  delay(50);

  pinMode(USB_SENSE_PIN, INPUT);
  pinMode(BUT_A, INPUT);
  pinMode(BUT_B, INPUT);
  pinMode(BUT_C, INPUT);
  pinMode(BUT_D, INPUT);

  Serial.begin(115200);
  delay(200);

  loadColor();
  setupAudio();

  matrix.begin();
  // Panel renders upside down relative to the TOP+LEFT wiring assumption
  // below (confirmed on hardware) - rotate 180 degrees to correct it.
  matrix.setRotation(2);
  matrix.setTextWrap(false);
  matrix.setBrightness(MAX_BRIGHTNESS);
  matrix.fillScreen(0);
  matrix.show();
  // A cold-started rail's first show() can still latch a garbled frame on a
  // WS2812 chain even after the delay above - a second all-off show() right
  // behind it is a standard, cheap way to flush that out before anything
  // real gets drawn.
  matrix.show();

  // Small / big complementary pairs (rough color-wheel opposites), cycled
  // together by Button C.
  smallColors[0] = matrix.Color(255, 220, 0);   bigColors[0] = matrix.Color(80, 0, 255);   // yellow / violet
  smallColors[1] = matrix.Color(0, 200, 255);   bigColors[1] = matrix.Color(255, 60, 0);   // cyan / red-orange
  smallColors[2] = matrix.Color(0, 255, 60);    bigColors[2] = matrix.Color(255, 0, 180);  // green / pink
  smallColors[3] = matrix.Color(255, 0, 0);     bigColors[3] = matrix.Color(0, 255, 255);  // red / cyan
  smallColors[4] = matrix.Color(255, 0, 255);   bigColors[4] = matrix.Color(0, 255, 0);    // magenta / green
  smallColors[5] = matrix.Color(255, 140, 0);   bigColors[5] = matrix.Color(0, 140, 255);  // orange / blue
  // Softer than pure white/full gold on purpose - all-channels-maxed white
  // was by far the highest total-current-draw color of the whole palette
  // (roughly 50% more than the next highest) and was the one pair reported
  // flickering, a classic sign of WS2812 voltage-sag rather than a color-
  // encoding bug (Adafruit_NeoMatrix's Color()/drawPixel() were checked
  // directly and are correct). Toned down here as a low-risk fix.
  smallColors[6] = matrix.Color(195, 200, 210); bigColors[6] = matrix.Color(220, 180, 0);  // off-white / gold

  // Standard "4-color deck" suit colors (as used by most online poker
  // rooms): hearts red, diamonds blue, clubs green, spades black. Black
  // can't be lit on an LED matrix, so spades use white instead. Stored as
  // raw components (not packed) so the idle animation can scale each
  // suit's brightness independently - see stepIdleAnimation().
  suitR[0] = 230; suitG[0] = 0;   suitB[0] = 0;    // heart   - red
  suitR[1] = 0;   suitG[1] = 90;  suitB[1] = 255;  // diamond - blue
  suitR[2] = 255; suitG[2] = 255; suitB[2] = 255;  // spade   - white (stands in for black)
  suitR[3] = 0;   suitG[3] = 200; suitB[3] = 60;   // club    - green
  pauseR = 255; pauseG = 140; pauseB = 0;          // amber

  Button_Sleep.attachClick(onSleepButtonPress);
  Button_Sleep.setPressMs(3000); // hold this long (instead of a quick click) to enter OTA mode
  Button_Sleep.attachLongPressStart(onSleepButtonLongPress);
  Button_Color.attachClick(onColorButtonPress);
  // Pause and advance are on separate buttons rather than single/double-click
  // on one, so there's no double-tap timing to get right - and with no
  // attachDoubleClick() on either, OneButton doesn't need to wait out a
  // window to see if a second tap is coming, so each fires immediately.
  // Advance's own long-press (see onAdvanceButtonLongPress above) doesn't
  // reintroduce that delay - a long-press threshold is just how long the
  // button stays held, not a wait-after-release window like double-click
  // needs, so a normal quick single click still fires the instant it's
  // released, same as Button_Sleep's OTA long-press below already proves.
  Button_Advance.attachClick(onAdvanceButtonPress);
  Button_Advance.setPressMs(1000); // hold this long to toggle local test-cycle mode
  Button_Advance.attachLongPressStart(onAdvanceButtonLongPress);
  Button_Pause.attachClick(onPauseButtonPress);

#if !WIFI_DISABLED_TEST
  WiFi.mode(WIFI_STA);
  WiFi.setSleep(false);
  delay(500);
  Serial.println(WiFi.macAddress());

  if (esp_now_init() != ESP_OK)
  {
    Serial.println("Error initializing ESP-NOW");
    return;
  }

  Serial.println("ESP-NOW-INIT complete");
  esp_now_register_recv_cb(OnDataRecv);

  // Register the broadcast address as a peer so this pod can send remote
  // commands without needing to know the timer's specific MAC.
  esp_now_peer_info_t broadcastPeer = {};
  memcpy(broadcastPeer.peer_addr, broadcastMac, 6);
  broadcastPeer.channel = 0;
  broadcastPeer.encrypt = false;
  if (esp_now_add_peer(&broadcastPeer) != ESP_OK)
    Serial.println("Failed to add broadcast ESP-NOW peer");
#else
  Serial.println("WIFI_DISABLED_TEST: radio never initialized - Advance button drives a local fake blind toggle");
#endif

  // STATE_IDLE by default - suits are simply drawn docked from the first frame.
}

// ---------------------------------------------------------------------------
void loop()
{
  if (newMessagePending)
  {
    msg m;
    portENTER_CRITICAL(&dataMux);
    m = pendingMessage;
    newMessagePending = false;
    portEXIT_CRITICAL(&dataMux);
    // Still drained even in local test mode (see onAdvanceButtonLongPress
    // above) so a real broadcast that arrived mid-review doesn't sit queued
    // and jump the display the instant test mode ends - it's just not
    // applied until then.
    if (!m.reset)
      liveBlindData = m;
    if (!localTestMode)
      processBlindMessage(m);
    else if (m.reset)
      liveGameStarted = false; // the timer restarted mid-review
  }

  Button_Sleep.tick();
  Button_Color.tick();
  Button_Advance.tick();
  Button_Pause.tick();

  switch (displayState)
  {
    case STATE_IDLE:        stepIdleAnimation();        break;
    case STATE_BLIND_ROLL:  stepBlindRoll();            break;
    case STATE_CELEBRATION: stepCelebrationAnimation(); break;
    case STATE_DRAG_IN:     stepDragIn();               break;
    case STATE_DISPLAY:     stepDisplay();              break;
    case STATE_PAUSED:      stepPausedAnimation();      break;
    case STATE_ALERT:       stepBlindAlert();           break;
  }

  stepTestAutoAdvance();
}
