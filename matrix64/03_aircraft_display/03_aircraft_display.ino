// Aircraft Overhead Display -- production firmware for the Waveshare
// ESP32-S3-RGB-Matrix board driving a 64x64 HUB75 panel.
//
// Run Waveshare's own stock panel examples first (see README "Firmware
// setup") to confirm the panel itself lights up correctly before this --
// this sketch adds a richer JSON payload/layout on top of the same panel
// config and double-buffer/flip pattern validated there.
//
// Dumb display: the board stores no airline icons and has no SD card
// dependency. Every /api/display push from n8n carries the icon's pixels
// inline (iconData: 24x24 little-endian RGB565, base64 -- the n8n
// airline_icons data table's icon24 column), decoded once per push into a
// single buffer. A new or changed logo is just a new table row upstream; the
// firmware never needs to know which airlines exist. (Up to 1.2.x, icons were
// preloaded from SD into PSRAM and synced from a remote manifest -- all of
// that is gone.)
//
// Payload from the n8n workflow's Build Payload (Matrix64) node:
//   {
//     "flight": "SQ123", "airline": "Singapore Airlines",
//     "altitudeFt": 35000, "speedKt": 480, "verticalRateFpm": -650,
//     "originCode": "SIN", "destCode": "KUL", "progress": 0.42,
//     "originCity": "Singapore Changi Airport",
//     "destCity": "Kuala Lumpur International Airport",
//     "icon": "sq_logo", "iconData": "<1536 base64 chars>",
//     "make": "Airbus", "modelShort": "A388", "tail": "9V-SKA"
//   }
// speedKt/verticalRateFpm/progress/iconData are optional -- null (or
// absent) just omits that element, doesn't break the display. "icon" (the
// logo code) is ignored; n8n still sends it for older firmware.
//
// Rendering: everything is drawn into an off-screen GFXcanvas16 (same
// draw calls as the real panel -- setCursor/print/drawRGBBitmap all work
// on it identically), then blitted onto the physical display each frame.
// This also means the exact same frame can be served over HTTP as a BMP
// for debugging (see /debug/screenshot.bmp below) instead of needing to
// photograph the panel.
//
// Scroll policy: every line scrolls ONLY if it doesn't fit its available
// width statically (see scrollIfNeeded() below) -- except the city-name
// line, which always scrolls (full airport names routinely exceed 64px
// even alone, so there's no meaningful "fits" case for it).
//
// Five sections, each 6x8px/char size-1 text, separated by a 2px SECTION_GAP
// (see the layout #defines) so the leftover space on a 64px panel is spent
// as even breathing room instead of one dead gap or an oversized last row:
//
//  y  0- 7: airline name, full width, e.g. "Singapore Airlines"
//  y 10-17: flight number + altitude + climb/descend + speed, full width,
//           e.g. "SQ123   35000ft▲ 480kt" (green ▲ climbing, amber ▼
//           descending -- CP437 glyphs 0x1E/0x1F of the built-in GFX font --
//           omitted within +-200ft/min of level)
//  y 20-43: icon (24x24, left-aligned) with, to its right:
//             y 20: make (manufacturer), e.g. "Airbus"
//             y 28: modelShort (short ICAO type code), e.g. "A320"
//             y 36: tail (registration), e.g. "9V-SMA" -- three 8px rows
//                   exactly fill the icon's 24px; a typical 6-char
//                   registration exactly fills the column's width
//           (airframe age would go here too, but no data source has it --
//           adsbdb's /v0/aircraft/{icao24} has no build-date field)
//  y 46-53: route: origin code flush left, destination flush right, and a
//           track between them with a ► marker at "progress" (share of
//           the trip flown; centered when absent), e.g. "SIN --►.... KUL"
//  y 56-63: origin -> destination city names (ALWAYS scrolling) -- ends
//           exactly at the panel's bottom edge
//
// Libraries required (Arduino Library Manager):
//   - "ESP32 HUB75 LED MATRIX PANEL DMA Display" by mrfaptastic
//   - "ArduinoJson" by Benoit Blanchon
// (WebServer.h, FS.h, FFat.h, Preferences.h all ship with the esp32 core
// -- no install)
//
// WiFi and admin credentials are set on the board itself (setup.ino: a setup
// hotspot + page on first boot), so the same compiled image works for anyone
// and can be published as a release. secrets.h (copy secrets.h.example) is
// optional: its values are copied to the board on first boot.

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <ArduinoJson.h>
#include <ESP32-HUB75-MatrixPanel-I2S-DMA.h>
#include <Adafruit_GFX.h>
#include <Fonts/TomThumb.h>
#include <time.h>
#include <atomic>
#include <climits>
#include <mbedtls/base64.h>
#include "FS.h"
#include "FFat.h"
#include <Update.h>
#include <Preferences.h>
#include <esp_task_wdt.h>
#include <ESPmDNS.h>
#include "esp_system.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#if __has_include("secrets.h")
#include "secrets.h"
#endif
#include "logic.h"
#include "playlist_entry.h"

