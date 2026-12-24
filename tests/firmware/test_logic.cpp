// Host-side tests for matrix64/03_aircraft_display/logic.h.
//   make -C tests/firmware        (or: g++ -std=c++17 -I matrix64/03_aircraft_display ...)
#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "logic.h"

static int failures = 0, checks = 0;
#define CHECK(cond)                                                    \
  do {                                                                 \
    checks++;                                                          \
    if (!(cond)) {                                                     \
      failures++;                                                      \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
    }                                                                  \
  } while (0)

using namespace mfw;

static void versions() {
  int a, b, c;
  CHECK(parseVersion("1.4.0", &a, &b, &c) && a == 1 && b == 4 && c == 0);
  CHECK(parseVersion("10.20.30", &a, &b, &c) && a == 10 && c == 30);
  for (const char *bad : {"", "1", "1.2", "1.2.3.4", "1..3", "a.b.c", "1.2.3-rc1", " 1.2.3", "1.2."})
    CHECK(!parseVersion(bad, &a, &b, &c));
  CHECK(!parseVersion(nullptr, &a, &b, &c));
  CHECK(isVersionOlder("1.3.1", "1.4.0"));
  CHECK(isVersionOlder("1.4.0", "1.4.1"));
  CHECK(!isVersionOlder("1.4.0", "1.4.0"));
  CHECK(!isVersionOlder("2.0.0", "1.9.9"));
  CHECK(!isVersionOlder("garbage", "1.4.0"));  // fails open
}

static void offsets() {
  long s;
  CHECK(parseUtcOffset("+8:00", &s) && s == 28800);
  CHECK(parseUtcOffset("-5:30", &s) && s == -19800);
  CHECK(parseUtcOffset(" 8 ", &s) && s == 28800);
  CHECK(parseUtcOffset("+05:45", &s) && s == 20700);
  CHECK(parseUtcOffset("+14", &s) && s == 50400);
  for (const char *bad : {"", "+", "+15", "+14:30", "8:60", "8:", "abc", "+8:0a", "123"})
    CHECK(!parseUtcOffset(bad, &s));
}

static void validation() {
  CHECK(isPlausibleNtpServer("pool.ntp.org"));
  CHECK(isPlausibleNtpServer("192.168.1.1"));
  CHECK(!isPlausibleNtpServer("https://pool.ntp.org/"));
  CHECK(!isPlausibleNtpServer(""));
  CHECK(isValidHostname("miniflightwall"));
  CHECK(isValidHostname("mfw-2"));
  for (const char *bad : {"", "-mfw", "mfw-", "mini flightwall", "mfw.local", "a_b", "abcdefghijklmnopqrstuvwxyz0123456"})
    CHECK(!isValidHostname(bad));
  bool b;
  CHECK(parseBool("on", &b) && b);
  CHECK(parseBool("0", &b) && !b);
  CHECK(parseBool("FALSE", &b) && !b);
  CHECK(!parseBool("", &b));
  CHECK(!parseBool("maybe", &b));
}

static void night() {
  CHECK(isNightHour(23, 23, 6) && isNightHour(0, 23, 6) && isNightHour(5, 23, 6));
  CHECK(!isNightHour(6, 23, 6) && !isNightHour(12, 23, 6) && !isNightHour(22, 23, 6));
  CHECK(isNightHour(2, 1, 5) && !isNightHour(5, 1, 5) && !isNightHour(0, 1, 5));
  CHECK(!isNightHour(7, 7, 7));  // zero-length window is never night
}

static void webPaths() {
  CHECK(isSafeWebPath("index.html.gz"));
  CHECK(isSafeWebPath("assets/index-DDQYsLou.js.gz"));
  for (const char *bad : {"", "/index.html.gz", "../secrets.h.gz", "assets/../../x.gz", "a//b.gz", "index.html",
                          ".hidden.gz", "assets/.x.gz", "a b.gz", "a\\b.gz", "assets/"})
    CHECK(!isSafeWebPath(bad));
  CHECK(!isSafeWebPath(std::string(97, 'a').append(".gz").c_str()));
}

static void text() {
  CHECK(utf8ToCp437("SQ123", 20) == "SQ123");
  CHECK(utf8ToCp437("Z\xC3\xBCrich", 20) == "Z\x81rich");                 // ü
  CHECK(utf8ToCp437("S\xC3\xA3o Paulo", 20) == "Sao Paulo");              // ã -> a
  CHECK(utf8ToCp437("Montr\xC3\xA9" "al", 20) == "Montr\x82" "al");       // é
  CHECK(utf8ToCp437("\xC3\x85lesund", 20) == "\x8F" "lesund");            // Å
  CHECK(utf8ToCp437("A\xE2\x80\x93" "B", 20) == "A-B");                   // en dash
  CHECK(utf8ToCp437("\xE5\x8C\x97\xE4\xBA\xAC", 20) == "??");             // CJK -> one '?' per char
  CHECK(utf8ToCp437("bad\xFF\xC3", 20) == "bad??");                       // invalid/truncated
  CHECK(utf8ToCp437("a\nb\tc", 20) == "abc");                             // control chars dropped
  CHECK(utf8ToCp437("abcdef", 3) == "abc");                               // capped
  CHECK(utf8ToCp437(nullptr, 3).empty());
}

