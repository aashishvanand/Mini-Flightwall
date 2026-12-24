// Pure, hardware-free logic for 03_aircraft_display: parsing, validation,
// the night window, layout math, text conversion and config updates. No
// Arduino headers, so tests/firmware/ compiles and tests it on the host with
// plain g++; the .ino wraps these with its Arduino String / WebServer plumbing.
#pragma once

#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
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

// ---- Payload fields ---------------------------------------------------------

// Transponder codes that mean trouble: 7500 unlawful interference, 7600 radio
// failure, 7700 general emergency. Exact 4-character match only.
inline bool isEmergencySquawk(const char *s) {
  if (!s || strlen(s) != 4) return false;
  return strcmp(s, "7500") == 0 || strcmp(s, "7600") == 0 || strcmp(s, "7700") == 0;
}

// The payload's etaMin as city-row text: "~45m", "~1h 23m", "~2h". Under a
// minute still reads "~1m" (it's an estimate, never "now"). Negative = no ETA
// = "".
inline std::string formatEta(long minutes) {
  if (minutes < 0) return "";
  if (minutes < 1) minutes = 1;
  char buf[32];  // worst case "~<long>h <long>m" fits; GCC 15 checks this
  long h = minutes / 60, m = minutes % 60;
  if (h == 0) snprintf(buf, sizeof(buf), "~%ldm", m);
  else if (m == 0) snprintf(buf, sizeof(buf), "~%ldh", h);
  else snprintf(buf, sizeof(buf), "~%ldh %02ldm", h, m);
  return buf;
}

// "Overhead now" cue: each aircraft blinks the border once per overhead pass.
// `cued` carries over between pushes for an aircraft that is still overhead
// (so neither the 30s re-push nor the playlist coming back round to it
// re-blinks), and resets once it's no longer overhead.
inline bool carryOverheadCued(bool wasListed, bool wasOverhead, bool wasCued, bool overheadNow) {
  return overheadNow && wasListed && wasOverhead && wasCued;
}

// The blink itself: OVERHEAD_BLINKS times on for OVERHEAD_BLINK_MS, off for
// the same, then done (elapsed is ms since the cue started).
constexpr unsigned long OVERHEAD_BLINK_MS = 250;
constexpr int OVERHEAD_BLINKS = 3;
inline bool overheadBorderOn(unsigned long elapsedMs) {
  if (elapsedMs >= 2 * OVERHEAD_BLINK_MS * OVERHEAD_BLINKS) return false;
  return (elapsedMs / OVERHEAD_BLINK_MS) % 2 == 0;
}

// ---- Playlist -----------------------------------------------------------------
// A push can carry several aircraft ({"aircraft": [...]}); the panel shows one
// at a time and moves to the next every slot. Entries are identified by the
// payload's id (icao24), falling back to the flight text.

// Whose turn it is: remembers, by id, the order aircraft were last shown in.
// Going by list position instead would favour some aircraft, because the list
// is sorted by distance and that order changes from push to push.
class PlaylistTurns {
 public:
  void shown(const std::string &id) {
    for (size_t i = 0; i < order_.size(); i++)
      if (order_[i] == id) { order_.erase(order_.begin() + i); break; }
    if (order_.size() >= CAPACITY) order_.erase(order_.begin());
    order_.push_back(id);
  }

  // The entry shown longest ago (never shown counts as longest; ties go to the
  // nearest, which is listed first), leaving out `current`. -1 for an empty list.
  // Entries that share an id (a push without ids or flight texts) can't be told
  // apart, so such a list is simply shown in order.
  int next(const std::vector<std::string> &ids, int current) const {
    for (size_t i = 0; i < ids.size(); i++)
      for (size_t j = i + 1; j < ids.size(); j++)
        if (ids[i] == ids[j]) return (current + 1) % (int)ids.size();
    int best = -1;
    size_t bestRank = 0;
    for (size_t i = 0; i < ids.size(); i++) {
      if ((int)i == current && ids.size() > 1) continue;
      size_t rank = 0;  // 0 = never shown, else 1 = longest ago
      for (size_t j = 0; j < order_.size(); j++)
        if (order_[j] == ids[i]) rank = j + 1;
      if (best < 0 || rank < bestRank) { best = (int)i; bestRank = rank; }
    }
    return best;
  }

 private:
  static constexpr size_t CAPACITY = 32;
  std::vector<std::string> order_;  // shown longest ago first
};

// Which entry to show after a new list arrives: an emergency squawk first
// (it holds the panel, see playlistHolding()); else the aircraft already on
// screen, so the 30s re-push doesn't restart the rotation; else whoever's
// turn it is. -1 for an empty list.
inline int playlistIndexAfterPush(const std::vector<std::string> &ids, const std::vector<bool> &emergency,
                                  const std::string &showingId, const PlaylistTurns &turns) {
  if (ids.empty()) return -1;
  for (size_t i = 0; i < emergency.size() && i < ids.size(); i++)
    if (emergency[i]) return (int)i;
  if (!showingId.empty())
    for (size_t i = 0; i < ids.size(); i++)
      if (ids[i] == showingId) return (int)i;
  return turns.next(ids, -1);
}

// An emergency entry pins the panel to itself: no rotation while one is listed.
inline bool playlistHolding(const std::vector<bool> &emergency) {
  for (bool e : emergency)
    if (e) return true;
  return false;
}