// Optional signed OTA: ota_public_key.h next to this sketch (generated by the
// core's tools/bin_signing.py --extract-pubkey ... --out ota_public_key.pem,
// which writes PUBLIC_KEY/PUBLIC_KEY_LEN; gitignored -- see README "Signed
// OTA"). With it, /api/ota only accepts RSA-signed images from the matching
// private key (build_opt.h compiles the Update library with -DUPDATE_SIGN).
// Without it, OTA works unsigned as before.
#if __has_include("ota_public_key.h")
#include "ota_public_key.h"
#define OTA_SIGNED 1
#else
#define OTA_SIGNED 0
#endif

// Explicit forward declaration: Arduino's automatic function-prototype
// generation (ctags-based) appears to stop working correctly for the rest
// of the file once it hits setupWatchdog()'s designated-initializer struct
// literal (esp_task_wdt_config_t wdtConfig = { .timeout_ms = ..., ... }) --
// a known ctags limitation with that syntax, confirmed by this exact
// symptom (a "not declared in this scope" error for a function that's
// defined later in the file, the normal case auto-prototyping exists to
// handle). applyBrightnessForTime() is called from handleConfig(), which
// is defined earlier in the file than it is -- hence needing this. If a
// similar error shows up for some other function added after this point,
// the fix is the same: add its prototype here too.
void applyBrightnessForTime();
bool requireAuth(bool isWrite = true);
void addSecurityHeaders();
// setup.ino (first-run WiFi setup)
void loadCredentials();
void startSetupAp();
void serviceSetupAp(bool wifiUp);
bool captiveRedirect();
bool sameSecret(const String &a, const String &b);
void drawSetupScreen();
bool fromSetupAp();
void handleSetupPage();
void handleSetupJs();
void handleSetupSave();
void drawBootScreen(const char *step, const String &detail);
// Overrides the core's weak C function (see the OTA rollback section).
extern "C" bool verifyRollbackLater();

// Every Serial.print*() call in this file goes through consoleLog instead
// (see the class below) -- same output over USB Serial, plus a ring buffer
// so the admin page's log viewer (GET /api/log) can show the tail of it
// without a separate UART reader. Print's own printf/print/println are
// implemented in terms of write(), so overriding just write() here gets
// every existing call site working via a simple s/Serial\./consoleLog./
// rename, no call-site rewrites needed.
// Bump this on every change you flash (major.minor.patch) -- shown in the
// admin console's footer (see handleStatus()) so it's obvious at a glance
// which build a board is running, and used by /api/ota's downgrade guard
// below (see parseVersion()/isVersionOlder()). Not read from a git tag or
// any build-time codegen -- this is a plain Arduino sketch with no such
// step -- so it's a plain literal you edit by hand alongside the change.
#define FIRMWARE_VERSION "1.9.0"

#define LOG_BUFFER_SIZE 4096
class Logger : public Print {
public:
  void begin(unsigned long baud) { Serial.begin(baud); }
  size_t write(uint8_t c) override {
    buf[head] = c;
    head = (head + 1) % LOG_BUFFER_SIZE;
    if (count < LOG_BUFFER_SIZE) count++;
    return Serial.write(c);
  }
  using Print::write; // pulls in the (const uint8_t*, size_t) overload, which
                       // Print implements as a loop over write(uint8_t) above

  // Returns the buffered log in chronological order (oldest first).
  String getTail() {
    String out;
    out.reserve(count);
    size_t start = (count < LOG_BUFFER_SIZE) ? 0 : head;
    for (size_t i = 0; i < count; i++) {
      out += buf[(start + i) % LOG_BUFFER_SIZE];
    }
    return out;
  }

private:
  char buf[LOG_BUFFER_SIZE];
  size_t head = 0;
  size_t count = 0;
};
Logger consoleLog;