// A request as a map of form fields.
static ConfigResult update(const std::map<std::string, std::string> &req, const ConfigState &cur) {
  return applyConfigUpdate(
      [&](const char *k, std::string *v) {
        auto it = req.find(k);
        if (it == req.end()) return false;
        *v = it->second;
        return true;
      },
      cur);
}

static ConfigState baseline() {
  ConfigState s;
  s.hostname = "miniflightwall";
  s.brightness = 60;
  s.tzOverride = true;
  s.tzOffsetSec = 28800;
  s.nightMode = true;
  s.nightBrightness = 10;
  s.nightStart = 23;
  s.nightEnd = 6;
  s.ntpServer = "pool.ntp.org";
  return s;
}

static bool same(const ConfigState &a, const ConfigState &b) {
  return a.hostname == b.hostname && a.brightness == b.brightness && a.tzOverride == b.tzOverride &&
         a.tzOffsetSec == b.tzOffsetSec && a.nightMode == b.nightMode && a.nightBrightness == b.nightBrightness &&
         a.nightStart == b.nightStart && a.nightEnd == b.nightEnd && a.ntpServer == b.ntpServer &&
         a.rare.enabled == b.rare.enabled && a.rare.types == b.rare.types && a.rare.firstType == b.rare.firstType &&
         a.rare.firstReg == b.rare.firstReg && a.panel == b.panel && a.panelDriver == b.panelDriver &&
         a.panelDecoder == b.panelDecoder && a.panelSwapRB == b.panelSwapRB && a.panelClkPhase == b.panelClkPhase;
}

static void config() {
  ConfigState cur = baseline();

  // Regression: the Dashboard slider sends only brightness. Up to 1.3.x that
  // turned night mode and the timezone override off.
  ConfigResult r = update({{"brightness", "120"}}, cur);
  CHECK(r.errors.empty());
  ConfigState want = cur;
  want.brightness = 120;
  CHECK(same(r.updated, want));
  CHECK(!r.rebootRequired);

  // Explicit booleans from the new Config form.
  r = update({{"nightModeEnabled", "0"}, {"tzOverrideEnabled", "0"}}, cur);
  CHECK(r.errors.empty() && !r.updated.nightMode && !r.updated.tzOverride && r.rebootRequired);

  // Legacy full HTML form: an absent checkbox means unchecked only with fullForm.
  r = update({{"fullForm", "1"}, {"brightness", "60"}}, cur);
  CHECK(r.errors.empty() && !r.updated.nightMode && !r.updated.tzOverride);

  // All-or-nothing with per-field errors.
  r = update({{"brightness", "999"}, {"hostname", "bad host"}, {"nightStart", "5"}}, cur);
  CHECK(r.errors.size() == 2);
  CHECK(same(r.updated, cur));
  CHECK(!r.rebootRequired);

  // Enabling the override needs an offset; a changed offset needs a reboot.
  ConfigState off = cur;
  off.tzOverride = false;
  r = update({{"tzOverrideEnabled", "1"}}, off);
  CHECK(r.errors.size() == 1 && r.errors[0].first == "tzOffset");
  r = update({{"tzOverrideEnabled", "1"}, {"tzOffset", "-5:30"}}, off);
  CHECK(r.errors.empty() && r.updated.tzOverride && r.updated.tzOffsetSec == -19800 && r.rebootRequired);

  // Same hostname is not a change; a new one needs a reboot.
  CHECK(!update({{"hostname", "miniflightwall"}}, cur).rebootRequired);
  CHECK(update({{"hostname", "mfw2"}}, cur).rebootRequired);
  CHECK(update({{"ntpServer", "http://x"}}, cur).errors.size() == 1);
}

