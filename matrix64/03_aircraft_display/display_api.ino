// /api/display and /api/clear (payload parsing, field caps, icon decode) and the BMP screenshot.
//
// One tab of the 03_aircraft_display sketch: the Arduino build joins every
// .ino in this folder after 03_aircraft_display.ino, which holds all includes
// and globals. Pure logic lives in logic.h (host-tested in tests/firmware/).

void resetAllScrollPositions() {
  // Each row re-enters from just off the right edge of its own region (the
  // column beside the logo is narrower than the panel).
  scrollXAirline = layout.airline.regionW;
  scrollXFlightAlt = layout.flightAlt.regionW;
  scrollXMake = layout.make.regionW;
  scrollXModelShort = layout.model.regionW;
  scrollXTail = layout.tail.regionW;
  scrollXIata = panelW;
  scrollXCity = layout.city.regionW;
  cityPassDone = false;
}

// Decodes a push's iconData (24x24 little-endian RGB565, base64) into `dst`
// (ICON_BYTES). mbedtls refuses to write past ICON_BYTES (anything that
// decodes larger is MBEDTLS_ERR_BASE64_BUFFER_TOO_SMALL), and the result only
// counts for an exact ICON_BYTES decode -- so truncated, oversized or garbage
// data blanks the icon slot instead of showing part of one.
bool decodeIcon(const char *b64, uint16_t *dst) {
  if (!b64 || !*b64) return false;
  size_t outLen = 0;
  int rc = mbedtls_base64_decode((unsigned char *)dst, ICON_BYTES, &outLen,
                                 (const unsigned char *)b64, strlen(b64));
  if (rc == 0 && outLen == ICON_BYTES) return true;
  consoleLog.printf("Push: bad iconData (mbedtls rc %d, %u bytes, expected %d) -- icon area will be blank\n",
                    rc, (unsigned)outLen, ICON_BYTES);
  return false;
}

// A payload string as display text: UTF-8 converted to the font's CP437
// glyphs (accented airport/airline names render as themselves, one 6px cell
// each, so the scroll width math stays right) and capped at maxChars.
String displayText(JsonVariantConst v, size_t maxChars) {
  const char *s = v.as<const char *>();
  return String(mfw::utf8ToCp437(s ? s : "", maxChars).c_str());
}

// Sets a line's text. A push only restarts a line's scroll when the line was
// empty before -- the 30s re-push carries the same aircraft with a new
// altitude/progress, and resetting every line then made long text restart
// mid-scroll every poll.
void setLine(String &line, const String &value, int &scrollX, int scrollStart) {
  if (line == value) return;
  if (line.length() == 0) scrollX = scrollStart;
  line = value;
}