// ESP32 Arduino core's built-in trusted-CA bundle (Mozilla's root store,
// baked into the firmware at build time) -- used instead of
// WiFiClientSecure::setInsecure() so the timezone lookup's HTTPS requests
// get real certificate validation. Requires arduino-esp32 core >=2.0 (CONFIG_MBEDTLS_CERTIFICATE_BUNDLE,
// on by default). NetworkClientSecure::useBuiltinCACertBundle() attaches it
// directly -- no manual symbol/size plumbing needed (core >=3.x removed the
// single-arg setCACertBundle(bundle) overload this used to call).

// Optional build-time credentials (secrets.h). They only seed the board's
// stored ones (loadCredentials()); a board with none stored and none built
// in starts the setup hotspot. "changeme" means "no admin password": writes
// stay refused until one is set (see usingDefaultCreds()).
#ifndef WIFI_SSID
#define WIFI_SSID ""
#endif
#ifndef WIFI_PASSWORD
#define WIFI_PASSWORD ""
#endif
#ifndef ADMIN_USER
#define ADMIN_USER "admin"
#endif
#ifndef ADMIN_PASSWORD
#define ADMIN_PASSWORD "changeme"
#endif

// Timezone offset from UTC in seconds. This is now resolved automatically at
// boot via IP-geolocation (fetchTimezoneOffset(), called from setupNTP()) --
// no more reflashing just because the board moved to a new HOME_LAT/HOME_LON.
// SGT (UTC+8) is kept only as the fallback if that lookup fails (offline,
// API down, etc.) -- matches the HOME_LAT/HOME_LON in
// matrix64_aircraft_workflow.json as of this build.
#define TIMEZONE_OFFSET_SEC_FALLBACK 28800

// The panel (64x64, 64x32, 80x40 or 96x48) is chosen on the admin console's
// Config tab and applies on reboot; its size and layout are runtime values
// (panelW/panelH/layout below, set by setupMatrix()). This is only the
// default for a board that has never been configured.
// Release builds make one first-flash image per size, passing
// -DDEFAULT_PANEL_W=64 -DDEFAULT_PANEL_H=32 etc., so a fresh board's setup
// screen is readable on its own panel. A saved choice always wins.
#if defined(DEFAULT_PANEL_W) && defined(DEFAULT_PANEL_H)
#define MFW_STR2(x) #x
#define MFW_STR(x) MFW_STR2(x)
#define DEFAULT_PANEL MFW_STR(DEFAULT_PANEL_W) "x" MFW_STR(DEFAULT_PANEL_H)
#else
#define DEFAULT_PANEL "64x64"
#endif
#define PANEL_CHAIN 1

// 0 = no rotation, 1 = 90 deg, 2 = 180 deg, 3 = 270 deg
#define DISPLAY_ROTATION 0

// The logo as pushed: 24x24 RGB565. Layouts with a 16px logo scale it down
// (mfw::downscaleIcon24to16()).
#define ICON_SIZE 24
#define ICON_BYTES (ICON_SIZE * ICON_SIZE * 2)

// Where every row goes on the chosen panel: mfw::layoutFor() in logic.h
// (the 64x64 layout is the original five sections with 2px gaps; the
// smaller panels use a 16px logo and fold rows together).
int panelW = 64, panelH = 64;
mfw::Layout layout;

// The one icon currently on screen, decoded from the last push's iconData.
// Plain internal RAM -- it's 1152 bytes, no need for PSRAM now that there's
// no library of hundreds of icons to hold.
uint16_t iconBuf[ICON_SIZE * ICON_SIZE];
bool hasIcon = false;

// Accent colors (RGB565). Shape carries the meaning, color reinforces it --
// the arrows still read at a glance on a dimmed night-mode panel or for a
// color-blind viewer.
#define RGB565(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
#define COLOR_CLIMB RGB565(0x3E, 0xE0, 0x8A)   // green -- same as the TC002 route text
#define COLOR_DESCEND RGB565(0xFF, 0xB0, 0x00) // amber
#define COLOR_ROUTE_MARKER RGB565(0x3E, 0xE0, 0x8A)
#define COLOR_TRACK_FLOWN RGB565(0x60, 0x60, 0x60)
#define COLOR_TRACK_AHEAD RGB565(0x38, 0x38, 0x38)
#define COLOR_EMERGENCY RGB565(0xFF, 0x30, 0x30)   // red -- the flight row during a 7500/7600/7700 squawk
#define COLOR_OVERHEAD RGB565(0x3E, 0xE0, 0x8A)    // green -- the "overhead now" border blink
#define COLOR_RADAR_RING RGB565(0x10, 0x50, 0x28)
#define COLOR_RADAR_SWEEP RGB565(0x10, 0x68, 0x30)
#define COLOR_RADAR_TEXT RGB565(0xA0, 0xA0, 0xA0)  // compass, distance and count, heading ticks
#define COLOR_RARE RGB565(0xFF, 0xC0, 0x20)        // gold -- the rare-aircraft border