static void layout() {
  // Glyph widths and the static/scroll decision (FULL_WIDTH_AVAIL = 62).
  CHECK(textWidthPx(0) == 0 && textWidthPx(7) == 42);
  CHECK(!needsScroll(10, 62));  // 60px fits
  CHECK(needsScroll(11, 62));   // 66px scrolls
  CHECK(!needsScroll(0, 0));

  // Scrolling: 1px per tick, restart only once the text has fully left.
  CHECK(nextScrollX(64, 3, 64) == 63);
  CHECK(nextScrollX(-17, 3, 64) == -18);  // last column still visible
  CHECK(nextScrollX(-18, 3, 64) == 64);   // gone: restart at the right edge
  CHECK(nextScrollX(-36, 6, 40) == 40);   // clipped column restarts at its own width
  {
    int x = 64, ticks = 0;
    do { x = nextScrollX(x, 3, 64); ticks++; } while (x != 64 && ticks < 1000);
    CHECK(ticks == 64 + 18 + 1);  // full pass: across the panel plus the text's own width
  }

  // Route row on the 64px panel, SIN -> KUL.
  RouteLayout l = routeLayout(3, 3, 64, 0.5f);
  CHECK(l.fits && l.originX == 1 && l.destX == 46);
  CHECK(l.destX + textWidthPx(3) - 2 == 62);  // last inked column of the destination
  CHECK(l.trackStart == 20 && l.trackEnd == 44);
  CHECK(l.markerX == 30);
  CHECK(routeLayout(3, 3, 64, 0.0f).markerX == l.trackStart);
  CHECK(routeLayout(3, 3, 64, 1.0f).markerX + ROUTE_MARKER_W - 1 == l.trackEnd);
  CHECK(routeLayout(3, 3, 64, 7.0f).markerX == routeLayout(3, 3, 64, 1.0f).markerX);  // clamped
  CHECK(routeLayout(3, 3, 64, -1.0f).markerX == 30);  // unknown: centered

  // Fallback to plain text when the codes leave no usable track.
  CHECK(routeLayout(4, 4, 64, 0.5f).fits);
  CHECK(routeLayout(3, 5, 64, 0.5f).fits);
  CHECK(!routeLayout(4, 5, 64, 0.5f).fits);
  CHECK(!routeLayout(5, 5, 64, 0.5f).fits);
  CHECK(routeLayout(3, 3, 48, 0.5f).fits);   // track exactly marker + 4
  CHECK(!routeLayout(3, 3, 47, 0.5f).fits);  // one short
  CHECK(!routeLayout(0, 3, 64, 0.5f).fits && !routeLayout(3, 0, 64, 0.5f).fits);

  // Track pixels with known progress: solid up to the marker, a 1px gap each
  // side of it, dotted after.
  CHECK(routeTrackPixel(l, 19, true) == TrackPixel::None);  // outside the track
  CHECK(routeTrackPixel(l, 45, true) == TrackPixel::None);
  CHECK(routeTrackPixel(l, 20, true) == TrackPixel::Flown);
  CHECK(routeTrackPixel(l, 28, true) == TrackPixel::Flown);
  for (int x = 29; x <= 35; x++) CHECK(routeTrackPixel(l, x, true) == TrackPixel::None);
  CHECK(routeTrackPixel(l, 36, true) == TrackPixel::Ahead);
  CHECK(routeTrackPixel(l, 37, true) == TrackPixel::None);
  CHECK(routeTrackPixel(l, 44, true) == TrackPixel::Ahead);

  // Unknown progress: all dotted, never solid.
  RouteLayout u = routeLayout(3, 3, 64, -1.0f);
  int solid = 0;
  for (int x = u.trackStart; x <= u.trackEnd; x++) solid += routeTrackPixel(u, x, false) == TrackPixel::Flown;
  CHECK(solid == 0);
  CHECK(routeTrackPixel(u, 20, false) == TrackPixel::Ahead);
  CHECK(routeTrackPixel(u, 21, false) == TrackPixel::None);
}

static void squawks() {
  for (const char *e : {"7500", "7600", "7700"}) CHECK(isEmergencySquawk(e));
  for (const char *n : {"1200", "7000", "7777", "770", "77000", " 7700", "7700 ", ""}) CHECK(!isEmergencySquawk(n));
  CHECK(!isEmergencySquawk(nullptr));
}

static void eta() {
  CHECK(formatEta(-1) == "");
  CHECK(formatEta(0) == "~1m");
  CHECK(formatEta(45) == "~45m");
  CHECK(formatEta(60) == "~1h");
  CHECK(formatEta(83) == "~1h 23m");
  CHECK(formatEta(605) == "~10h 05m");
}

static void overheadCue() {
  // Blink once per overhead pass: carried over only while it stays overhead.
  CHECK(carryOverheadCued(true, true, true, true));     // still overhead, already blinked
  CHECK(!carryOverheadCued(true, true, false, true));   // overhead, not blinked yet
  CHECK(!carryOverheadCued(true, true, true, false));   // left: next pass blinks again
  CHECK(!carryOverheadCued(false, false, false, true)); // new to the list
  CHECK(!carryOverheadCued(true, false, false, true));  // just came overhead
  CHECK(overheadBorderOn(0) && overheadBorderOn(249));
  CHECK(!overheadBorderOn(250) && !overheadBorderOn(499));
  CHECK(overheadBorderOn(500) && overheadBorderOn(1000) && overheadBorderOn(1249));
  CHECK(!overheadBorderOn(1250) && !overheadBorderOn(1500) && !overheadBorderOn(60000));
}