// Time to move on: more than one entry, not holding, the slot is used up, and
// the city row has scrolled through once -- or it's taking so long that the
// others have waited PLAYLIST_MAX_EXTRA_MS on top.
constexpr unsigned long PLAYLIST_MAX_EXTRA_MS = 10000;
inline bool playlistShouldAdvance(unsigned long shownMs, unsigned long slotMs, size_t count, bool holding,
                                  bool cityPassDone) {
  if (count <= 1 || holding || shownMs < slotMs) return false;
  return cityPassDone || shownMs >= slotMs + PLAYLIST_MAX_EXTRA_MS;
}

// An airport name for the city row, minus the words every airport has:
// "Kuala Lumpur International Airport" -> "Kuala Lumpur". Whole words only; a
// name made of nothing else is kept as it is.
inline std::string shortAirportName(const std::string &name) {
  std::string out;
  size_t i = 0;
  while (i < name.size()) {
    size_t end = name.find(' ', i);
    if (end == std::string::npos) end = name.size();
    std::string word = name.substr(i, end - i);
    if (!word.empty() && word != "International" && word != "Intl" && word != "Intl." && word != "Airport") {
      if (!out.empty()) out += ' ';
      out += word;
    }
    i = end + 1;
  }
  return out.empty() ? name : out;
}

// ---- Flight history -----------------------------------------------------------
// One sighting per aircraft per pass, appended as a JSON line to FATFS.

// At most maxBytes of UTF-8, cut on a character boundary (never mid-sequence).
inline std::string utf8Truncate(const char *s, size_t maxBytes) {
  if (!s) return "";
  size_t n = strlen(s);
  if (n <= maxBytes) return s;
  size_t cut = maxBytes;
  while (cut > 0 && ((unsigned char)s[cut] & 0xC0) == 0x80) cut--;  // s[cut] is a continuation byte
  return std::string(s, cut);
}

// A JSON string literal (with the quotes). Escapes ", \ and control bytes;
// other bytes (UTF-8) pass through.
inline std::string jsonString(const std::string &s) {
  std::string out = "\"";
  for (unsigned char c : s) {
    if (c == '"') out += "\\\"";
    else if (c == '\\') out += "\\\\";
    else if (c == '\n') out += "\\n";
    else if (c < 0x20 || c == 0x7F) {
      char buf[8];
      snprintf(buf, sizeof(buf), "\\u%04x", c);
      out += buf;
    } else out += (char)c;
  }
  return out + "\"";
}

struct Sighting {
  long long t = 0;  // unix seconds
  std::string id, flight, airline, origin, dest, type, reg;
  bool newType = false, newReg = false;  // first sighting ever of this type / registration
};

// {"t":...,"id":"...","f":"SQ12","al":"...","o":"SIN","d":"KUL","ty":"A388","r":"9V-SKA"}
// plus "nt":1 / "nr":1 for a first-ever type / registration. Empty fields are
// left out to keep lines short.
inline std::string sightingJsonLine(const Sighting &s) {
  std::string out = "{\"t\":" + std::to_string(s.t);
  auto add = [&](const char *key, const std::string &v) {
    if (!v.empty()) out += std::string(",\"") + key + "\":" + jsonString(v);
  };
  add("id", s.id);
  add("f", s.flight);
  add("al", s.airline);
  add("o", s.origin);
  add("d", s.dest);
  add("ty", s.type);
  add("r", s.reg);
  if (s.newType) out += ",\"nt\":1";
  if (s.newReg) out += ",\"nr\":1";
  return out + "}";
}

// Remembers when each aircraft (id + flight) was last recorded; a sighting
// is new if that was more than windowSec ago, or never. Keeps the most
// recent `capacity` keys (the playlist holds 6, so 64 is plenty).
class SightingDedupe {
 public:
  SightingDedupe(size_t capacity, long long windowSec) : cap_(capacity), window_(windowSec) {}

  // True (and remembers it) if this sighting should be recorded.
  bool shouldRecord(const std::string &key, long long now) {
    for (auto &e : seen_) {
      if (e.first == key) {
        if (now - e.second < window_) return false;
        e.second = now;
        return true;
      }
    }
    remember(key, now);
    return true;
  }

  // Seeds from history already on flash (after a reboot) without recording.
  void remember(const std::string &key, long long t) {
    for (auto &e : seen_)
      if (e.first == key) { if (t > e.second) e.second = t; return; }
    if (seen_.size() >= cap_) {
      size_t oldest = 0;
      for (size_t i = 1; i < seen_.size(); i++)
        if (seen_[i].second < seen_[oldest].second) oldest = i;
      seen_.erase(seen_.begin() + oldest);
    }
    seen_.emplace_back(key, t);
  }

  void clear() { seen_.clear(); }
  size_t size() const { return seen_.size(); }

 private:
  size_t cap_;
  long long window_;
  std::vector<std::pair<std::string, long long>> seen_;
};

// ---- Rare-aircraft alerts -------------------------------------------------------

