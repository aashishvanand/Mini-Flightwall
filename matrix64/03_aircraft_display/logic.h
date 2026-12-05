// Pure, hardware-free logic for 03_aircraft_display: parsing, validation,
// the night window, text conversion and config updates. No Arduino headers,
// so tests/firmware/ compiles and tests it on the host with plain g++; the
// .ino wraps these with its Arduino String / WebServer plumbing.
#pragma once

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace mfw {

// ---- Versions -------------------------------------------------------------

// "major.minor.patch", digits only. False on anything else, so a garbage
// version can be told apart from a real older one.
inline bool parseVersion(const char *v, int *major, int *minor, int *patch) {
  if (!v) return false;
  int parts[3] = {0, 0, 0};
  int idx = 0, digits = 0;
  for (const char *p = v;; p++) {
    if (*p >= '0' && *p <= '9') {
      if (++digits > 6) return false;
      parts[idx] = parts[idx] * 10 + (*p - '0');
    } else if (*p == '.' || *p == '\0') {
      if (digits == 0) return false;
      if (*p == '\0') break;
      if (++idx > 2) return false;
      digits = 0;
    } else {
      return false;
    }
  }
  if (idx != 2) return false;
  *major = parts[0];
  *minor = parts[1];
  *patch = parts[2];
  return true;
}

// True only if `candidate` parses as strictly older than `current`; fails
// open (false) on anything unparseable -- a convenience guard, not security.
inline bool isVersionOlder(const char *candidate, const char *current) {
  int a[3], b[3];
  if (!parseVersion(candidate, &a[0], &a[1], &a[2]) || !parseVersion(current, &b[0], &b[1], &b[2])) return false;
  for (int i = 0; i < 3; i++)
    if (a[i] != b[i]) return a[i] < b[i];
  return false;
}

// ---- Config validation ----------------------------------------------------

// "+8:00", "-5:30", "8", "+05:45" -> seconds. UTC-14..+14 only.
inline bool parseUtcOffset(const char *s, long *outSec) {
  if (!s) return false;
  std::string t(s);
  size_t b = t.find_first_not_of(" \t"), e = t.find_last_not_of(" \t");
  if (b == std::string::npos) return false;
  t = t.substr(b, e - b + 1);
  bool negative = false;
  size_t i = 0;
  if (t[0] == '+' || t[0] == '-') {
    negative = t[0] == '-';
    i = 1;
  }
  size_t colon = t.find(':', i);
  std::string hourStr = colon != std::string::npos ? t.substr(i, colon - i) : t.substr(i);
  std::string minStr = colon != std::string::npos ? t.substr(colon + 1) : "0";
  if (hourStr.empty() || hourStr.size() > 2 || minStr.empty() || minStr.size() > 2) return false;
  for (char c : hourStr) if (!isdigit((unsigned char)c)) return false;
  for (char c : minStr) if (!isdigit((unsigned char)c)) return false;
  long hours = atol(hourStr.c_str()), mins = atol(minStr.c_str());
  if (hours > 14 || mins > 59 || (hours == 14 && mins > 0)) return false;
  long total = hours * 3600 + mins * 60;
  *outSec = negative ? -total : total;
  return true;
}

// A bare hostname or IP literal for configTime() -- not a URL.
inline bool isPlausibleNtpServer(const char *s) {
  size_t n = s ? strlen(s) : 0;
  if (n == 0 || n > 63) return false;
  for (size_t i = 0; i < n; i++) {
    char c = s[i];
    if (!(isalnum((unsigned char)c) || c == '.' || c == '-' || c == ':')) return false;
  }
  return true;
}

// One DNS label (RFC 1123): 1-31 chars of a-z, 0-9 and '-', not starting or
// ending with '-'. Also what mDNS advertises as <hostname>.local.
inline bool isValidHostname(const char *s) {
  size_t n = s ? strlen(s) : 0;
  if (n == 0 || n > 31 || s[0] == '-' || s[n - 1] == '-') return false;
  for (size_t i = 0; i < n; i++) {
    char c = s[i];
    if (!(isalnum((unsigned char)c) || c == '-')) return false;
  }
  return true;
}

// Checkbox/boolean form values. Explicit only: "" is not a value.
inline bool parseBool(const char *v, bool *out) {
  if (!v) return false;
  std::string s(v);
  for (auto &c : s) c = (char)tolower((unsigned char)c);
  if (s == "1" || s == "true" || s == "on" || s == "yes") { *out = true; return true; }
  if (s == "0" || s == "false" || s == "off" || s == "no") { *out = false; return true; }
  return false;
}

inline bool parseIntInRange(const char *v, long lo, long hi, long *out) {
  if (!v || !*v) return false;
  char *end = nullptr;
  long n = strtol(v, &end, 10);
  if (*end != '\0' || n < lo || n > hi) return false;
  *out = n;
  return true;
}

// ---- Night window ---------------------------------------------------------

// start > end spans midnight (23 -> 6); start == end is never night.
inline bool isNightHour(int hour, int start, int end) {
  if (start == end) return false;
  if (start < end) return hour >= start && hour < end;
  return hour >= start || hour < end;
}

// ---- Web upload paths -----------------------------------------------------

// A deploy_web.py upload target, relative to the web root: letters, digits,
// '.', '_', '-' and '/' separators only; no leading '/', no empty or dot
// segments (so no ".."), ends in ".gz", at most 96 chars.
inline bool isSafeWebPath(const char *p) {
  size_t n = p ? strlen(p) : 0;
  if (n < 4 || n > 96 || p[0] == '/') return false;
  if (strcmp(p + n - 3, ".gz") != 0) return false;
  size_t segStart = 0;
  for (size_t i = 0; i <= n; i++) {
    char c = p[i];
    if (c == '/' || c == '\0') {
      size_t len = i - segStart;
      if (len == 0) return false;
      if (p[segStart] == '.') return false;  // ".", "..", hidden files
      segStart = i + 1;
      continue;
    }
    if (!(isalnum((unsigned char)c) || c == '.' || c == '_' || c == '-')) return false;
  }
  return true;
}

// ---- Display text ---------------------------------------------------------

// UTF-8 -> the CP437 code page of Adafruit GFX's built-in 6x8 font (with
// cp437(true)), one byte per glyph so the 6px-per-char width math holds.
// Latin-1 letters with a CP437 glyph map to it; other accented letters fall
// back to their base letter; anything else becomes '?'. Control bytes are
// dropped. Output is capped at maxChars glyphs.
inline std::string utf8ToCp437(const char *in, size_t maxChars) {
  // U+00A0..U+00FF -> CP437 (0 = no glyph, use the ASCII fallback below).
  static const unsigned char latin1[96] = {
      0xFF, 0xAD, 0x9B, 0x9C, 0, 0x9D, 0, 0, 0, 0, 0xA6, 0xAE, 0xAA, 0, 0, 0,     // A0-AF
      0xF8, 0xF1, 0xFD, 0, 0, 0xE6, 0, 0xFA, 0, 0, 0xA7, 0xAF, 0xAC, 0xAB, 0, 0xA8,  // B0-BF
      0, 0, 0, 0, 0x8E, 0x8F, 0x92, 0x80, 0, 0x90, 0, 0, 0, 0, 0, 0,             // C0-CF
      0, 0xA5, 0, 0, 0, 0, 0x99, 0, 0, 0, 0, 0, 0x9A, 0, 0, 0xE1,                // D0-DF
      0x85, 0xA0, 0x83, 0, 0x84, 0x86, 0x91, 0x87, 0x8A, 0x82, 0x88, 0x89, 0x8D, 0xA1, 0x8C, 0x8B,  // E0-EF
      0, 0xA4, 0x95, 0xA2, 0x93, 0, 0x94, 0xF6, 0, 0x97, 0xA3, 0x96, 0x81, 0, 0, 0x98,  // F0-FF
  };
  static const char latin1Ascii[] =  // base letters for U+00C0..U+00FF
      "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTs"
      "aaaaaaaceeeeiiiidnooooo/ouuuuyty";
  std::string out;
  if (!in) return out;
  const unsigned char *p = (const unsigned char *)in;
  while (*p && out.size() < maxChars) {
    unsigned cp;
    int extra;
    if (*p < 0x80) { cp = *p; extra = 0; }
    else if ((*p & 0xE0) == 0xC0) { cp = *p & 0x1F; extra = 1; }
    else if ((*p & 0xF0) == 0xE0) { cp = *p & 0x0F; extra = 2; }
    else if ((*p & 0xF8) == 0xF0) { cp = *p & 0x07; extra = 3; }
    else { p++; out += '?'; continue; }  // stray continuation/invalid lead byte
    p++;
    bool ok = true;
    for (int i = 0; i < extra; i++) {
      if ((*p & 0xC0) != 0x80) { ok = false; break; }
      cp = (cp << 6) | (*p++ & 0x3F);
    }
    if (!ok) { out += '?'; continue; }
    if (cp < 0x20 || cp == 0x7F) continue;            // control characters
    if (cp < 0x80) { out += (char)cp; continue; }
    if (cp >= 0xA0 && cp <= 0xFF && latin1[cp - 0xA0]) { out += (char)latin1[cp - 0xA0]; continue; }
    if (cp >= 0xC0 && cp <= 0xFF) { out += latin1Ascii[cp - 0xC0]; continue; }
    switch (cp) {
      case 0x2013: case 0x2014: out += '-'; break;     // en/em dash
      case 0x2018: case 0x2019: out += '\''; break;    // curly quotes
      case 0x201C: case 0x201D: out += '"'; break;
      case 0x2192: out += (char)0x1A; break;           // right arrow
      default: out += '?';
    }
  }
  return out;
}

// ---- Config updates (POST /api/config) -------------------------------------

struct ConfigState {
  std::string hostname;
  int brightness = 60;
  bool tzOverride = false;
  long tzOffsetSec = 0;
  bool nightMode = false;
  int nightBrightness = 10;
  int nightStart = 23;
  int nightEnd = 6;
  std::string ntpServer;
};

struct ConfigResult {
  std::vector<std::pair<std::string, std::string>> errors;  // field -> message
  bool rebootRequired = false;
  ConfigState updated;
};

// Looks a request field up: true and *value set if present.
using ArgLookup = std::function<bool(const char *key, std::string *value)>;

// PATCH semantics: only fields present in the request change, so the
// Dashboard's brightness-only request leaves night mode and the timezone
// override alone. Booleans need an explicit value ("1"/"0", "on"/"off"...).
// The one exception is the legacy HTML-form shape, where an unchecked box is
// simply absent: with fullForm=1 present, a missing checkbox means false.
// All-or-nothing: if any field is invalid, `updated` equals `current` and
// errors lists every bad field.
inline ConfigResult applyConfigUpdate(const ArgLookup &arg, const ConfigState &current) {
  ConfigResult r;
  ConfigState next = current;
  std::string v;
  auto err = [&](const char *field, const char *msg) { r.errors.emplace_back(field, msg); };
  bool fullForm = arg("fullForm", &v);

  if (arg("hostname", &v)) {
    if (!isValidHostname(v.c_str())) err("hostname", "1-31 letters, digits or '-', not starting or ending with '-'");
    else if (v != current.hostname) { next.hostname = v; r.rebootRequired = true; }
  }
  long n;
  if (arg("brightness", &v)) {
    if (!parseIntInRange(v.c_str(), 1, 255, &n)) err("brightness", "1-255");
    else next.brightness = (int)n;
  }

  auto boolField = [&](const char *key, bool *dst) {
    bool b;
    if (arg(key, &v)) {
      if (parseBool(v.c_str(), &b)) *dst = b;
      else err(key, "expected true/false");
    } else if (fullForm) {
      *dst = false;
    }
  };
  bool tzOverride = current.tzOverride;
  boolField("tzOverrideEnabled", &tzOverride);
  if (tzOverride) {
    long sec;
    if (arg("tzOffset", &v)) {
      if (!parseUtcOffset(v.c_str(), &sec)) err("tzOffset", "UTC offset like +8:00 or -5:30");
      else { if (sec != current.tzOffsetSec || !current.tzOverride) r.rebootRequired = true; next.tzOffsetSec = sec; }
    } else if (!current.tzOverride) {
      err("tzOffset", "required when the override is enabled");
    }
  }
  if (tzOverride != current.tzOverride) r.rebootRequired = true;
  next.tzOverride = tzOverride;

  boolField("nightModeEnabled", &next.nightMode);
  if (arg("nightBrightness", &v)) {
    if (!parseIntInRange(v.c_str(), 1, 255, &n)) err("nightBrightness", "1-255");
    else next.nightBrightness = (int)n;
  }
  if (arg("nightStart", &v)) {
    if (!parseIntInRange(v.c_str(), 0, 23, &n)) err("nightStart", "hour 0-23");
    else next.nightStart = (int)n;
  }
  if (arg("nightEnd", &v)) {
    if (!parseIntInRange(v.c_str(), 0, 23, &n)) err("nightEnd", "hour 0-23");
    else next.nightEnd = (int)n;
  }
  if (arg("ntpServer", &v)) {
    if (!isPlausibleNtpServer(v.c_str())) err("ntpServer", "hostname or IP, not a URL");
    else if (v != current.ntpServer) { next.ntpServer = v; r.rebootRequired = true; }
  }

  if (!r.errors.empty()) {
    r.updated = current;
    r.rebootRequired = false;
  } else {
    r.updated = next;
  }
  return r;
}

}  // namespace mfw