static void playlistLogic() {
  std::vector<std::string> ids = {"a", "b", "c"};
  std::vector<bool> none = {false, false, false};
  PlaylistTurns fresh;
  CHECK(playlistIndexAfterPush({}, {}, "a", fresh) == -1);
  CHECK(playlistIndexAfterPush(ids, none, "", fresh) == 0);
  CHECK(playlistIndexAfterPush(ids, none, "b", fresh) == 1);  // keeps what's on screen
  std::vector<bool> emerg = {false, false, true};
  CHECK(playlistIndexAfterPush(ids, emerg, "b", fresh) == 2);  // emergency wins
  CHECK(playlistHolding(emerg) && !playlistHolding(none));

  // The one on screen left: on to whoever waited longest, not back to the nearest.
  PlaylistTurns turns;
  turns.shown("a");
  turns.shown("zz");
  CHECK(playlistIndexAfterPush(ids, none, "zz", turns) == 1);
  CHECK(turns.next({}, -1) == -1);
  CHECK(turns.next({"a"}, 0) == 0);
  // Entries without distinct ids: in list order, so none is left out.
  CHECK(turns.next({"", "", ""}, -1) == 0);
  CHECK(turns.next({"", "", ""}, 0) == 1);
  CHECK(turns.next({"", "", ""}, 1) == 2);
  CHECK(turns.next({"", "", ""}, 2) == 0);
  CHECK(turns.next({"a", "b", "a"}, 1) == 2);

  // Four aircraft in a new order before every turn: equal shares all the same.
  PlaylistTurns t;
  std::map<std::string, int> count;
  std::vector<std::string> list = {"a", "b", "c", "d"};
  std::string showing;
  for (int i = 0; i < 40; i++) {
    std::swap(list[i % 4], list[(i * 3 + 1) % 4]);
    int cur = -1;
    for (int k = 0; k < 4; k++) if (list[k] == showing) cur = k;
    showing = list[t.next(list, cur)];
    t.shown(showing);
    count[showing]++;
  }
  for (auto &c : count) CHECK(c.second == 10);
  CHECK(count.size() == 4);

  CHECK(!playlistShouldAdvance(9999, 10000, 3, false, true));
  CHECK(playlistShouldAdvance(10000, 10000, 3, false, true));
  CHECK(!playlistShouldAdvance(10000, 10000, 3, false, false));  // the city row isn't through yet
  CHECK(playlistShouldAdvance(20000, 10000, 3, false, false));   // but the others don't wait forever
  CHECK(!playlistShouldAdvance(60000, 10000, 1, false, true));   // a single entry never rotates
  CHECK(!playlistShouldAdvance(60000, 10000, 3, true, true));    // held by an emergency
}

static void cityRow() {
  CHECK(shortAirportName("Kuala Lumpur International Airport") == "Kuala Lumpur");
  CHECK(shortAirportName("Singapore Changi Airport") == "Singapore Changi");
  CHECK(shortAirportName("Airportville") == "Airportville");
  CHECK(shortAirportName("International Airport") == "International Airport");
  CHECK(shortAirportName("") == "");

  // At 40 px/s, a full pass has to fit the longest turn (slot + extra), and the
  // landing time, which comes first, has to be on screen early.
  const long maxMs = 10000 + (long)PLAYLIST_MAX_EXTRA_MS;
  const char *routes[][2] = {{"Singapore Changi Airport", "Soekarno-Hatta International Airport"},
                             {"Singapore Changi Airport", "Kuala Lumpur International Airport"},
                             {"Suvarnabhumi Airport", "Singapore Changi Airport"},
                             {"Chhatrapati Shivaji Maharaj International Airport", "Netaji Subhash Chandra Bose International Airport"}};
  for (PanelSize size : {PanelSize::P64x64, PanelSize::P64x32, PanelSize::P80x40, PanelSize::P96x48}) {
    Layout l = layoutFor(size);
    for (auto &r : routes) {
      std::string eta = "lands " + formatEta(165);
      std::string row = shortAirportName(r[0]) + " -> " + shortAirportName(r[1]);
      if (l.airlineInCity) row = joinText("Singapore Airlines", row, "   ");
      row = joinText(eta, row, "   ");
      CHECK(scrollPassTicks(row.size(), l.city.regionW) * 25 <= maxMs);
      CHECK(eta.size() * GLYPH_W * 25 <= 3000);
    }
  }
}

