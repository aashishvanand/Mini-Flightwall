// Host-side tests for matrix64/03_aircraft_display/logic.h.
//   make -C tests/firmware        (or: g++ -std=c++17 -I matrix64/03_aircraft_display ...)
#include <cstdio>
#include <map>
#include <string>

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
         a.nightStart == b.nightStart && a.nightEnd == b.nightEnd && a.ntpServer == b.ntpServer;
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

int main() {
  versions();
  offsets();
  validation();
  night();
  webPaths();
  text();
  config();
  std::printf("%d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}
