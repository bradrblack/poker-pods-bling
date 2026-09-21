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
 *   is still too wide - nothing is ever clipped. When the blind level
 *   changes, the small and big numbers each roll vertically from the old
 *   value to the new one, like an odometer - unless the digit count
 *   changed (almost always because K-notation is being entered, left, or
 *   its precision changed, e.g. 500->1K), where there's no sensible
 *   digit-for-digit mapping to roll through. Those "bigger" transitions
 *   instead play a short classic-video-game celebration scene (currently
 *   Pac-Man, ported from Unexpected Maker's own BLING_WAKA example - see
 *   STATE_CELEBRATION below), after which the new blind text slides in
 *   from the right rather than just cutting in.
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
#define MAX_BRIGHTNESS     15   // ~6% of 255 - don't raise this much, keep the BLING (and your eyes) safe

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
typedef struct msg
{
  int small;
  int big;
  bool paused;
  bool reset; // true for one message when the timer itself was just reset/restarted
} msg;

msg blindData = {0, 0, false, false};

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

// OnDataRecv() runs on the WiFi/ESP-NOW task, a different FreeRTOS task from
// loop() - it must not touch String objects or other non-trivial shared
// state directly, since a read in loop() could race a concurrent write and
// see a torn/partial value (a plausible cause of stray-colored pixels).
// Instead it only stashes a raw copy here (guarded by a spinlock) and sets a
// flag; all the actual String work happens in processBlindMessage(), called
// from loop() - a single task, so no race.
portMUX_TYPE dataMux = portMUX_INITIALIZER_UNLOCKED;
volatile bool newMessagePending = false;
msg pendingMessage = {0, 0, false, false};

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
const uint8_t glyphKCols[]    = {0, 127, 127, 28, 54, 99, 65};
const uint8_t glyphPipeCols[] = {127};