static void timezones() {
  struct tm local = {}, utc = {};
  time_t t = 1767225600;  // 2026-01-01 00:00 UTC
  gmtime_r(&t, &utc);
  time_t l = t + 28800;
  gmtime_r(&l, &local);
  CHECK(utcOffsetSec(local, utc) == 28800);
  l = t - 12600;  // the day before, in the year before
  gmtime_r(&l, &local);
  CHECK(utcOffsetSec(local, utc) == -12600);

  for (const char *ok : {"STD0DST-1,M3.5.0/1,M10.5.0/2", "STD5DST4,M3.2.0/2,M11.1.0/2", "STD-10:30DST-11,M10.1.0/2,M4.1.0/2",
                         "STD-2DST-3,M3.5.5/0,M10.5.0/24"})
    CHECK(isPosixTzRule(ok));
  for (const char *bad : {"", "UTC0", "STD0DST-1", "STD0DST-1,M3.5.0", "S0DST-1,M3.5.0/1,M10.5.0/2", "STD0DST-1,M13.5.0/1,M10.5.0/2",
                          "STD0DST-1,M3.6.0/1,M10.5.0/2", "STD0DST-1,M3.5.0/1,M10.5.0/2;x", "Europe/London", "STD0DST-1,M3.5"})
    CHECK(!isPosixTzRule(bad));
  CHECK(!isPosixTzRule(nullptr));
  CHECK(isPlausibleZoneName("America/Argentina/Buenos_Aires") && isPlausibleZoneName(""));
  CHECK(!isPlausibleZoneName("a b") && !isPlausibleZoneName("<x>"));

  CHECK(tzRetryMs(0) == 86400000UL);
  CHECK(tzRetryMs(1) == 300000UL && tzRetryMs(2) == 600000UL);
  CHECK(tzRetryMs(5) == 3600000UL && tzRetryMs(500) == 3600000UL);

  const std::string rule = "STD0DST-1,M3.5.0/1,M10.5.0/2";
  ConfigState cur = baseline();
  ConfigResult r = update({{"tzOverrideEnabled", "1"}, {"tzOffset", "+0:00"}, {"tzRule", rule}, {"tzZone", "Europe/London"}}, cur);
  CHECK(r.errors.empty() && r.updated.tzRule == rule && r.updated.tzZone == "Europe/London" && r.rebootRequired);
  cur = r.updated;
  CHECK(update({{"brightness", "50"}}, cur).updated.tzRule == rule);              // unrelated change
  r = update({{"tzOffset", "+8:00"}}, cur);                                       // an older console
  CHECK(r.errors.empty() && r.updated.tzRule.empty() && r.updated.tzZone.empty());
  r = update({{"tzRule", "nonsense"}}, cur);
  CHECK(r.errors.size() == 1 && r.errors[0].first == "tzRule" && r.updated.tzRule == rule);
}

static void markerAndButton() {
  CHECK(clockMarker(true, 1000) == ClockMarker::None);
  CHECK(clockMarker(true, 300000) == ClockMarker::NoData);
  CHECK(clockMarker(false, 1000) == ClockMarker::NoWifi);

  HoldDetector b(10000);
  CHECK(!b.update(true, 500));
  CHECK(!b.update(true, 10499));
  CHECK(b.update(true, 10500));
  CHECK(!b.update(true, 30000));   // once per press
  CHECK(!b.update(false, 30001));
  CHECK(!b.update(true, 31000));
  CHECK(!b.update(false, 40000));  // let go early
  CHECK(!b.update(true, 41001));
}

static void history() {
  CHECK(utf8Truncate("SQ12", 8) == "SQ12");
  CHECK(utf8Truncate("ABCDEFGH", 4) == "ABCD");
  CHECK(utf8Truncate("Zurich \xC3\xBC", 8) == "Zurich ");     // never splits the 2-byte u-umlaut
  CHECK(utf8Truncate("Zurich \xC3\xBC", 9) == "Zurich \xC3\xBC");
  CHECK(utf8Truncate(nullptr, 4) == "");

  CHECK(jsonString("a\"b\\c") == "\"a\\\"b\\\\c\"");
  CHECK(jsonString("x\ny\x01") == "\"x\\ny\\u0001\"");
  CHECK(jsonString("S\xC3\xA3o Paulo") == "\"S\xC3\xA3o Paulo\"");  // UTF-8 passes through

  Sighting s;
  s.t = 1796533800;
  s.id = "76cdb6";
  s.flight = "SQ12";
  s.origin = "SIN";
  s.dest = "KUL";
  CHECK(sightingJsonLine(s) == "{\"t\":1796533800,\"id\":\"76cdb6\",\"f\":\"SQ12\",\"o\":\"SIN\",\"d\":\"KUL\"}");

  SightingDedupe d(3, 1800);
  CHECK(d.shouldRecord("a|SQ12", 1000));
  CHECK(!d.shouldRecord("a|SQ12", 1030));   // 30s re-push
  CHECK(!d.shouldRecord("a|SQ12", 2799));
  CHECK(d.shouldRecord("a|SQ12", 2800));    // a new pass after 30 min
  CHECK(d.shouldRecord("b|TR8", 2800));
  d.remember("c|X", 2000);                  // seeded from flash
  CHECK(!d.shouldRecord("c|X", 2100));
  CHECK(d.shouldRecord("e|Y", 2900));       // over capacity: the oldest key (c|X) goes
  CHECK(d.size() == 3);
  CHECK(d.shouldRecord("c|X", 2950));       // forgotten, so recorded again
  d.clear();
  CHECK(d.size() == 0 && d.shouldRecord("a|SQ12", 2810));
}