// One aircraft object (a bare push, or one element of "aircraft") into
// display-ready lines. False if there's nothing worth a slot.
bool parseEntry(JsonObjectConst o, PlaylistEntry &e) {
  String flight = displayText(o["flight"], MAX_FLIGHT);
  e.hasIcon = decodeIcon(o["iconData"].as<const char *>(), e.icon);
  String originCode = displayText(o["originCode"], MAX_CODE);
  String destCode = displayText(o["destCode"], MAX_CODE);
  String originCity = displayText(o["originCity"], MAX_CITY);
  String destCity = displayText(o["destCity"], MAX_CITY);
  long altitudeFt = o["altitudeFt"].is<float>() ? constrain(o["altitudeFt"].as<long>(), 0L, 99999L) : -1;
  long speedKt = o["speedKt"].is<float>() ? constrain(o["speedKt"].as<long>(), 0L, 9999L) : -1;
  // A real vertical rate can legitimately be 0 (level flight), so unlike
  // altitudeFt/speedKt above this can't use a "-1 means missing" sentinel --
  // check the JSON type directly instead.
  bool hasVerticalRate = o["verticalRateFpm"].is<long>();
  long verticalRateFpm = hasVerticalRate ? (long)o["verticalRateFpm"] : 0;

  // Emergency squawk (7500/7600/7700; n8n sends no other codes): the code
  // leads the flight row, which drawAircraft() also draws red.
  const char *squawk = o["squawk"].as<const char *>();
  e.emergency = mfw::isEmergencySquawk(squawk);

  String flightAlt = flight;
  if (e.emergency) flightAlt = flightAlt.length() ? String(squawk) + " " + flightAlt : String(squawk);
  if (altitudeFt >= 0) {
    if (flightAlt.length()) flightAlt += "   ";
    flightAlt += String(altitudeFt) + "ft";
    // Climb/descend indicator: a filled triangle glyph (drawn green/amber
    // by printColored()), omitted within a +-200ft/min band of level
    // (cruise-noise threshold, not literally 0 -- a level cruise still
    // jitters a little).
    if (hasVerticalRate) {
      if (verticalRateFpm > 200) flightAlt += GLYPH_CLIMB;
      else if (verticalRateFpm < -200) flightAlt += GLYPH_DESCEND;
    }
  }
  if (speedKt >= 0) {
    if (flightAlt.length()) flightAlt += " ";
    flightAlt += String(speedKt) + "kt";
  }

  bool haveRoute = originCode.length() && destCode.length();
  String city = (originCity.length() && destCity.length())
                    ? String(mfw::shortAirportName(originCity.c_str()).c_str()) + " -> " +
                          mfw::shortAirportName(destCity.c_str()).c_str()
                    : "";
  // ETA leads the city row (it always scrolls, so this costs no layout, and
  // first means it's read even if the panel moves on before the end):
  // "lands ~1h 23m   Singapore Changi -> Soekarno-Hatta".
  long etaMin = o["etaMin"].is<long>() ? constrain(o["etaMin"].as<long>(), 0L, 1440L) : -1;
  e.eta = etaMin >= 0 ? String("lands ") + mfw::formatEta(etaMin).c_str() : String("");
  String airline = displayText(o["airline"], MAX_AIRLINE);
  if (airline.length() == 0 && flightAlt.length() == 0 && city.length() == 0 && e.eta.length() == 0) {
    flightAlt = flight; // fallback if the payload was nearly empty
  }

  e.id = displayText(o["id"], MAX_ID);
  if (e.id.length() == 0) e.id = flight;
  e.airline = airline;
  e.flightAlt = flightAlt;
  e.make = displayText(o["make"], MAX_MAKE);
  e.modelShort = displayText(o["modelShort"], MAX_MODEL);
  e.tail = displayText(o["tail"], MAX_TAIL);
  e.iata = haveRoute ? (originCode + ">" + destCode) : "";
  e.city = city;
  e.origin = haveRoute ? originCode : "";
  e.dest = haveRoute ? destCode : "";
  e.progress = o["progress"].is<float>() ? constrain(o["progress"].as<float>(), 0.0f, 1.0f) : -1;
  e.overhead = o["overhead"].is<bool>() && o["overhead"].as<bool>();
  e.overheadCued = false;
  e.newType = false;
  e.newReg = false;
  auto raw = [&](const char *key, size_t maxBytes) {
    return String(mfw::utf8Truncate(o[key].as<const char *>(), maxBytes).c_str());
  };
  e.hFlight = raw("flight", 16);
  e.hAirline = raw("airline", 64);
  e.hOrigin = haveRoute ? raw("originCode", 8) : "";
  e.hDest = haveRoute ? raw("destCode", 8) : "";
  e.hType = raw("modelShort", 12);
  e.hReg = raw("tail", 12);
  return e.airline.length() || e.flightAlt.length() || e.city.length() || e.eta.length() || e.make.length() ||
         e.modelShort.length() || e.tail.length() || e.iata.length();
}

// Puts playlist[i] on screen. sameAircraft (the 30s re-push of what's already
// showing) keeps every line's scroll position; a different aircraft starts
// every line fresh.
void showEntry(int i, bool sameAircraft) {
  if (i < 0 || i >= playlistCount) return;
  PlaylistEntry &e = playlist[i];
  // Smaller panels fold rows together (see mfw::layoutFor()).
  String model = layout.modelWithTail ? String(mfw::joinText(e.modelShort.c_str(), e.tail.c_str(), " ").c_str())
                                      : e.modelShort;
  String city = layout.airlineInCity ? String(mfw::joinText(e.airline.c_str(), e.city.c_str(), "   ").c_str())
                                     : e.city;
  city = mfw::joinText(e.eta.c_str(), city.c_str(), "   ").c_str();
  if (!sameAircraft) {
    resetAllScrollPositions();
    lineAirline = e.airline;
    lineFlightAlt = e.flightAlt;
    lineMake = e.make;
    lineModelShort = model;
    lineTail = e.tail;
    lineIata = e.iata;
    lineCity = city;
  } else {
    setLine(lineAirline, e.airline, scrollXAirline, layout.airline.regionW);
    setLine(lineFlightAlt, e.flightAlt, scrollXFlightAlt, layout.flightAlt.regionW);
    setLine(lineMake, e.make, scrollXMake, layout.make.regionW);
    setLine(lineModelShort, model, scrollXModelShort, layout.model.regionW);
    setLine(lineTail, e.tail, scrollXTail, layout.tail.regionW);
    setLine(lineIata, e.iata, scrollXIata, panelW);
    setLine(lineCity, city, scrollXCity, layout.city.regionW);
  }
  flightEmergency = e.emergency;
  routeOrigin = e.origin;
  routeDest = e.dest;
  routeProgress = e.progress;
  hasIcon = e.hasIcon;
  if (hasIcon) {
    if (layout.iconSize == 16) mfw::downscaleIcon24to16(e.icon, iconBuf);
    else memcpy(iconBuf, e.icon, ICON_BYTES);
  }
  if (e.overhead && !e.overheadCued) {
    e.overheadCued = true;
    overheadCueActive = true;
    overheadCueStartMs = millis();
  }
  playlistIndex = i;
  playlistTurns.shown(e.id.c_str());
}