// CP437 glyphs in Adafruit GFX's built-in 6x8 font (glcdfont.c) -- one byte
// and one 6px cell each, so the length*6 width math everywhere still holds.
#define GLYPH_ROUTE_MARKER '\x10' // right-pointing filled triangle
#define GLYPH_CLIMB '\x1E'        // up-pointing filled triangle
#define GLYPH_DESCEND '\x1F'      // down-pointing filled triangle

MatrixPanel_I2S_DMA *dma_display = nullptr;
// The frame (panelW x panelH) and a one-row scratch canvas (panelW x 8):
// every text row is drawn into the scratch canvas, then copied into its
// region of the frame, so a scrolling name is clipped to its own column and
// never sweeps across the logo. Allocated by setupMatrix() for the chosen panel.
GFXcanvas16 *canvas = nullptr;
GFXcanvas16 *rowCanvas = nullptr;
WebServer server(80);
uint16_t textColor;

// Runtime-configurable settings (Preferences/NVS namespace "mf") -- separate
// from the WiFi + admin credentials (also NVS, see setup.ino). These are meant to be changed live
// via the admin page (GET/POST /) without a reflash: seeded from sensible
// defaults on first boot, then read back from NVS on every boot after.
Preferences prefs;
// Credentials, from NVS (seeded from secrets.h if built with one) -- see
// loadCredentials() in setup.ino.
String wifiSsid;
String wifiPass;
String adminUser;
String adminPass;
// Setup hotspot + captive portal (setup.ino).
DNSServer dnsServer;
bool setupApActive = false;
String setupApName;
String setupApPass;
unsigned long setupRebootAt = 0;   // millis() to reboot at after a setup save; 0 = none
unsigned long wifiDownSince = 0;   // when the STA link last went down; 0 = up
String cfgHostname;          // WiFi.setHostname() -- takes effect on next boot
uint8_t cfgBrightness;       // dma_display->setBrightness8() -- live immediately (day/default value)
bool cfgTzOverrideEnabled;   // true = skip fetchTimezoneOffset(), use cfgTzOverrideOffsetSec
long cfgTzOverrideOffsetSec; // manual UTC offset in seconds, only used if the above is true
String cfgTzRule;            // the chosen zone's POSIX daylight-saving rule; wins over the offset. "" = none
String cfgTzZone;            // its name, for the Config tab
bool cfgNightModeEnabled;    // true = dim to cfgNightBrightness between cfgNightStartHour/EndHour
uint8_t cfgNightBrightness;  // brightness during the night window
uint8_t cfgNightStartHour;   // 0-23, local time (per the resolved/overridden timezone)
uint8_t cfgNightEndHour;     // 0-23 -- start > end means the window spans midnight (e.g. 23 -> 6)
String cfgNtpServer;         // setupNTP()'s primary NTP server (hostname or bare IP) -- editable
                              // from the Config tab; the secondary ("time.nist.gov") stays fixed as
                              // a hardcoded fallback. Useful when pool.ntp.org is blocked/slow on a
                              // given network, or to point at a LAN NTP server instead.

#define DEFAULT_HOSTNAME "miniflightwall"
#define DEFAULT_BRIGHTNESS 60
#define DEFAULT_NIGHT_BRIGHTNESS 10
#define DEFAULT_NIGHT_START_HOUR 23
#define DEFAULT_NIGHT_END_HOUR 6
#define DEFAULT_NTP_SERVER "pool.ntp.org"
// Rare-aircraft alerts (Config tab): opt-in. Default watch list: the A380,
// 747-8/-400, An-124/-225/-22, B-52, C-5M and Concorde.
#define DEFAULT_RARE_TYPES "A388,B748,B744,A124,A225,AN22,B52,C5M,CONC"
mfw::RareConfig cfgRare;
// The panel (Config tab, applies on reboot) -- see setupMatrix().
mfw::PanelSize cfgPanel = mfw::PanelSize::P64x64;
mfw::PanelDriver cfgPanelDriver = mfw::PanelDriver::Auto;
mfw::PanelDecoder cfgPanelDecoder = mfw::PanelDecoder::Standard;
bool cfgPanelSwapRB = false;
bool cfgPanelClkPhase = false;