// The watch list: ICAO type designators (A388, B748, C5M), 2-4 letters/digits
// each, separated by commas and/or spaces, up to RARE_MAX_TYPES. Normalized
// to upper case, duplicates dropped, joined with ",". Empty is valid (no
// watched types). False on a bad code or too many.
constexpr size_t RARE_MAX_TYPES = 16;
inline bool normalizeTypeList(const char *in, std::string *out) {
  std::vector<std::string> codes;
  std::string cur;
  auto flush = [&]() -> bool {
    if (cur.empty()) return true;
    if (cur.size() < 2 || cur.size() > 4) return false;
    bool dup = false;
    for (auto &c : codes) dup = dup || c == cur;
    if (!dup) codes.push_back(cur);
    cur.clear();
    return codes.size() <= RARE_MAX_TYPES;
  };
  for (const char *p = in ? in : ""; *p; p++) {
    char c = *p;
    if (c == ',' || c == ' ' || c == '\t') {
      if (!flush()) return false;
    } else if (isalnum((unsigned char)c)) {
      cur += (char)toupper((unsigned char)c);
    } else {
      return false;
    }
  }
  if (!flush()) return false;
  std::string joined;
  for (size_t i = 0; i < codes.size(); i++) joined += (i ? "," : "") + codes[i];
  *out = joined;
  return true;
}

// `type` (case-insensitive) is one of the normalized list's codes.
inline bool typeInList(const std::string &list, const char *type) {
  if (!type || !*type) return false;
  std::string t;
  for (const char *p = type; *p; p++) t += (char)toupper((unsigned char)*p);
  size_t start = 0;
  while (start <= list.size()) {
    size_t comma = list.find(',', start);
    if (comma == std::string::npos) comma = list.size();
    if (list.compare(start, comma - start, t) == 0 && comma - start == t.size()) return true;
    start = comma + 1;
  }
  return false;
}

struct RareConfig {
  bool enabled = false;      // the whole feature is opt-in
  std::string types;         // normalized watch list
  bool firstType = true;     // a type never seen before
  bool firstReg = false;     // a registration never seen before (noisy at first: they're all new)
};

// Should this aircraft be highlighted? newType/newReg: this is the first
// sighting ever of its type/registration (kept for the whole pass).
inline bool isRare(const RareConfig &c, const char *type, bool newType, bool newReg) {
  if (!c.enabled) return false;
  return typeInList(c.types, type) || (c.firstType && newType) || (c.firstReg && newReg);
}

// A rare aircraft gets a double playlist slot.
inline unsigned long playlistSlotMs(unsigned long baseMs, bool rare) { return rare ? 2 * baseMs : baseMs; }

// The gold border: rare, and not an emergency (emergencies win; the overhead
// blink is drawn on top of either).
inline bool showRareBorder(bool rare, bool emergency) { return rare && !emergency; }

// FNV-1a over the upper-cased text: how the seen-type/registration sets store
// values (4 bytes each on flash).
inline uint32_t seenHash(const char *s) {
  uint32_t h = 0x811c9dc5u;
  for (const char *p = s ? s : ""; *p; p++) {
    h ^= (uint8_t)toupper((unsigned char)*p);
    h *= 0x01000193u;
  }
  return h;
}

// Every type (or registration) ever seen, as sorted hashes. A collision can
// only hide a "first" (never invent one): ~1% odds across 10,000 registrations.
class SeenSet {
 public:
  bool contains(uint32_t h) const {
    size_t lo = 0, hi = v_.size();
    while (lo < hi) {
      size_t mid = (lo + hi) / 2;
      if (v_[mid] < h) lo = mid + 1;
      else hi = mid;
    }
    return lo < v_.size() && v_[lo] == h;
  }
  // True if it was new.
  bool insert(uint32_t h) {
    size_t lo = 0, hi = v_.size();
    while (lo < hi) {
      size_t mid = (lo + hi) / 2;
      if (v_[mid] < h) lo = mid + 1;
      else hi = mid;
    }
    if (lo < v_.size() && v_[lo] == h) return false;
    v_.insert(v_.begin() + lo, h);
    return true;
  }
  void clear() { v_.clear(); }
  size_t size() const { return v_.size(); }

 private:
  std::vector<uint32_t> v_;
};

// ---- Night window ---------------------------------------------------------

// start > end spans midnight (23 -> 6); start == end is never night.
inline bool isNightHour(int hour, int start, int end) {
  if (start == end) return false;
  if (start < end) return hour >= start && hour < end;
  return hour >= start || hour < end;
}

// ---- Time zone ---------------------------------------------------------------

// Offset from UTC in seconds, from the same instant broken down both ways
// (newlib's struct tm has no tm_gmtoff).
inline long utcOffsetSec(const struct tm &local, const struct tm &utc) {
  int day = local.tm_year != utc.tm_year ? (local.tm_year > utc.tm_year ? 1 : -1) : local.tm_yday - utc.tm_yday;
  return day * 86400L + (local.tm_hour - utc.tm_hour) * 3600L + (local.tm_min - utc.tm_min) * 60L +
         (local.tm_sec - utc.tm_sec);
}

