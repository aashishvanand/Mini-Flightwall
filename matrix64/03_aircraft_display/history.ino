// Flight history: one JSON line per aircraft per pass in /history on FATFS,
// GET /api/history (the raw log, for the admin console's History tab) and
// POST /api/history/clear.
//
// One tab of the 03_aircraft_display sketch: the Arduino build joins every
// .ino in this folder after 03_aircraft_display.ino, which holds all includes
// and globals. Pure logic lives in logic.h (host-tested in tests/firmware/).
//
// A push arrives every 30s with the same aircraft, so sightings are
// de-duplicated in memory (mfw::SightingDedupe): an aircraft (id + flight) is
// written once, then again only after HISTORY_DEDUPE_SEC without a write. After
// a reboot the dedupe memory is rebuilt from the log before the first write.
// Writes wait for NTP (no timestamp, no sighting). The log rotates at
// HISTORY_MAX_BYTES to one previous file, so history is capped at ~2x that
// (roughly 3,000 sightings).

#define HISTORY_DIR "/history"
#define HISTORY_FILE HISTORY_DIR "/sightings.jsonl"
#define HISTORY_PREV HISTORY_DIR "/sightings.1.jsonl"
#define HISTORY_MAX_BYTES (256UL * 1024)
#define HISTORY_DEDUPE_SEC (30 * 60)
#define HISTORY_MIN_EPOCH 1700000000L  // before this, NTP hasn't synced yet

#define SEEN_TYPES_FILE HISTORY_DIR "/seen_types.bin"
#define SEEN_REGS_FILE HISTORY_DIR "/seen_regs.bin"

mfw::SightingDedupe historyDedupe(64, HISTORY_DEDUPE_SEC);
bool historySeeded = false;
// Every aircraft type and registration ever logged (rare-aircraft alerts'
// "first time seen"), as 4-byte hashes appended to SEEN_*_FILE. Tracked
// whether or not the alerts are enabled, so turning them on later doesn't
// flag everything as new. Cleared along with the history.
mfw::SeenSet seenTypes, seenRegs;

void loadSeenSet(const char *path, mfw::SeenSet &set) {
  set.clear();
  if (!FFat.exists(path)) return;
  File f = FFat.open(path, FILE_READ);
  if (!f) return;
  uint8_t b[4];
  while (f.read(b, 4) == 4) set.insert((uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24));
  f.close();
}

// True if `value` had never been seen (and records it).
bool markSeen(const char *path, mfw::SeenSet &set, const String &value) {
  if (value.length() == 0) return false;
  uint32_t h = mfw::seenHash(value.c_str());
  if (!set.insert(h)) return false;
  File f = FFat.open(path, FILE_APPEND);
  if (f) {
    uint8_t b[4] = {(uint8_t)h, (uint8_t)(h >> 8), (uint8_t)(h >> 16), (uint8_t)(h >> 24)};
    f.write(b, 4);
    f.close();
  }
  return true;
}

String sightingKey(const PlaylistEntry &e) { return e.id + "|" + e.hFlight; }

// Rebuilds the dedupe memory from the current log's recent lines, once per
// boot, so a reboot doesn't re-record every aircraft that's still overhead.
void seedHistoryDedupe(long long now) {
  historySeeded = true;
  loadSeenSet(SEEN_TYPES_FILE, seenTypes);
  loadSeenSet(SEEN_REGS_FILE, seenRegs);
  if (!FFat.exists(HISTORY_FILE)) return;
  File f = FFat.open(HISTORY_FILE, FILE_READ);
  if (!f) return;
  JsonDocument filter;
  filter["t"] = true;
  filter["id"] = true;
  filter["f"] = true;
  while (f.available()) {
    String line = f.readStringUntil('\n');
    JsonDocument doc;
    if (deserializeJson(doc, line, DeserializationOption::Filter(filter))) continue;
    long long t = doc["t"] | 0LL;
    if (t <= 0 || now - t >= HISTORY_DEDUPE_SEC) continue;
    String key = String(doc["id"] | "") + "|" + String(doc["f"] | "");
    historyDedupe.remember(key.c_str(), t);
  }
  f.close();
}