void loadConfig() {
  prefs.begin("mf", false); // false = read/write
  cfgHostname = prefs.getString("hostname", DEFAULT_HOSTNAME);
  cfgBrightness = prefs.getUChar("brightness", DEFAULT_BRIGHTNESS);
  cfgTzOverrideEnabled = prefs.getBool("tzOverride", false);
  cfgTzOverrideOffsetSec = prefs.getLong("tzOffsetSec", TIMEZONE_OFFSET_SEC_FALLBACK);
  cfgTzRule = prefs.getString("tzRule", "");
  cfgTzZone = prefs.getString("tzZone", "");
  // Firmware before 1.8.0 changes the offset without knowing about the zone:
  // after a rollback and back, the offset saved last is the one that counts.
  if (prefs.getLong("tzRuleFor", cfgTzOverrideOffsetSec) != cfgTzOverrideOffsetSec) cfgTzRule = cfgTzZone = "";
  cfgNightModeEnabled = prefs.getBool("nightEnabled", false);
  cfgNightBrightness = prefs.getUChar("nightBright", DEFAULT_NIGHT_BRIGHTNESS);
  cfgNightStartHour = prefs.getUChar("nightStart", DEFAULT_NIGHT_START_HOUR);
  cfgNightEndHour = prefs.getUChar("nightEnd", DEFAULT_NIGHT_END_HOUR);
  cfgNtpServer = prefs.getString("ntpServer", DEFAULT_NTP_SERVER);
  cfgRare.enabled = prefs.getBool("rareOn", false);
  cfgRare.types = prefs.getString("rareTypes", DEFAULT_RARE_TYPES).c_str();
  cfgRare.firstType = prefs.getBool("rareNewType", true);
  cfgRare.firstReg = prefs.getBool("rareNewReg", false);
  // The default differs per release image (full-64x32.bin etc.), but there is
  // one OTA image for all of them: pin this image's default on the first boot,
  // or the first update would reset the size to 64x64.
  if (!prefs.isKey("panel")) prefs.putString("panel", DEFAULT_PANEL);
  if (!mfw::parsePanelSize(prefs.getString("panel", DEFAULT_PANEL).c_str(), &cfgPanel) &&
      !mfw::parsePanelSize(DEFAULT_PANEL, &cfgPanel))
    cfgPanel = mfw::PanelSize::P64x64;
  if (!mfw::parsePanelDriver(prefs.getString("panelDriver", "auto").c_str(), &cfgPanelDriver)) cfgPanelDriver = mfw::PanelDriver::Auto;
  if (!mfw::parsePanelDecoder(prefs.getString("panelDecoder", "standard").c_str(), &cfgPanelDecoder)) cfgPanelDecoder = mfw::PanelDecoder::Standard;
  cfgPanelSwapRB = prefs.getBool("panelSwapRB", false);
  cfgPanelClkPhase = prefs.getBool("panelClkPhase", false);
  loadCredentials();
  // Left behind by 1.2.x's icon sync (base URL, queued SD deletes) -- dead
  // now, cleared so they don't sit in NVS forever. No-ops once gone.
  if (prefs.isKey("iconBaseUrl")) prefs.remove("iconBaseUrl");
  if (prefs.isKey("pendingDel")) prefs.remove("pendingDel");
}

// Conditionally-scrolling lines: static if they fit their row's available
// width, scroll only if they don't. Each needs its own scrollX so an
// in-progress scroll doesn't reset just because another line redraws.
String lineAirline = "";
String lineFlightAlt = "";
// The payload's squawk was an emergency code: the code leads the flight row
// (shape) and the row is drawn in COLOR_EMERGENCY (color reinforces it).
bool flightEmergency = false;
// "Overhead now" cue (payload "overhead": within ~3km of home): the border
// blinks a few times when an aircraft first comes overhead -- once per pass,
// see mfw::carryOverheadCued() / overheadBorderOn().
bool overheadCueActive = false;
unsigned long overheadCueStartMs = 0;