// Rare-aircraft highlight for an entry, per the Config tab (cfgRare).
bool entryRare(const PlaylistEntry &e) {
  return mfw::isRare(cfgRare, e.hType.c_str(), e.newType, e.newReg);
}

// Called from loop() before each redraw: next entry once the slot is used up
// (a rare aircraft's slot is twice as long) and the city row has been read.
void advancePlaylistIfDue() {
  unsigned long slot = mfw::playlistSlotMs(PLAYLIST_SLOT_MS, playlistIndex >= 0 && entryRare(playlist[playlistIndex]));
  if (!mfw::playlistShouldAdvance(millis() - playlistShownAt, slot, playlistCount, playlistHold, cityPassDone)) return;
  std::vector<std::string> ids;
  for (int i = 0; i < playlistCount; i++) ids.push_back(playlist[i].id.c_str());
  showEntry(playlistTurns.next(ids, playlistIndex), false);
  playlistShownAt = millis();
}

void handleDisplay() {
  addSecurityHeaders();
  if (server.method() != HTTP_POST) {
    server.send(405, "application/json", "{\"error\":\"use POST\"}");
    return;
  }
  if (server.clientContentLength() > MAX_DISPLAY_BODY || server.arg("plain").length() > MAX_DISPLAY_BODY) {
    server.send(413, "application/json", "{\"error\":\"payload too large\"}");
    return;
  }
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, server.arg("plain"));
  if (err || !doc.is<JsonObject>()) {
    server.send(400, "application/json", "{\"error\":\"bad json\"}");
    return;
  }

  // {"aircraft": [ {...}, ... ]} or, as before 1.5.0, one bare aircraft object.
  int staged = 0;
  JsonArrayConst list = doc["aircraft"].as<JsonArrayConst>();
  if (!list.isNull()) {
    for (JsonVariantConst v : list) {
      if (staged >= MAX_PLAYLIST) break;
      if (v.is<JsonObjectConst>() && parseEntry(v.as<JsonObjectConst>(), stagedPlaylist[staged])) staged++;
    }
  } else if (parseEntry(doc.as<JsonObjectConst>(), stagedPlaylist[0])) {
    staged = 1;
  }

  lastDisplayPush = millis(); // see STALE_TIMEOUT_MS in loop()
  pushStale = false;
  readyShownAt = 0;           // the push replaces the boot-time address
  if (staged == 0) {
    // Nothing showable (an empty list, or entries with no content): same as
    // a clear, so the panel doesn't keep an aircraft that has left.
    clearAircraftState();
    server.send(200, "application/json", "{\"ok\":true,\"entries\":0}");
    return;
  }

  String showingId = playlistIndex >= 0 ? playlist[playlistIndex].id : "";
  std::vector<std::string> ids;
  std::vector<bool> emergency;
  for (int i = 0; i < staged; i++) {
    PlaylistEntry &n = stagedPlaylist[i];
    ids.push_back(n.id.c_str());
    emergency.push_back(n.emergency);
    // Carry this pass's blink over from the old list, so the re-push doesn't re-blink.
    for (int j = 0; j < playlistCount; j++) {
      if (playlist[j].id == n.id) {
        n.overheadCued = mfw::carryOverheadCued(true, playlist[j].overhead, playlist[j].overheadCued, n.overhead);
        n.newType = playlist[j].newType;  // "first ever" holds for the whole pass
        n.newReg = playlist[j].newReg;
        break;
      }
    }
  }
  int next = mfw::playlistIndexAfterPush(ids, emergency, showingId.c_str(), playlistTurns);
  bool sameAircraft = showingId.length() && ids[next] == showingId.c_str();

  for (int i = 0; i < staged; i++) playlist[i] = stagedPlaylist[i];
  playlistCount = staged;
  playlistHold = mfw::playlistHolding(emergency);
  showEntry(next, sameAircraft);
  if (!sameAircraft) playlistShownAt = millis();
  recordSightings();

  char reply[40];
  snprintf(reply, sizeof(reply), "{\"ok\":true,\"entries\":%d}", staged);
  server.send(200, "application/json", reply);
}