const FontGlyph digitGlyphs[10] = {
  {5, glyph0Cols}, {3, glyph1Cols}, {5, glyph2Cols}, {5, glyph3Cols}, {5, glyph4Cols},
  {5, glyph5Cols}, {5, glyph6Cols}, {5, glyph7Cols}, {5, glyph8Cols}, {5, glyph9Cols},
};
const FontGlyph dotGlyph   = {1, glyphDotCols};
const FontGlyph kGlyph     = {7, glyphKCols};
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
enum DisplayState { STATE_IDLE, STATE_BLIND_ROLL, STATE_CELEBRATION, STATE_DRAG_IN, STATE_DISPLAY, STATE_PAUSED };
DisplayState displayState = STATE_IDLE;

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
  msg incoming = {0, 0, false, false};

  // Copy only as many bytes as were actually sent. A transmitter still on an
  // older, shorter struct sends fewer bytes than sizeof(incoming) now that
  // `paused`/`reset` have been added; copying sizeof(incoming) regardless
  // would read past the end of incomingData.
  size_t copyLen = sizeof(incoming);
  if (len >= 0 && (size_t)len < copyLen)
    copyLen = (size_t)len;
  memcpy(&incoming, incomingData, copyLen);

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
    gameStarted = false;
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
  lastDisplayedSmall = blindData.small;
  lastDisplayedBig = blindData.big;

  // STATE_IDLE is included too: the suit exit sequence (see beginIdleExit())
  // runs while displayState is still STATE_IDLE, and is just as vulnerable
  // to a same-value resend cutting it short. Safe to include - on the
  // genuine first-ever message, lastDisplayedSmall/Big are still their -1
  // sentinel default, so valuesChanged is always true there regardless.
  bool alreadyShowingThisValue = displayState == STATE_IDLE || displayState == STATE_DISPLAY ||
                                 displayState == STATE_BLIND_ROLL || displayState == STATE_CELEBRATION ||
                                 displayState == STATE_DRAG_IN;
  if (!valuesChanged && alreadyShowingThisValue)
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
  bool canRoll = gameStarted && displayState == STATE_DISPLAY &&
                 blindLayoutWidth(newSmall, newBig) <= MATRIX_WIDTH;

  if (isFirstDisplay)
  {
    // Leaving the idle suits for the very first real blind level: they
    // scroll off (see beginIdleExit()), then it slides in from the right
    // rather than cutting to text.
    rollFinalSmall = newSmall;
    rollFinalBig = newBig;
    beginIdleExit();
  }
  else if (canRoll)
    startBlindRoll(newSmall, newBig);
  else
  {
    setDisplayText(newSmall, newBig);
    displayState = STATE_DISPLAY;
  }

  gameStarted = true;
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

  if (scrollNeeded)
  {
    scrollText = smallStr + " " + bigStr + "   ";
    textPixelWidth = fontStringWidth(scrollText);
    scrollX = MATRIX_WIDTH;
  }
  else
  {
    smallDisplay = smallStr;
    bigDisplay = bigStr;
    smallDisplayX = (MATRIX_WIDTH - totalWidth) / 2;
    bigDisplayX = smallDisplayX + fontStringWidth(smallStr) + fontStringWidth(" ");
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

  rollUseCelebration = (smallDisplay.length() != newSmall.length()) ||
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
  CELEBRATION_GRUNTS,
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

void startCelebration()
{
  // Cycling through every candidate in a fixed order for review, rather than
  // randomly, so each Advance press shows the next one in sequence - easier
  // to evaluate all of them back to back, and it means a full 100/200->10K/20K
  // game plays every scene here exactly once (that real progression triggers
  // 7 celebrations - see the 7 entries below). Asteroids (thin hand-plotted
  // vector lines), Centipede (spindly cropped legs) and Arkanoid (a plain
  // paddle, the least game-specific of the bunch) are still out - fine
  // details or a weak fit that didn't earn a slot once there were 7 stronger
  // scenes to cycle through instead. Once everything here is confirmed good,
  // switch this to random.
  static const CelebrationId celebrationSequence[] = {
    CELEBRATION_PACMAN, CELEBRATION_INVADERS, CELEBRATION_ROBOTRON_FAMILY,
    CELEBRATION_ROBOTRON, CELEBRATION_QBERT, CELEBRATION_JOUST, CELEBRATION_GRUNTS,
  };
  static uint8_t celebrationIndex = 0;
  activeCelebration = celebrationSequence[celebrationIndex];
  celebrationIndex = (celebrationIndex + 1) % (sizeof(celebrationSequence) / sizeof(celebrationSequence[0]));
  celebrationGhostColor = ghostColorChoices[random(4)];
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
const uint16_t PROGMEM shipSprite[] = { 0x00, 0x80, 0xe0, 0xfc, 0xff, 0xfc, 0xe0, 0x80 };
const uint8_t UFO_WIDTH = 14;
const uint16_t PROGMEM ufoSprite[] = {
  0x00, 0x00, 0x07, 0x80, 0x07, 0x80, 0x1f, 0xe0, 0x3f, 0xf0, 0xff, 0xfc, 0x3f, 0xf0, 0x1f, 0xe0,
};

void drawMonoSprite(int16_t x, const uint16_t *bitmap, uint8_t w, uint16_t color)
{
  matrix.drawBitmap(x, 0, (const uint8_t *)bitmap, w, 8, color);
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

// Centipede: two segments (matching the invaders' 2-sprite formation, for
// the same peak-pixel-count reason) marching across together, legs
// alternating in sync. Cropped pixel-for-pixel from the arcade General
// Sprites sheet on spriters-resource.com (not redrawn) at native 16x8 size -
// fits the 8px height with no cropping needed. Both use the real "head"
// segment sprite (the only variant ported so far) rather than mixing in a
// separate plain-body sprite.
const uint8_t CENTIPEDE_SEG_WIDTH = 16;
const uint16_t PROGMEM centipedeSegA[] = {
  0xfff8, 0x0000, 0xfff8, 0x0000, 0x0000, 0xf800, 0xfff8, 0xf800, 0x0000, 0x0000, 0xfff8, 0x0000, 0xfff8, 0x0000, 0x0000, 0x0000,
  0x0000, 0xfff8, 0x0000, 0x0000, 0xf800, 0xf800, 0xfff8, 0xf800, 0xf800, 0x0000, 0x0000, 0xfff8, 0x0000, 0x0000, 0x0000, 0x0000,
  0x0000, 0xfff8, 0xfff8, 0x0000, 0x0000, 0xfff8, 0xfff8, 0xfff8, 0x0000, 0x0000, 0xfff8, 0xfff8, 0x0000, 0xfff8, 0xfff8, 0xfff8,
  0x0000, 0x0000, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0x0000, 0x0000, 0xfff8, 0x0000, 0xfff8,
  0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0xfff8,
  0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0xfff8, 0xfff8,
  0x0000, 0x0000, 0x0000, 0x0000, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0x0000,
  0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0x0000,
};
const uint16_t PROGMEM centipedeSegB[] = {
  0xfff8, 0x0000, 0xfff8, 0x0000, 0x0000, 0xf800, 0xfff8, 0xf800, 0x0000, 0x0000, 0xfff8, 0x0000, 0xfff8, 0x0000, 0x0000, 0x0000,
  0x0000, 0xfff8, 0x0000, 0x0000, 0xf800, 0xf800, 0xfff8, 0xf800, 0xf800, 0x0000, 0x0000, 0xfff8, 0x0000, 0x0000, 0x0000, 0x0000,
  0x0000, 0xfff8, 0xfff8, 0x0000, 0x0000, 0xfff8, 0xfff8, 0xfff8, 0x0000, 0x0000, 0xfff8, 0xfff8, 0x0000, 0xfff8, 0xfff8, 0xfff8,
  0x0000, 0x0000, 0xfff8, 0xfff8, 0x0000, 0xfff8, 0xfff8, 0xfff8, 0x0000, 0xfff8, 0xfff8, 0x0000, 0x0000, 0xfff8, 0x0000, 0xfff8,
  0x0000, 0x0000, 0x0000, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0x0000, 0x0000, 0x0000, 0xfff8, 0x0000, 0x0000,
  0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0xfff8, 0xfff8, 0xfff8, 0x0000, 0x0000, 0x0000, 0x0000, 0xfff8, 0xfff8,
  0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8,
  0xfff8, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8, 0xfff8,
};

void drawCentipedeSegment(int16_t x, bool frameB)
{
  const uint16_t *frame = frameB ? centipedeSegB : centipedeSegA;
  for (uint8_t row = 0; row < 8; row++)
    for (uint8_t col = 0; col < CENTIPEDE_SEG_WIDTH; col++)
    {
      uint16_t color = pgm_read_word(&frame[row * CENTIPEDE_SEG_WIDTH + col]);
      if (color != 0x0000)
        matrix.drawPixel(x + col, row, color);
    }
}

const int16_t CENTIPEDE_FORMATION_WIDTH = CENTIPEDE_SEG_WIDTH + 1 + CENTIPEDE_SEG_WIDTH; // = 33
const uint16_t CENTIPEDE_SPEED_MS = 45;  // matches the blind text's rate, same as other celebrations
const uint16_t CENTIPEDE_STEP_MS = 300;  // ms between marching-leg frame swaps
const int16_t CENTIPEDE_TEXT_LEAD_PX = 16;

bool stepCelebrationCentipede(unsigned long elapsed)
{
  int16_t formationX = -CENTIPEDE_FORMATION_WIDTH + (int16_t)(elapsed / CENTIPEDE_SPEED_MS);
  bool formationGone = formationX > MATRIX_WIDTH;

  const unsigned long CENTIPEDE_TEXT_MS = (unsigned long)MATRIX_WIDTH * CENTIPEDE_SPEED_MS;
  unsigned long textStartElapsed = (unsigned long)(MATRIX_WIDTH - CENTIPEDE_TEXT_LEAD_PX + CENTIPEDE_FORMATION_WIDTH) * CENTIPEDE_SPEED_MS;
  bool textStarted = elapsed >= textStartElapsed;
  unsigned long textElapsed = textStarted ? elapsed - textStartElapsed : 0;
  bool textDone = textStarted && textElapsed >= CENTIPEDE_TEXT_MS;

  matrix.fillScreen(0);

  if (!formationGone)
  {
    bool frameB = (elapsed / CENTIPEDE_STEP_MS) % 2 == 1;
    drawCentipedeSegment(formationX, frameB);
    drawCentipedeSegment(formationX + CENTIPEDE_SEG_WIDTH + 1, frameB);
  }

  if (textStarted)
  {
    float progress = (float)textElapsed / CENTIPEDE_TEXT_MS;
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

// Dig Dug: tunnels left to right through a speckled "dirt" field (generated
// from x/y so no stored grid is needed), leaving a black tunnel behind him,
// then a brief inflate-pop flash at the end (his signature attack).
const uint16_t DIGDUG_TOTAL_MS = 1800;
const uint16_t DIGDUG_POP_MS = 300;

bool dirtAt(int16_t x, int16_t y)
{
  return ((x * 7 + y * 13) % 5) == 0;
}

bool stepCelebrationDigdug(unsigned long elapsed)
{
  if (elapsed >= DIGDUG_TOTAL_MS)
    return true;

  unsigned long digMs = DIGDUG_TOTAL_MS - DIGDUG_POP_MS;
  unsigned long digElapsed = (elapsed < digMs) ? elapsed : digMs;
  int16_t digX = -4 + (int16_t)(digElapsed / 40);

  matrix.fillScreen(0);
  uint16_t dirtColor = matrix.Color(120, 70, 20);
  for (int16_t x = 0; x < MATRIX_WIDTH; x++)
    if (x > digX) // everything Dig Dug has already tunneled through stays clear
      for (int16_t y = 0; y < MATRIX_HEIGHT; y++)
        if (dirtAt(x, y))
          matrix.drawPixel(x, y, dirtColor);

  if (elapsed < digMs)
  {
    matrix.fillRect(digX, 3, 2, 2, matrix.Color(0, 180, 255));
  }
  else
  {
    float progress = (float)(elapsed - digMs) / DIGDUG_POP_MS;
    int16_t radius = 1 + (int16_t)(progress * 4.0f);
    matrix.fillCircle(digX, 4, radius, matrix.Color(255, 255, 0));
  }

  matrix.show();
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

// Averages several calibrated ADC reads to smooth out sample-to-sample
// noise, then scales the sensed pin voltage back up by the divider ratio.
float readBatteryVoltage()
{
  const uint8_t SAMPLES = 16;
  uint32_t sumMv = 0;
  for (uint8_t i = 0; i < SAMPLES; i++)
    sumMv += analogReadMilliVolts(VBAT_SENSE_PIN);
  float pinMv = (float)sumMv / SAMPLES;
  return (pinMv * VBAT_DIVIDER_RATIO * VBAT_CAL_SCALE) / 1000.0f;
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
  uint8_t pct = batteryPercentFromVoltage(volts);

  char voltText[8];
  snprintf(voltText, sizeof(voltText), "%.2fV", volts);
  char pctText[6];
  snprintf(pctText, sizeof(pctText), "%d%%", pct);

  showConfirmation(voltText);
  showConfirmation(pctText);
  if (digitalRead(USB_SENSE_PIN) == HIGH)
    showConfirmation("CHARGE", matrix.Color(255, 0, 0));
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
      displayState = STATE_PAUSED;
      pauseAnimStart = millis();
    }
  }
  else
  {
    matrix.setBrightness(MAX_BRIGHTNESS);
    setDisplayText(formatNumber(blindData.small), formatNumber(blindData.big));
    displayState = STATE_DISPLAY;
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
const int testLevelSmall[] = {100, 200, 300, 400, 500, 600, 800, 1000, 1500, 2000, 3000, 4000, 5000, 6000, 8000, 10000};
const int testLevelBig[]   = {200, 400, 600, 800, 1000, 1200, 1600, 2000, 3000, 4000, 6000, 8000, 10000, 12000, 16000, 20000};
const uint8_t testLevelCount = sizeof(testLevelSmall) / sizeof(testLevelSmall[0]);

void onAdvanceButtonLongPress()
{
  localTestMode = !localTestMode;
  if (localTestMode)
  {
    testLevelIndex = 0;
    showConfirmation("TEST");
    msg fake = {testLevelSmall[0], testLevelBig[0], false, false};
    processBlindMessage(fake);
  }
  else
  {
    showConfirmation("LIVE");
    // Cut straight back to the timer's real last-known state rather than
    // leaving the final test level on screen until the next broadcast
    // happens to arrive (every 5s at most, but no need to wait that long).
    setDisplayText(formatNumber(blindData.small), formatNumber(blindData.big));
    displayState = STATE_DISPLAY;
  }
}

void onAdvanceButtonPress()
{
  if (localTestMode)
  {
    testLevelIndex = (testLevelIndex + 1) % testLevelCount;
    msg fake = {testLevelSmall[testLevelIndex], testLevelBig[testLevelIndex], false, false};
    processBlindMessage(fake);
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
  msg fake = {fakeSmall[fakeIndex], fakeBig[fakeIndex], false, false};
  processBlindMessage(fake);
  return;
#endif
  if (blindData.paused)
    return; // don't advance the blind level while paused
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
    if (!localTestMode)
      processBlindMessage(m);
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
  }
}