// Playlist: a push may carry up to MAX_PLAYLIST aircraft ({"aircraft": [...]},
// or a bare single object as before). Each is parsed once into display-ready
// lines and its decoded icon; the panel shows one at a time (copied into the
// line* globals above by showEntry()) and moves on after PLAYLIST_SLOT_MS, or
// once the city row has scrolled through (mfw::playlistShouldAdvance()).
// The next push replaces the whole list.
// PlaylistEntry lives in playlist_entry.h: the Arduino builder puts its
// generated function prototypes above any struct defined in an .ino.
#define MAX_PLAYLIST 6
#define PLAYLIST_SLOT_MS 10000UL
static_assert(PLAYLIST_ICON_PIXELS == ICON_SIZE * ICON_SIZE, "playlist icon size must match ICON_SIZE");
PlaylistEntry playlist[MAX_PLAYLIST];
PlaylistEntry stagedPlaylist[MAX_PLAYLIST];  // a push is parsed here first, then copied over
int playlistCount = 0;
int playlistIndex = -1;  // entry on screen; -1 = none
bool playlistHold = false;  // an emergency entry is listed: no rotation
unsigned long playlistShownAt = 0;
mfw::PlaylistTurns playlistTurns;
bool cityPassDone = false;  // the city row has scrolled through once since this entry came up
String lineMake = "";
String lineModelShort = "";
String lineTail = "";
String lineIata = ""; // "SIN>KUL" -- /api/status, and the route row's fallback if the codes don't leave room for a track
String routeOrigin = "";
String routeDest = "";
float routeProgress = -1; // 0..1 from the payload's "progress"; <0 = unknown (marker centered)
int scrollXAirline = 0;
int scrollXFlightAlt = 0;
int scrollXMake = 0;
int scrollXModelShort = 0;
int scrollXTail = 0;
int scrollXIata = 0;

// Always-scrolling line (city names)
String lineCity = "";
int scrollXCity = 0;

unsigned long lastScroll = 0;

// The idle radar (radar.ino): what the last /api/clear carried, nearest first.
#define RADAR_MAX_CONTACTS 24
#define RADAR_FRAME_MS 50
#define RADAR_SWEEP_MS 4000
std::vector<mfw::RadarContact> radarContacts;
float radarRangeKm = 0;
int radarTotal = 0;           // aircraft in range, also those past RADAR_MAX_CONTACTS
unsigned long radarAt = 0;
int scrollXRadar = 0;

// Set on every /api/display push; checked in loop() (see STALE_TIMEOUT_MS)
// so a dead n8n workflow, a downed host, or a network blip doesn't leave
// the panel silently showing an aircraft that's long gone with no
// indication anything's wrong. 0 means "no push received yet this boot" --
// deliberately not stale-checked (there's nothing to time out from): the
// board shows its address for READY_SHOW_MS, then the idle clock until the
// first real push.
unsigned long lastDisplayPush = 0;
bool pushStale = false;  // that was over STALE_TIMEOUT_MS ago, and the panel went back to the clock
// "READY <address>" is on the city row since this millis(); 0 = not showing.
// It counts as content, so loop() takes it down after READY_SHOW_MS to let the
// clock through when no push arrives.
unsigned long readyShownAt = 0;
#define READY_PREFIX "READY "
#define READY_SHOW_MS (60UL * 1000)
#define STALE_TIMEOUT_MS (5UL * 60 * 1000) // 5 minutes -- comfortably longer
                                            // than the workflow's 30s poll
                                            // interval, short enough that a
                                            // real outage doesn't sit
                                            // unnoticed for long

// ---- Shared state used across the sketch's tabs ----
//
// Kept here, in the main tab, so it exists before any other tab is joined in.

#define HEALTHY_RUN_MS (90UL * 1000)
bool imagePendingVerify = false;

#define WDT_TIMEOUT_SEC 30

bool fatMounted = false;

bool mdnsStarted = false;

// Where the clock's offset came from, reported by /api/status: "manual",
// "auto" (looked up), "saved" (the last one looked up, from an earlier boot)
// or "fallback" (TIMEZONE_OFFSET_SEC_FALLBACK: never looked up). Auto offsets
// are looked up again once a day (serviceTimezone()), so a long-running board
// picks up a DST change within a day instead of at its next reboot.
long activeTzOffsetSec = TIMEZONE_OFFSET_SEC_FALLBACK;
const char *tzSource = "fallback";
unsigned long lastTzResolve = 0;
unsigned tzFailures = 0;    // lookups failed in a row
bool tzEverTried = false;   // this boot

// Holding the BOOT button (GPIO0) opens the setup hotspot, to set a new admin
// login without the old one: whoever does that is standing at the board.
#define BOOT_BUTTON_PIN 0
#define BOOT_HOLD_MS (10UL * 1000)
#define BUTTON_SETUP_MS (10UL * 60 * 1000)  // the hotspot closes again if nobody joins it
mfw::HoldDetector bootButton(BOOT_HOLD_MS);
bool setupByButton = false;
unsigned long setupByButtonAt = 0;