// A POSIX TZ rule with daylight saving, as the Config tab sends it:
// "STD0DST-1,M3.5.0/1,M10.5.0/2". Only that shape: names of 3+ letters, and
// both changes as Mm.w.d.
inline bool isPosixTzRule(const char *s) {
  size_t n = s ? strlen(s) : 0;
  if (n < 10 || n > 63) return false;
  const char *p = s;
  auto name = [&] { int c = 0; while (isalpha((unsigned char)*p)) { p++; c++; } return c >= 3; };
  auto num = [&](long lo, long hi) {
    if (!isdigit((unsigned char)*p)) return false;
    char *end;
    long v = strtol(p, &end, 10);
    p = end;
    return v >= lo && v <= hi;
  };
  auto clock = [&](long maxHour) {  // h[:mm]
    if (!num(0, maxHour)) return false;
    if (*p != ':') return true;
    p++;
    return num(0, 59);
  };
  auto offset = [&] { if (*p == '+' || *p == '-') p++; return clock(14); };
  auto change = [&] {
    if (*p++ != ',') return false;
    if (*p++ != 'M') return false;
    if (!num(1, 12) || *p++ != '.') return false;
    if (!num(1, 5) || *p++ != '.') return false;
    if (!num(0, 6)) return false;
    if (*p != '/') return true;
    p++;
    return clock(24);
  };
  return name() && offset() && name() && offset() && change() && change() && *p == '\0';
}

// An IANA zone name ("America/Argentina/Buenos_Aires"), kept only so the
// Config tab can show what was picked. Empty = none.
inline bool isPlausibleZoneName(const char *s) {
  size_t n = s ? strlen(s) : 0;
  if (n > 48) return false;
  for (size_t i = 0; i < n; i++)
    if (!(isalnum((unsigned char)s[i]) || strchr("/_+-", s[i]))) return false;
  return true;
}

// Wait before the next automatic lookup: a day after a success; after a
// failure 5 minutes, doubling up to an hour.
inline unsigned long tzRetryMs(unsigned failures) {
  if (failures == 0) return 24UL * 60 * 60 * 1000;
  unsigned long ms = 5UL * 60 * 1000;
  for (unsigned i = 1; i < failures && ms < 3600000UL; i++) ms *= 2;
  return ms > 3600000UL ? 3600000UL : ms;
}

// ---- Clock marker ------------------------------------------------------------

// What the idle clock's corner shows: nothing while the workflow is in touch,
// so an empty sky can be told apart from no data and from no WiFi.
enum class ClockMarker { None, NoData, NoWifi };
constexpr unsigned long NO_DATA_AFTER_MS = 5UL * 60 * 1000;
inline ClockMarker clockMarker(bool wifiUp, unsigned long sinceContactMs) {
  if (!wifiUp) return ClockMarker::NoWifi;
  return sinceContactMs >= NO_DATA_AFTER_MS ? ClockMarker::NoData : ClockMarker::None;
}

// ---- Radar (idle screen) -------------------------------------------------------
// North is up and home is in the middle; the outer ring is the range n8n sent.

enum class RadarMark { Level, Climb, Descend, Emergency };

struct RadarContact {
  std::string flight;
  float distanceKm = 0, bearingDeg = 0;
  float trackDeg = -1;  // direction of flight; <0 = unknown
  RadarMark mark = RadarMark::Level;
};

// Same +-200 ft/min band as the flight row's arrows.
inline RadarMark radarMark(bool emergency, long verticalRateFpm) {
  if (emergency) return RadarMark::Emergency;
  return verticalRateFpm > 200 ? RadarMark::Climb : verticalRateFpm < -200 ? RadarMark::Descend : RadarMark::Level;
}

// The marks' 3x3 pixels, (0,0) in the middle: arrowhead up, arrowhead down, plus, x.
inline bool radarMarkPixel(RadarMark m, int dx, int dy) {
  switch (m) {
    case RadarMark::Climb: return dy == 0 || (dy < 0) == (dx == 0);
    case RadarMark::Descend: return dy == 0 || (dy > 0) == (dx == 0);
    case RadarMark::Emergency: return dx * dx == dy * dy;
    case RadarMark::Level: break;
  }
  return dx == 0 || dy == 0;
}

// n8n polls every 30s: two missed polls are tolerated, then the positions are
// too old to draw.
constexpr unsigned long RADAR_FRESH_MS = 90UL * 1000;
inline bool radarFresh(size_t contacts, unsigned long ageMs) { return contacts > 0 && ageMs < RADAR_FRESH_MS; }

struct RadarPoint { int x, y; };

// ---- BOOT button ---------------------------------------------------------------

// True once per press, when the button has been down for holdMs without a break.
class HoldDetector {
 public:
  explicit HoldDetector(unsigned long holdMs) : holdMs_(holdMs) {}
  bool update(bool down, unsigned long now) {
    if (!down) { down_ = fired_ = false; return false; }
    if (!down_) { down_ = true; since_ = now; }
    if (fired_ || now - since_ < holdMs_) return false;
    return fired_ = true;
  }

 private:
  unsigned long holdMs_, since_ = 0;
  bool down_ = false, fired_ = false;
};

// ---- Layout math ----------------------------------------------------------
// The render tab's geometry, without the canvas: Adafruit GFX's built-in
// font at size 1 is 6px per glyph (5 inked columns + 1 spacing), 8px tall.

constexpr int GLYPH_W = 6;

inline int textWidthPx(size_t chars) { return (int)chars * GLYPH_W; }

// Fits statically in `availWidth`, or has to scroll.
inline bool needsScroll(size_t chars, int availWidth) { return textWidthPx(chars) > availWidth; }

// One scroll tick: move left 1px; once the text has fully left the area
// (x < -width), restart at `restartX` (the right edge of that area).
inline int nextScrollX(int x, size_t chars, int restartX) {
  x--;
  return x < -textWidthPx(chars) ? restartX : x;
}