static void rare() {
  std::string l;
  CHECK(normalizeTypeList("a388, b748 ,C5M", &l) && l == "A388,B748,C5M");
  CHECK(normalizeTypeList("A388,a388", &l) && l == "A388");  // duplicates dropped
  CHECK(normalizeTypeList("", &l) && l.empty());
  CHECK(normalizeTypeList(" , ", &l) && l.empty());
  for (const char *bad : {"A", "A3888", "A38-8", "A388;B748"}) CHECK(!normalizeTypeList(bad, &l));
  CHECK(!normalizeTypeList("A1,A2,A3,A4,A5,A6,A7,A8,A9,B1,B2,B3,B4,B5,B6,B7,B8", &l));  // 17 codes
  CHECK(normalizeTypeList("A1,A2,A3,A4,A5,A6,A7,A8,A9,B1,B2,B3,B4,B5,B6,B7", &l));    // 16 is fine

  CHECK(typeInList("A388,B748,C5M", "b748"));
  CHECK(typeInList("A388,B748,C5M", "C5M"));
  CHECK(!typeInList("A388,B748,C5M", "B74"));    // no prefix matches
  CHECK(!typeInList("A388,B748,C5M", "B7488"));
  CHECK(!typeInList("A388", "") && !typeInList("A388", nullptr) && !typeInList("", "A388"));

  RareConfig c;
  c.types = "A388";
  CHECK(!isRare(c, "A388", true, true));  // opt-in: off by default
  c.enabled = true;
  CHECK(isRare(c, "A388", false, false));             // watched type
  CHECK(isRare(c, "B738", true, false));              // first-ever type (on by default)
  CHECK(!isRare(c, "B738", false, true));             // first-ever registration is off by default
  c.firstReg = true;
  CHECK(isRare(c, "B738", false, true));
  c.firstType = false;
  CHECK(!isRare(c, "B738", true, false));

  CHECK(playlistSlotMs(10000, false) == 10000 && playlistSlotMs(10000, true) == 20000);
  CHECK(showRareBorder(true, false) && !showRareBorder(true, true) && !showRareBorder(false, false));

  CHECK(seenHash("9v-ska") == seenHash("9V-SKA"));
  CHECK(seenHash("A388") != seenHash("A389"));
  SeenSet set;
  CHECK(set.insert(seenHash("A388")) && !set.insert(seenHash("a388")));
  CHECK(set.insert(5) && set.insert(1) && set.insert(3) && set.size() == 4);
  CHECK(set.contains(1) && set.contains(3) && set.contains(5) && !set.contains(2));
  set.clear();
  CHECK(!set.contains(1));

  Sighting s;
  s.t = 1;
  s.type = "A388";
  s.newType = true;
  CHECK(sightingJsonLine(s) == "{\"t\":1,\"ty\":\"A388\",\"nt\":1}");

  // Config: PATCH semantics, validation, opt-in fields.
  ConfigState cur = baseline();
  ConfigResult r = update({{"rareEnabled", "1"}, {"rareTypes", "a388 b748"}, {"rareFirstReg", "on"}}, cur);
  CHECK(r.errors.empty() && r.updated.rare.enabled && r.updated.rare.types == "A388,B748");
  CHECK(r.updated.rare.firstReg && r.updated.rare.firstType == cur.rare.firstType && !r.rebootRequired);
  r = update({{"rareTypes", "A388,BOEING747"}}, cur);
  CHECK(r.errors.size() == 1 && r.errors[0].first == "rareTypes" && same(r.updated, cur));
}

// Every row of a layout inside the panel, no two drawn things overlapping.
static bool layoutSound(const Layout &l) {
  std::vector<std::vector<int>> owner(l.h, std::vector<int>(l.w, 0));
  int id = 0;
  bool ok = true;
  auto claim = [&](int x, int y, int w, int h) {
    id++;
    if (x < 0 || y < 0 || x + w > l.w || y + h > l.h) { ok = false; return; }
    for (int yy = y; yy < y + h; yy++)
      for (int xx = x; xx < x + w; xx++) {
        if (owner[yy][xx]) ok = false;
        owner[yy][xx] = id;
      }
  };
  for (const TextRow *r : {&l.airline, &l.flightAlt, &l.make, &l.model, &l.tail, &l.city})
    if (r->show) claim(r->regionX, r->y, r->regionW, 8);
  if (l.routeY >= 0) claim(0, l.routeY, l.w, 8);
  if (l.iconSize) claim(l.iconX, l.iconY, l.iconSize, l.iconSize);
  // Clock: size-2 time (16px) and size-1 date (8px), both on screen.
  bool clock = l.clockTimeY >= 0 && l.clockTimeY + 16 <= l.clockDateY && l.clockDateY + 8 <= l.h;
  return ok && clock;
}