// Resets aircraft-display state back to "nothing to show" (falls back to
// the clock). Shared by handleClear() (explicit POST /api/clear) and the
// staleness check in loop() (no push received in STALE_TIMEOUT_MS) -- same
// end state, two different triggers.
void clearAircraftState() {
  hasIcon = false;
  routeOrigin = "";
  routeDest = "";
  routeProgress = -1;
  lineAirline = "";
  lineFlightAlt = "";
  flightEmergency = false;
  overheadCueActive = false;
  playlistCount = 0;
  playlistIndex = -1;
  playlistHold = false;
  lineMake = "";
  lineModelShort = "";
  lineTail = "";
  lineIata = "";
  lineCity = "";
}

void handleClear() {
  addSecurityHeaders();
  // A clear is proof n8n is alive and reachable, same as a real /api/display
  // push -- the field's actual meaning is "last contact with the workflow,"
  // not "last aircraft shown." Without this, a routine quiet period (no
  // aircraft in range -> n8n calls /api/clear, not /api/display) would
  // falsely trip the staleness check in loop() after STALE_TIMEOUT_MS even
  // though the pipeline is working exactly as intended, and then
  // handleStatus() would misreport "none yet this boot" on a healthy board.
  lastDisplayPush = millis();
  pushStale = false;
  readyShownAt = 0;
  clearAircraftState();
  setRadar(server.arg("plain"));
  if (!radarUsable()) {  // the radar redraws at once; blanking it every poll would flicker
    canvas->fillScreen(0);
    showCanvas();
  }
  server.send(200, "application/json", "{\"ok\":true}");
}

// Encodes a w x h RGB565 buffer as a 24bpp BMP (caller free()s the result).
// Returns nullptr on a malloc failure or a row width that isn't a multiple
// of 4 bytes (BMP's row-padding requirement; the 64px canvas already is, so
// this never actually trips, but it's checked rather than assumed).
uint8_t *encodeBmp(const uint16_t *pixels, int w, int h, size_t *outSize) {
  const int rowBytes = w * 3; // 24bpp
  if (rowBytes % 4 != 0) return nullptr;
  const int pixelDataSize = rowBytes * h;
  const int fileSize = 54 + pixelDataSize;

  uint8_t *bmp = (uint8_t *)malloc(fileSize);
  if (!bmp) return nullptr;

  auto putLE16 = [](uint8_t *p, uint16_t v) { p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF; };
  auto putLE32 = [](uint8_t *p, uint32_t v) {
    p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF; p[2] = (v >> 16) & 0xFF; p[3] = (v >> 24) & 0xFF;
  };

  memset(bmp, 0, 54);
  bmp[0] = 'B'; bmp[1] = 'M';
  putLE32(bmp + 2, fileSize);
  putLE32(bmp + 10, 54); // pixel data offset
  putLE32(bmp + 14, 40); // DIB header size
  putLE32(bmp + 18, w);
  putLE32(bmp + 22, h); // positive height = bottom-up row order
  putLE16(bmp + 26, 1); // planes
  putLE16(bmp + 28, 24); // bits per pixel
  putLE32(bmp + 34, pixelDataSize);

  uint8_t *px = bmp + 54;
  for (int y = h - 1; y >= 0; y--) { // BMP rows are stored bottom-up
    for (int x = 0; x < w; x++) {
      uint16_t c = pixels[y * w + x];
      uint8_t r = ((c >> 11) & 0x1F) * 255 / 31;
      uint8_t g = ((c >> 5) & 0x3F) * 255 / 63;
      uint8_t b = (c & 0x1F) * 255 / 31;
      *px++ = b; *px++ = g; *px++ = r; // BMP is BGR
    }
  }

  *outSize = fileSize;
  return bmp;
}

void sendBmp(const uint16_t *pixels, int w, int h) {
  size_t fileSize;
  uint8_t *bmp = encodeBmp(pixels, w, h, &fileSize);
  if (!bmp) {
    server.send(500, "text/plain", "out of memory");
    return;
  }
  server.sendHeader("Content-Type", "image/bmp");
  server.setContentLength(fileSize);
  server.send(200);
  server.sendContent((const char *)bmp, fileSize);
  free(bmp);
}

// Serves the exact same frame currently drawn into `canvas` as a BMP --
// open http://<board-ip>/debug/screenshot.bmp in a browser to see exactly
// what's on the panel, no photographing needed.
void handleScreenshot() {
  addSecurityHeaders();
  sendBmp(canvas->getBuffer(), panelW, panelH);
}