// Ticks for one full pass: in from the right edge of a regionW-wide row until
// the last glyph has left it.
inline int scrollPassTicks(size_t chars, int regionW) { return regionW + textWidthPx(chars) + 1; }

// Route row: origin flush left (1px margin), destination flush right, and a
// track between them with a 5px marker at `progress` (0..1; negative =
// unknown, marker centered). `fits` is false when the codes leave no room
// for a usable track; the row then falls back to plain "SIN>KUL" text.
struct RouteLayout {
  bool fits;
  int originX, destX;
  int trackStart, trackEnd;  // inclusive
  int markerX;               // left edge of the marker glyph
};

constexpr int ROUTE_MARKER_W = 5;  // the marker glyph's inked columns

inline RouteLayout routeLayout(size_t originChars, size_t destChars, int panelW, float progress) {
  RouteLayout l{};
  l.originX = 1;
  l.destX = panelW - textWidthPx(destChars);       // last inked column lands on panelW-2
  l.trackStart = 1 + textWidthPx(originChars) + 1;  // one blank column past the glyph cell's own spacing
  l.trackEnd = l.destX - 2;
  int trackLen = l.trackEnd - l.trackStart + 1;
  l.fits = originChars > 0 && destChars > 0 && trackLen >= ROUTE_MARKER_W + 4;
  float p = progress >= 0 ? (progress > 1 ? 1.0f : progress) : 0.5f;
  l.markerX = l.trackStart + (int)(p * (trackLen - ROUTE_MARKER_W) + 0.5f);
  return l;
}

enum class TrackPixel { None, Flown, Ahead };

// What to draw at column x of the track: nothing next to the marker (1px
// breathing room each side), solid "flown" before it when progress is known,
// otherwise dotted "ahead" on every other column.
inline TrackPixel routeTrackPixel(const RouteLayout &l, int x, bool hasProgress) {
  if (x < l.trackStart || x > l.trackEnd) return TrackPixel::None;
  if (x >= l.markerX - 1 && x <= l.markerX + ROUTE_MARKER_W) return TrackPixel::None;
  if (hasProgress && x < l.markerX) return TrackPixel::Flown;
  return (x - l.trackStart) % 2 == 0 ? TrackPixel::Ahead : TrackPixel::None;
}

// ---- Panels -------------------------------------------------------------------
// The Waveshare RGB-Matrix-Px family comes in four resolutions; pixel pitch,
// GOB and flexible PCBs don't change anything the firmware sees. The panel
// is picked on the Config tab (applies on reboot); see layoutFor() for what
// goes where on each.

enum class PanelSize : int { P64x64 = 0, P64x32 = 1, P80x40 = 2, P96x48 = 3 };

struct PanelSpec {
  PanelSize size;
  const char *name;  // as stored in NVS and sent by the Config tab
  int w, h;
};

inline const PanelSpec *panelSpecs(size_t *count) {
  static const PanelSpec specs[] = {
      {PanelSize::P64x64, "64x64", 64, 64},  // 2mm / 2.5mm / 3mm, and the 3mm flexible: 1/32 scan
      {PanelSize::P64x32, "64x32", 64, 32},  // 2.5mm / 3mm / 4mm / 5mm: 1/16 scan
      {PanelSize::P80x40, "80x40", 80, 40},  // 4mm: 1/20 scan
      {PanelSize::P96x48, "96x48", 96, 48},  // 2.5mm flexible: 1/24 scan
  };
  *count = sizeof(specs) / sizeof(specs[0]);
  return specs;
}

inline const PanelSpec &panelSpec(PanelSize s) {
  size_t n;
  const PanelSpec *specs = panelSpecs(&n);
  for (size_t i = 0; i < n; i++)
    if (specs[i].size == s) return specs[i];
  return specs[0];
}

inline bool parsePanelSize(const char *name, PanelSize *out) {
  size_t n;
  const PanelSpec *specs = panelSpecs(&n);
  for (size_t i = 0; i < n; i++) {
    if (name && strcmp(name, specs[i].name) == 0) {
      *out = specs[i].size;
      return true;
    }
  }
  return false;
}

// The E address line: needed whenever a panel scans more than 16 row pairs
// (1/20, 1/24, 1/32). 64x32 panels are 1/16 scan and leave it unconnected.
inline bool panelNeedsE(PanelSize s) { return panelSpec(s).h > 32; }

// Column ("shift") driver chips, as named on the Config tab. "auto" uses the
// panel's default: FM6126A on 64x64 (what this project's own panel needs),
// plain shift registers on the rest (Waveshare's own examples).
enum class PanelDriver : int { Auto = 0, ShiftReg = 1, FM6126A = 2 };
inline bool parsePanelDriver(const char *s, PanelDriver *out) {
  if (!s) return false;
  if (strcmp(s, "auto") == 0) { *out = PanelDriver::Auto; return true; }
  if (strcmp(s, "shiftreg") == 0) { *out = PanelDriver::ShiftReg; return true; }
  if (strcmp(s, "fm6126a") == 0) { *out = PanelDriver::FM6126A; return true; }
  return false;
}
inline PanelDriver resolvePanelDriver(PanelDriver d, PanelSize s) {
  if (d != PanelDriver::Auto) return d;
  return s == PanelSize::P64x64 ? PanelDriver::FM6126A : PanelDriver::ShiftReg;
}