bool appendSighting(const std::string &line) {
  if (!FFat.exists(HISTORY_DIR)) FFat.mkdir(HISTORY_DIR);
  if (FFat.exists(HISTORY_FILE)) {
    File cur = FFat.open(HISTORY_FILE, FILE_READ);
    size_t size = cur ? cur.size() : 0;
    if (cur) cur.close();
    if (size >= HISTORY_MAX_BYTES) {
      if (FFat.exists(HISTORY_PREV)) FFat.remove(HISTORY_PREV);
      FFat.rename(HISTORY_FILE, HISTORY_PREV);
    }
  }
  File f = FFat.open(HISTORY_FILE, FILE_APPEND);
  if (!f) return false;
  f.print(line.c_str());
  f.print('\n');
  f.close();
  return true;
}

// Called after every accepted push: logs each listed aircraft not already
// logged this pass.
void recordSightings() {
  if (!fatMounted) return;
  long long now = (long long)time(nullptr);
  if (now < HISTORY_MIN_EPOCH) return;
  if (!historySeeded) seedHistoryDedupe(now);
  for (int i = 0; i < playlistCount; i++) {
    PlaylistEntry &e = playlist[i];
    // No route or type (yet): logging it now would use up this pass, and the
    // details would be missing for good if a later push brings them.
    if (e.iata.isEmpty() && e.hType.isEmpty() && e.make.isEmpty()) continue;
    if (!historyDedupe.shouldRecord(sightingKey(e).c_str(), now)) continue;
    if (!FFat.exists(HISTORY_DIR)) FFat.mkdir(HISTORY_DIR);
    e.newType = markSeen(SEEN_TYPES_FILE, seenTypes, e.hType);
    e.newReg = markSeen(SEEN_REGS_FILE, seenRegs, e.hReg);
    mfw::Sighting s;
    s.t = now;
    s.id = e.id.c_str();
    s.flight = e.hFlight.c_str();
    s.airline = e.hAirline.c_str();
    s.origin = e.hOrigin.c_str();
    s.dest = e.hDest.c_str();
    s.type = e.hType.c_str();
    s.reg = e.hReg.c_str();
    s.newType = e.newType;
    s.newReg = e.newReg;
    if (!appendSighting(mfw::sightingJsonLine(s))) {
      consoleLog.println("History: append failed");
      return;
    }
  }
}

// GET /api/history -- the previous log then the current one, oldest first,
// one JSON object per line (application/x-ndjson). Read-only and no more
// revealing than /api/status's "now showing", so not behind auth.
void handleHistory() {
  addSecurityHeaders();
  if (!fatMounted) {
    server.send(503, "application/json", "{\"error\":\"filesystem not mounted\"}");
    return;
  }
  const char *paths[2] = {HISTORY_PREV, HISTORY_FILE};
  File files[2];
  size_t total = 0;
  for (int i = 0; i < 2; i++) {
    if (FFat.exists(paths[i])) files[i] = FFat.open(paths[i], FILE_READ);
    if (files[i]) total += files[i].size();
  }
  server.setContentLength(total);
  server.send(200, "application/x-ndjson", "");
  uint8_t buf[1024];
  for (int i = 0; i < 2; i++) {
    if (!files[i]) continue;
    size_t n;
    while ((n = files[i].read(buf, sizeof(buf))) > 0) server.sendContent((const char *)buf, n);
    files[i].close();
  }
}

// POST /api/history/clear -- deletes the log and the seen type/registration
// sets (admin auth).
void handleHistoryClear() {
  addSecurityHeaders();
  if (!requireAuth()) return;
  if (fatMounted) {
    if (FFat.exists(HISTORY_PREV)) FFat.remove(HISTORY_PREV);
    if (FFat.exists(HISTORY_FILE)) FFat.remove(HISTORY_FILE);
    if (FFat.exists(SEEN_TYPES_FILE)) FFat.remove(SEEN_TYPES_FILE);
    if (FFat.exists(SEEN_REGS_FILE)) FFat.remove(SEEN_REGS_FILE);
  }
  historyDedupe.clear();
  seenTypes.clear();
  seenRegs.clear();
  consoleLog.println("History: cleared");
  server.send(200, "application/json", "{\"ok\":true}");
}