// Upper bound for a /api/display body. The current payload is ~2KB (most of
// it the 1536-char iconData); anything far bigger is a mistake or abuse.
// Note the WebServer core has already buffered the body by the time this
// handler runs, so this caps what gets parsed and kept, not the transfer.
#define MAX_DISPLAY_BODY 16384  // MAX_PLAYLIST entries of ~2.3KB each (iconData alone is 1536 chars)
// Per-field caps, in glyphs -- generous for every real value, small enough
// that a hostile push can't grow the line Strings without bound.
#define MAX_FLIGHT 12
#define MAX_AIRLINE 48
#define MAX_CODE 8
#define MAX_CITY 64
#define MAX_MAKE 32
#define MAX_MODEL 12
#define MAX_TAIL 12
#define MAX_ID 16

// Per-request OTA state (the WebServer upload API has no per-request
// context object). handleOtaDone() only reports success and reboots when a
// file part actually arrived (otaUploadSeen), the request was authorized,
// and Update.end() succeeded (otaFlashComplete). Up to 1.3.x an empty POST
// with no file part skipped every check and rebooted the board.
bool otaUploadSeen = false;
bool otaFlashComplete = false;
bool otaHasError = false;
// Auth is checked in UPLOAD_FILE_START (headers, including Authorization and
// Origin, arrive before the multipart body), but the 401/403 itself is sent
// from handleOtaDone(): responding mid-multipart-parse isn't a state the
// WebServer request lifecycle supports.
bool otaUnauthorized = false;
bool otaForbidden = false;
String otaForbiddenReason = "";
// A downgrade-guard trip gets a distinct 409 that FirmwareUpdate.jsx offers
// a "yes, downgrade anyway" resubmit for.
bool otaDowngradeBlocked = false;
String otaErrorMessage = "";
#if OTA_SIGNED
UpdaterRSAVerifier *otaVerifier = nullptr;
#endif

// Web deploys are staged: /api/web/clear empties /web.next/, uploads land
// there, and /api/web/commit swaps it in for /web/ only once deploy_web.py
// has confirmed every file arrived intact. A failed or interrupted deploy
// leaves the running admin console untouched (up to 1.3.x, clear erased
// /web/ itself first).
#define WEB_LIVE "/web"
#define WEB_STAGING "/web.next"
#define WEB_PREVIOUS "/web.old"
#define WEB_MAX_FILE_BYTES (4UL * 1024 * 1024)
#define WEB_MIN_FREE_BYTES (256UL * 1024)

// State shared between handleWebUploadData()/handleWebUploadDone(), same
// pattern as the OTA upload above.
File webUploadFile;
String webUploadPath;
String webUploadError;
size_t webUploadBytes = 0;
bool webUploadStarted = false;
bool webUploadUnauthorized = false;
bool webUploadForbidden = false;

// Night-mode brightness scheduling, checked periodically from loop() (see
// lastBrightnessCheck). 0 is never a real brightness (the config form's
// minimum is 1), so it doubles as an "not applied yet" sentinel -- avoids
// calling setBrightness8() every check when nothing's actually changed.
uint8_t lastAppliedBrightness = 0;

unsigned long lastWiFiCheck = 0;
unsigned long lastBrightnessCheck = 0;
// Reconnect backoff: the driver auto-reconnects (setAutoReconnect), so this
// is only a nudge -- 5s after a drop, doubling to at most 5 minutes.
unsigned long wifiRetryMs = 5000;
bool wifiWasConnected = true;

// ---- Entry points ----

void setup() {
  consoleLog.begin(115200);
  logResetReason();
  loadConfig();           // opens Preferences -- needed before
                           // setupWiFi() (hostname) / setupMatrix()
                           // (brightness) further down
  initPanelGeometry();    // panelW/panelH/layout for the configured panel
  checkPendingImage();    // logs whether this is an OTA image awaiting
                          // verification (see markImageValidIfHealthy())
  setupMatrix();          // before anything slow, so the panel shows progress
  drawBootScreen("STARTING", FIRMWARE_VERSION);
  setupFatFS();           // internal flash -- serves the admin console (see
                           // handleWebStatic()); no DMA-unsafe window
  setupWiFi();
  setupMDNS();
  setupNTP();
  if (lineCity.length()) readyShownAt = millis();
  pinMode(BOOT_BUTTON_PIN, INPUT_PULLUP);
  setupServer();
  setupWatchdog();          // deliberately last -- see that function's comment
                             // for why (everything above here can legitimately
                             // block for a while and shouldn't trip it)
  // An OTA image is only marked valid later, from loop() -- see
  // markImageValidIfHealthy().
}