// Row-address ("line") decoder: the usual 74HC138-style, or the SM5368 that
// newer (V2) Waveshare panels such as the 96x48 flexible use.
enum class PanelDecoder : int { Standard = 0, SM5368 = 1 };
inline bool parsePanelDecoder(const char *s, PanelDecoder *out) {
  if (!s) return false;
  if (strcmp(s, "standard") == 0) { *out = PanelDecoder::Standard; return true; }
  if (strcmp(s, "sm5368") == 0) { *out = PanelDecoder::SM5368; return true; }
  return false;
}
inline const char *panelDriverName(PanelDriver d) {
  return d == PanelDriver::ShiftReg ? "shiftreg" : d == PanelDriver::FM6126A ? "fm6126a" : "auto";
}
inline const char *panelDecoderName(PanelDecoder d) { return d == PanelDecoder::SM5368 ? "sm5368" : "standard"; }

// ---- Layouts ------------------------------------------------------------------
// Every row is size-1 text (6x8 px). A row scrolls within its region
// [regionX, regionX + regionW) when the text is wider than `avail`, and sits
// still at regionX + staticX otherwise; avail 0 = always scroll (the city row).

struct TextRow {
  bool show = false;
  int y = 0;
  int regionX = 0, regionW = 0;
  int staticX = 0, avail = 0;
};

struct Layout {
  int w = 0, h = 0;
  TextRow airline, flightAlt, make, model, tail, city;
  int routeY = -1;                    // the route row (always the full width)
  int iconSize = 0, iconX = 0, iconY = 0;  // 24 = as sent; 16 = scaled down
  bool modelWithTail = false;         // the model row shows "A359 9V-SHM"; no tail row
  bool airlineInCity = false;         // the airline name leads the city row; no airline row
  int clockTimeY = 0, clockDateY = 0; // idle clock: size-2 time, size-1 date
};

inline TextRow fullRow(int y, int w) {
  TextRow r;
  r.show = true;
  r.y = y;
  r.regionX = 0;
  r.regionW = w;
  r.staticX = 1;     // 1px margin each side
  r.avail = w - 2;
  return r;
}

// Beside the logo: clipped to its own column so a scrolling name never runs
// over the logo.
inline TextRow columnRow(int y, int x, int w) {
  TextRow r;
  r.show = true;
  r.y = y;
  r.regionX = x;
  r.regionW = w - x - 1;
  r.staticX = 0;
  r.avail = r.regionW;
  return r;
}

inline Layout layoutFor(PanelSize s) {
  Layout l;
  const PanelSpec &p = panelSpec(s);
  l.w = p.w;
  l.h = p.h;
  switch (s) {
    case PanelSize::P64x64:
    default:
      // The original layout: five sections, 2px gaps.
      //  y 0 airline | y 10 flight/alt | y 20-43 logo + make/type/reg | y 46 route | y 56 cities
      l.airline = fullRow(0, l.w);
      l.flightAlt = fullRow(10, l.w);
      l.iconSize = 24; l.iconX = 0; l.iconY = 20;
      l.make = columnRow(20, 26, l.w);
      l.model = columnRow(28, 26, l.w);
      l.tail = columnRow(36, 26, l.w);
      l.routeY = 46;
      l.city = fullRow(56, l.w);
      l.clockTimeY = 24; l.clockDateY = 44;
      break;
    case PanelSize::P64x32:
      // Four rows, no gaps:
      //  y 0-15 16px logo + flight/alt, type+reg | y 16 route | y 24 airline, cities, ETA
      l.iconSize = 16; l.iconX = 0; l.iconY = 0;
      l.flightAlt = columnRow(0, 18, l.w);
      l.model = columnRow(8, 18, l.w);
      l.modelWithTail = true;
      l.routeY = 16;
      l.city = fullRow(24, l.w);
      l.airlineInCity = true;
      l.clockTimeY = 3; l.clockDateY = 22;
      break;
    case PanelSize::P80x40:
      // Five rows, no gaps:
      //  y 0-15 16px logo + flight/alt, type+reg | y 16 airline | y 24 route | y 32 cities
      l.iconSize = 16; l.iconX = 0; l.iconY = 0;
      l.flightAlt = columnRow(0, 18, l.w);
      l.model = columnRow(8, 18, l.w);
      l.modelWithTail = true;
      l.airline = fullRow(16, l.w);
      l.routeY = 24;
      l.city = fullRow(32, l.w);
      l.clockTimeY = 6; l.clockDateY = 26;
      break;
    case PanelSize::P96x48:
      // Six rows, no gaps:
      //  y 0 airline | y 8 flight/alt | y 16-31 16px logo + make, type+reg | y 32 route | y 40 cities
      l.airline = fullRow(0, l.w);
      l.flightAlt = fullRow(8, l.w);
      l.iconSize = 16; l.iconX = 0; l.iconY = 16;
      l.make = columnRow(16, 18, l.w);
      l.model = columnRow(24, 18, l.w);
      l.modelWithTail = true;
      l.routeY = 32;
      l.city = fullRow(40, l.w);
      l.clockTimeY = 10; l.clockDateY = 32;
      break;
  }
  l.city.avail = 0;  // the city row always scrolls
  return l;
}