static void panels() {
  size_t n = 0;
  const PanelSpec *specs = panelSpecs(&n);
  CHECK(n == 4);
  for (size_t i = 0; i < n; i++) {
    PanelSize s;
    CHECK(parsePanelSize(specs[i].name, &s) && s == specs[i].size);
    Layout l = layoutFor(s);
    CHECK(l.w == specs[i].w && l.h == specs[i].h);
    CHECK(layoutSound(l));
    // Every panel shows the flight, the type and the route; the airline and
    // the cities either have a row or ride along on another.
    CHECK(l.flightAlt.show && l.model.show && l.routeY >= 0 && l.city.show);
    CHECK(l.airline.show || l.airlineInCity);
    CHECK(l.tail.show || l.modelWithTail);
    CHECK(l.iconSize == 24 || l.iconSize == 16);
    CHECK(l.city.avail == 0);
  }
  PanelSize s;
  CHECK(!parsePanelSize("128x64", &s) && !parsePanelSize("", &s));

  // 64x64 is exactly the pre-1.6 layout.
  Layout l = layoutFor(PanelSize::P64x64);
  CHECK(l.airline.y == 0 && l.flightAlt.y == 10 && l.make.y == 20 && l.model.y == 28 && l.tail.y == 36);
  CHECK(l.routeY == 46 && l.city.y == 56 && l.iconSize == 24 && l.iconX == 0 && l.iconY == 20);
  CHECK(l.make.regionX == 26 && l.make.regionW == 37 && l.airline.avail == 62);
  CHECK(!l.modelWithTail && !l.airlineInCity && l.clockTimeY == 24 && l.clockDateY == 44);

  CHECK(panelNeedsE(PanelSize::P64x64) && panelNeedsE(PanelSize::P80x40) && panelNeedsE(PanelSize::P96x48));
  CHECK(!panelNeedsE(PanelSize::P64x32));
  CHECK(resolvePanelDriver(PanelDriver::Auto, PanelSize::P64x64) == PanelDriver::FM6126A);
  CHECK(resolvePanelDriver(PanelDriver::Auto, PanelSize::P64x32) == PanelDriver::ShiftReg);
  CHECK(resolvePanelDriver(PanelDriver::ShiftReg, PanelSize::P64x64) == PanelDriver::ShiftReg);
  PanelDriver d;
  CHECK(parsePanelDriver("fm6126a", &d) && d == PanelDriver::FM6126A && !parsePanelDriver("ICN2038S", &d));
  PanelDecoder dec;
  CHECK(parsePanelDecoder("sm5368", &dec) && dec == PanelDecoder::SM5368 && !parsePanelDecoder("x", &dec));
  CHECK(std::string(panelDriverName(PanelDriver::Auto)) == "auto");
  CHECK(std::string(panelDecoderName(PanelDecoder::Standard)) == "standard");

  // Downscale: a flat colour stays that colour; a 3px-period stripe pattern
  // keeps its corner pixels dominant.
  uint16_t src[24 * 24], dst[16 * 16];
  for (auto &p : src) p = 0xF81F;
  downscaleIcon24to16(src, dst);
  bool flat = true;
  for (auto p : dst) flat = flat && p == 0xF81F;
  CHECK(flat);
  for (int i = 0; i < 24 * 24; i++) src[i] = 0xFFFF;
  downscaleIcon24to16(src, dst);
  CHECK(dst[0] == 0xFFFF && dst[255] == 0xFFFF);
  for (int i = 0; i < 24 * 24; i++) src[i] = 0;
  src[0] = 0xFFFF; // one white corner pixel: weight 4/9
  downscaleIcon24to16(src, dst);
  CHECK(dst[0] == (uint16_t)(((31 * 4 + 4) / 9) << 11 | ((63 * 4 + 4) / 9) << 5 | ((31 * 4 + 4) / 9)));
  CHECK(dst[1] == 0 && dst[16] == 0);

  CHECK(joinText("A359", "9V-SHM", " ") == "A359 9V-SHM");
  CHECK(joinText("", "9V-SHM", " ") == "9V-SHM" && joinText("A359", "", " ") == "A359");

  // Config: panel fields validate, and any change needs a reboot.
  ConfigState cur = baseline();
  ConfigResult r = update({{"panel", "96x48"}, {"panelDecoder", "sm5368"}, {"panelSwapRB", "1"}}, cur);
  CHECK(r.errors.empty() && r.rebootRequired && r.updated.panel == PanelSize::P96x48);
  CHECK(r.updated.panelDecoder == PanelDecoder::SM5368 && r.updated.panelSwapRB && !r.updated.panelClkPhase);
  r = update({{"panel", "64x64"}, {"panelDriver", "auto"}}, cur);
  CHECK(r.errors.empty() && !r.rebootRequired);
  r = update({{"panel", "32x16"}}, cur);
  CHECK(r.errors.size() == 1 && r.errors[0].first == "panel" && same(r.updated, cur));
  r = update({{"panelDriver", "bogus"}}, cur);
  CHECK(r.errors.size() == 1 && r.errors[0].first == "panelDriver");
}