void loop() {
  esp_task_wdt_reset(); // fed every iteration -- see setupWatchdog()

  // Brightness/night-mode changes at most twice a day (entering/leaving the
  // night window), so a 30s check interval is cheap and still responsive.
  unsigned long nowBrightness = millis();
  if (nowBrightness - lastBrightnessCheck >= 30000) {
    lastBrightnessCheck = nowBrightness;
    applyBrightnessForTime();
  }

  // setupWiFi() only blocks-until-connected once at boot -- with no recovery
  // path, a dropped connection (router reboot, brief outage) would otherwise
  // leave the board silently unreachable until it's power-cycled by hand.
  // WiFi.reconnect() is non-blocking (unlike WiFi.begin() looped with
  // delay()), so this check costs nothing when already connected.
  unsigned long nowWiFi = millis();
  bool wifiUp = WiFi.status() == WL_CONNECTED;
  // A phone on the setup hotspot: hold off reconnect attempts, which scan
  // other channels and would keep knocking it off the hotspot.
  bool setupClient = setupApActive && WiFi.softAPgetStationNum() > 0;
  if (wifiUp) {
    if (!wifiWasConnected) consoleLog.printf("WiFi reconnected. IP: %s\n", WiFi.localIP().toString().c_str());
    setupMDNS();
    wifiRetryMs = 5000;
    lastWiFiCheck = nowWiFi;
  } else if (wifiSsid.length()) {
    if (wifiWasConnected) {
      consoleLog.println("WiFi disconnected -- waiting for auto-reconnect");
      lastWiFiCheck = nowWiFi;
    } else if (!setupClient && nowWiFi - lastWiFiCheck >= wifiRetryMs) {
      lastWiFiCheck = nowWiFi;
      consoleLog.printf("WiFi still down -- nudging reconnect (next in %lus)\n", min(wifiRetryMs * 2, 300000UL) / 1000);
      WiFi.reconnect();
      wifiRetryMs = min(wifiRetryMs * 2, 300000UL);
    }
  }
  wifiWasConnected = wifiUp;
  if (bootButton.update(digitalRead(BOOT_BUTTON_PIN) == LOW, millis())) {
    consoleLog.println("BOOT button held -- opening the setup hotspot; a new admin login can be set there");
    openSetupByButton();
  }
  serviceSetupAp(wifiUp);

  server.handleClient();
  if (setupRebootAt && (long)(millis() - setupRebootAt) >= 0) ESP.restart();

  // Staleness check: if n8n stops pushing -- workflow deactivated, the n8n
  // host down, a network blip -- the panel would otherwise keep showing
  // whatever aircraft was last pushed forever, with no indication the data
  // is old. lastDisplayPush == 0 means no push has landed yet this boot --
  // nothing to time out from, so that case is skipped (the address shown at
  // boot has its own timer, below).
  // lastDisplayPush keeps its value, so the admin console can say how old it is.
  if (lastDisplayPush != 0 && !pushStale && (unsigned long)(millis() - lastDisplayPush) >= STALE_TIMEOUT_MS) {
    consoleLog.println("No display push in STALE_TIMEOUT_MS -- falling back to clock");
    clearAircraftState();
    pushStale = true;
  }

  if (readyShownAt && millis() - readyShownAt >= READY_SHOW_MS) {
    readyShownAt = 0;
    lineCity = ""; // still the address: a push would have reset readyShownAt
  }

  bool haveContent = lineAirline.length() || lineFlightAlt.length() || lineMake.length() ||
                      lineModelShort.length() || lineTail.length() || lineIata.length() || lineCity.length();

  markImageValidIfHealthy();
  serviceTimezone();

  unsigned long now = millis();
  if (setupApActive && (!wifiUp || setupByButton)) {
    // Setup hotspot up, and not on WiFi or opened by hand: the panel shows how to join it.
    if (now - lastScroll < 500) return;
    lastScroll = now;
    drawSetupScreen();
  } else if (haveContent) {
    if (now - lastScroll < 25) return; // ~40 updates/sec, needed for smooth scrolling
    lastScroll = now;
    advancePlaylistIfDue();
    drawAircraft();
  } else if (radarUsable()) {
    if (now - lastScroll < RADAR_FRAME_MS) return;
    lastScroll = now;
    drawRadar();
  } else {
    if (now - lastScroll < 500) return; // clock only needs to redraw once/sec
    lastScroll = now;
    drawClock();
  }

  showCanvas();
}