// Radar: on a square panel the scope sits between two text rows; on a wide one
// it fills the height, with the text in a column to its right.
struct RadarLayout {
  int cx = 0, cy = 0, r = 0;
  bool allCompass = false;  // room for N, E, S and W; otherwise N only
  bool column = false;
  int textX = 0, timeY = 0, countY = 0, distanceY = 0;
  TextRow nearest;          // the nearest aircraft's callsign
};

inline RadarLayout radarLayoutFor(int w, int h) {
  RadarLayout l;
  l.column = w > h;
  if (l.column) {
    l.r = h / 2 - 1;
    l.cx = l.cy = l.r;
    l.textX = h + 1;
    int step = (h - 8) / 3;
    l.countY = step;
    l.nearest = columnRow(2 * step, l.textX, w);
    l.distanceY = 3 * step;
  } else {
    l.r = (h - 2 * 8 - 4) / 2;
    l.cx = w / 2 - 1;
    l.cy = h / 2 - 1;
    l.textX = 1;
    l.nearest = fullRow(h - 8, w - 20);  // the distance goes beside it: "100KM" in the 4px font
    l.nearest.avail = l.nearest.regionW - l.nearest.staticX;
  }
  l.allCompass = l.r >= 18;
  return l;
}

// The pixel at `bearingDeg` (0 = north, clockwise), `share` (0..1) of the way out.
inline RadarPoint radarPoint(const RadarLayout &l, float bearingDeg, float share) {
  float a = bearingDeg * 3.14159265f / 180;
  return {l.cx + (int)std::lround(std::sin(a) * share * l.r), l.cy - (int)std::lround(std::cos(a) * share * l.r)};
}

// End of a contact's heading tick: 4px from its middle, so 2 or 3 show past the mark.
inline RadarPoint radarTick(RadarPoint p, float trackDeg) {
  float a = trackDeg * 3.14159265f / 180;
  return {p.x + (int)std::lround(std::sin(a) * 4), p.y - (int)std::lround(std::cos(a) * 4)};
}

// 24x24 -> 16x16 logo (the push only carries the 24px one): each 3x3 block of
// source pixels becomes 2x2, every output pixel a 4-2-2-1 weighted average of
// the source pixels it overlaps (area averaging at 2/3 scale). Native-endian
// RGB565 in and out.
inline void downscaleIcon24to16(const uint16_t *src, uint16_t *dst) {
  auto px = [&](int x, int y) { return src[y * 24 + x]; };
  for (int by = 0; by < 8; by++) {
    for (int bx = 0; bx < 8; bx++) {
      for (int oy = 0; oy < 2; oy++) {
        for (int ox = 0; ox < 2; ox++) {
          // Output pixel (ox, oy) of this block covers source pixels
          // corner (weight 4), two edges (2 each) and the centre (1).
          int cx = bx * 3 + (ox ? 2 : 0), cy = by * 3 + (oy ? 2 : 0);
          int ex = bx * 3 + 1, ey = by * 3 + 1;
          const uint16_t samples[4] = {px(cx, cy), px(ex, cy), px(cx, ey), px(ex, ey)};
          const int weights[4] = {4, 2, 2, 1};
          int r = 0, g = 0, b = 0;
          for (int i = 0; i < 4; i++) {
            r += ((samples[i] >> 11) & 0x1F) * weights[i];
            g += ((samples[i] >> 5) & 0x3F) * weights[i];
            b += (samples[i] & 0x1F) * weights[i];
          }
          r = (r + 4) / 9; g = (g + 4) / 9; b = (b + 4) / 9;
          dst[(by * 2 + oy) * 16 + bx * 2 + ox] = (uint16_t)((r << 11) | (g << 5) | b);
        }
      }
    }
  }
}