static void wifiSetup() {
  CHECK(isValidSsid("Home"));
  CHECK(isValidSsid(std::string(32, 'a')));
  CHECK(!isValidSsid(""));
  CHECK(!isValidSsid(std::string(33, 'a')));
  CHECK(isValidWifiPassword(""));
  CHECK(isValidWifiPassword("12345678"));
  CHECK(isValidWifiPassword(std::string(63, 'x')));
  CHECK(isValidWifiPassword(std::string(64, 'a')));   // hex PSK
  CHECK(!isValidWifiPassword(std::string(64, 'z')));  // 64 chars must be hex
  CHECK(!isValidWifiPassword("1234567"));
  CHECK(!isValidWifiPassword("tab\there!"));
  CHECK(isValidAdminUser("admin"));
  for (const char *bad : {"", "a b", "a:b"}) CHECK(!isValidAdminUser(bad));
  CHECK(!isValidAdminUser(std::string(33, 'a')));
  CHECK(isValidAdminPassword("correct horse"));
  for (const char *bad : {"", "short", "changeme"}) CHECK(!isValidAdminPassword(bad));
  CHECK(!isValidAdminPassword(std::string(65, 'a')));
  CHECK(setupApSsid(0x1a, 0x2b) == "MFW-1A2B");
  uint32_t seq = 0;
  std::string pw = makeApPassword([&] { return seq++; });
  CHECK(pw == "abcdefgh");
  uint32_t calls = 0;  // values in the biased tail are skipped, not folded
  pw = makeApPassword([&] { return calls++ == 0 ? UINT32_MAX : 3u; });
  CHECK(pw == "dddddddd" && calls == 9);
  CHECK(validateSetup("Home", "12345678", "admin", "correct horse", true).empty());
  CHECK(validateSetup("Home", "12345678", "", "", false).empty());  // WiFi only, admin already set
  auto e = validateSetup("", "short", "admin", "", true);
  CHECK(e.size() == 3 && e[0].first == "ssid" && e[1].first == "password" && e[2].first == "adminPassword");
  CHECK(validateSetup("Home", "", "a:b", "correct horse", false).size() == 1);  // changing admin: user checked too
}

static void radar() {
  CHECK(radarMark(false, 201) == RadarMark::Climb && radarMark(false, -201) == RadarMark::Descend);
  CHECK(radarMark(false, 200) == RadarMark::Level && radarMark(true, 900) == RadarMark::Emergency);
  // Every state has its own shape.
  std::vector<int> shapes;
  for (RadarMark m : {RadarMark::Level, RadarMark::Climb, RadarMark::Descend, RadarMark::Emergency}) {
    int bits = 0;
    for (int dy = -1; dy <= 1; dy++)
      for (int dx = -1; dx <= 1; dx++) bits = bits * 2 + radarMarkPixel(m, dx, dy);
    for (int s : shapes) CHECK(s != bits);
    shapes.push_back(bits);
  }
  CHECK(radarFresh(1, 0) && radarFresh(1, 89999) && !radarFresh(1, 90000) && !radarFresh(0, 0));

  size_t n;
  const PanelSpec *specs = panelSpecs(&n);
  for (size_t i = 0; i < n; i++) {
    const int w = specs[i].w, h = specs[i].h;
    RadarLayout l = radarLayoutFor(w, h);
    // The scope stays on the panel and clear of the text.
    CHECK(l.cx - l.r >= 0 && l.cy - l.r >= 0 && l.cx + l.r < w && l.cy + l.r < h);
    if (l.column) CHECK(l.cx + l.r < l.textX && l.textX + textWidthPx(5) <= w && l.distanceY + 8 <= h);
    else CHECK(l.cy - l.r >= 8 && l.cy + l.r < l.nearest.y);
    CHECK(l.nearest.regionX + l.nearest.regionW <= w && l.nearest.y + 8 <= h);
    // North up, clockwise.
    RadarPoint nn = radarPoint(l, 0, 1), e = radarPoint(l, 90, 1), s = radarPoint(l, 180, 1), we = radarPoint(l, 270, 1);
    CHECK(nn.x == l.cx && nn.y == l.cy - l.r && e.x == l.cx + l.r && e.y == l.cy);
    CHECK(s.x == l.cx && s.y == l.cy + l.r && we.x == l.cx - l.r && we.y == l.cy);
    RadarPoint home = radarPoint(l, 123, 0);
    CHECK(home.x == l.cx && home.y == l.cy);
  }
  CHECK(!needsScroll(7, radarLayoutFor(64, 64).nearest.avail));  // SIA1234
  RadarPoint t = radarTick({10, 10}, 90);
  CHECK(t.x == 14 && t.y == 10);
}

int main() {
  versions();
  offsets();
  validation();
  night();
  layout();
  webPaths();
  text();
  config();
  squawks();
  eta();
  overheadCue();
  playlistLogic();
  cityRow();
  timezones();
  markerAndButton();
  history();
  rare();
  panels();
  wifiSetup();
  radar();
  std::printf("%d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}