// "A" + "B" with a separator, either side may be empty.
inline std::string joinText(const std::string &a, const std::string &b, const char *sep) {
  if (a.empty()) return b;
  if (b.empty()) return a;
  return a + sep + b;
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
  std::string tzRule;  // POSIX rule of the chosen zone, if it has daylight saving; else the offset is used
  std::string tzZone;  // the zone's name, for the Config tab only
  bool nightMode = false;
  int nightBrightness = 10;
  int nightStart = 23;
  int nightEnd = 6;
  std::string ntpServer;
  RareConfig rare;
  // The panel (all apply on reboot).
  PanelSize panel = PanelSize::P64x64;
  PanelDriver panelDriver = PanelDriver::Auto;
  PanelDecoder panelDecoder = PanelDecoder::Standard;
  bool panelSwapRB = false;    // red and blue swapped (some V2 panels)
  bool panelClkPhase = false;  // clock sampling edge; flip if the image is off by a pixel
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
  // A console from before 1.8.0 sends an offset and no rule: a changed offset
  // then replaces the stored zone.
  bool offsetChanged = next.tzOffsetSec != current.tzOffsetSec;
  if (arg("tzRule", &v)) {
    if (!v.empty() && !isPosixTzRule(v.c_str())) err("tzRule", "POSIX rule like STD0DST-1,M3.5.0/1,M10.5.0/2");
    else next.tzRule = v;
  } else if (offsetChanged) {
    next.tzRule = "";
  }
  if (arg("tzZone", &v)) {
    if (!isPlausibleZoneName(v.c_str())) err("tzZone", "a zone name like Europe/London");
    else next.tzZone = v;
  } else if (offsetChanged) {
    next.tzZone = "";
  }
  if (tzOverride && next.tzRule != current.tzRule) r.rebootRequired = true;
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

  boolField("rareEnabled", &next.rare.enabled);
  if (arg("rareTypes", &v)) {
    std::string list;
    if (!normalizeTypeList(v.c_str(), &list)) err("rareTypes", "up to 16 ICAO type codes (2-4 letters/digits), comma-separated");
    else next.rare.types = list;
  }
  boolField("rareFirstType", &next.rare.firstType);
  boolField("rareFirstReg", &next.rare.firstReg);

  if (arg("panel", &v)) {
    if (!parsePanelSize(v.c_str(), &next.panel)) err("panel", "one of 64x64, 64x32, 80x40, 96x48");
  }
  if (arg("panelDriver", &v)) {
    if (!parsePanelDriver(v.c_str(), &next.panelDriver)) err("panelDriver", "auto, shiftreg or fm6126a");
  }
  if (arg("panelDecoder", &v)) {
    if (!parsePanelDecoder(v.c_str(), &next.panelDecoder)) err("panelDecoder", "standard or sm5368");
  }
  boolField("panelSwapRB", &next.panelSwapRB);
  boolField("panelClkPhase", &next.panelClkPhase);
  if (next.panel != current.panel || next.panelDriver != current.panelDriver ||
      next.panelDecoder != current.panelDecoder || next.panelSwapRB != current.panelSwapRB ||
      next.panelClkPhase != current.panelClkPhase)
    r.rebootRequired = true;

  if (!r.errors.empty()) {
    r.updated = current;
    r.rebootRequired = false;
  } else {
    r.updated = next;
  }
  return r;
}

// ---- First-run WiFi setup (setup.ino) ----
//
// WiFi and admin credentials live in NVS, set from the setup hotspot's page
// (or the admin console), so one prebuilt firmware image works for everyone.

// An SSID is 1-32 bytes (802.11); any byte value is allowed.
inline bool isValidSsid(const std::string &s) { return !s.empty() && s.size() <= 32; }

// Empty = open network. WPA2 passphrase: 8-63 printable ASCII, or exactly 64
// hex digits (a raw PSK).
inline bool isValidWifiPassword(const std::string &s) {
  if (s.empty()) return true;
  if (s.size() == 64) {
    for (char c : s)
      if (!isxdigit((unsigned char)c)) return false;
    return true;
  }
  if (s.size() < 8 || s.size() > 63) return false;
  for (char c : s)
    if (c < 0x20 || c > 0x7E) return false;
  return true;
}

// HTTP Basic Auth: the user name can't contain ':'. Both printable ASCII.
inline bool isValidAdminUser(const std::string &s) {
  if (s.empty() || s.size() > 32) return false;
  for (char c : s)
    if (c <= 0x20 || c > 0x7E || c == ':') return false;
  return true;
}

// 8-64 printable ASCII, and never the old compiled-in default.
inline bool isValidAdminPassword(const std::string &s) {
  if (s.size() < 8 || s.size() > 64 || s == "changeme") return false;
  for (char c : s)
    if (c < 0x20 || c > 0x7E) return false;
  return true;
}

// "MFW-1A2B" from the last two bytes of the MAC, so two boards in one room
// get different hotspots. Short enough to fit a 64px-wide panel row.
inline std::string setupApSsid(uint8_t mac4, uint8_t mac5) {
  char buf[24];
  snprintf(buf, sizeof(buf), "MFW-%02X%02X", mac4, mac5);
  return buf;
}

// The hotspot's WPA2 password: 8 characters from an alphabet with no
// look-alikes (no 0/o, 1/l/i), drawn from `next()` (esp_random() on the
// board). Shown on the panel, so only someone who can see it can join.
inline std::string makeApPassword(const std::function<uint32_t()> &next) {
  static const char alphabet[] = "abcdefghjkmnpqrstuvwxyz23456789";
  const size_t n = sizeof(alphabet) - 1;
  std::string out;
  while (out.size() < 8) {
    uint32_t r = next();
    if (r >= UINT32_MAX - (UINT32_MAX % n)) continue;  // no modulo bias
    out += alphabet[r % n];
  }
  return out;
}

// Checks a setup form. `needAdmin`: no admin password is stored yet, so the
// form must set one. Returns field -> message; empty means valid.
inline std::vector<std::pair<std::string, std::string>> validateSetup(const std::string &ssid, const std::string &password,
                                                                      const std::string &adminUser,
                                                                      const std::string &adminPassword, bool needAdmin) {
  std::vector<std::pair<std::string, std::string>> errors;
  if (!isValidSsid(ssid)) errors.push_back({"ssid", "1-32 characters"});
  if (!isValidWifiPassword(password)) errors.push_back({"password", "empty (open network), 8-63 characters, or 64 hex digits"});
  if (needAdmin || !adminPassword.empty()) {
    if (!isValidAdminUser(adminUser)) errors.push_back({"adminUser", "1-32 characters, no spaces or ':'"});
    if (!isValidAdminPassword(adminPassword)) errors.push_back({"adminPassword", "8-64 characters, not 'changeme'"});
  }
  return errors;
}

}  // namespace mfw
