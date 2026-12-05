// /api/display and /api/clear (payload parsing, field caps, icon decode) and the BMP screenshot.
//
// One tab of the 03_aircraft_display sketch: the Arduino build joins every
// .ino in this folder after 03_aircraft_display.ino, which holds all includes
// and globals. Pure logic lives in logic.h (host-tested in tests/firmware/).

void resetAllScrollPositions() {
  scrollXAirline = PANEL_RES_X;
  scrollXFlightAlt = PANEL_RES_X;
  // These two scroll within the narrower rightColCanvas, not the full
  // panel, so they should re-enter from just off ITS right edge.
  scrollXMake = RIGHT_COL_AVAIL;
  scrollXModelShort = RIGHT_COL_AVAIL;
  scrollXTail = RIGHT_COL_AVAIL;
  scrollXIata = PANEL_RES_X;
  scrollXCity = PANEL_RES_X;
}

// Decodes the push's iconData (24x24 little-endian RGB565, base64) straight
// into iconBuf. mbedtls refuses to write past ICON_BYTES (anything that
// decodes larger is MBEDTLS_ERR_BASE64_BUFFER_TOO_SMALL), and hasIcon is
// only set for an exact ICON_BYTES result -- so truncated, oversized or
// garbage data blanks the icon slot instead of showing part of one.
void loadIcon(const char *b64) {
  hasIcon = false;
  if (!b64 || !*b64) return;
  size_t outLen = 0;
  int rc = mbedtls_base64_decode((unsigned char *)iconBuf, ICON_BYTES, &outLen,
                                 (const unsigned char *)b64, strlen(b64));
  if (rc == 0 && outLen == ICON_BYTES) {
    hasIcon = true;
  } else {
    consoleLog.printf("Push: bad iconData (mbedtls rc %d, %u bytes, expected %d) -- icon area will be blank\n",
                      rc, (unsigned)outLen, ICON_BYTES);
  }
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

  String flight = displayText(doc["flight"], MAX_FLIGHT);
  loadIcon(doc["iconData"].as<const char *>());
  String originCode = displayText(doc["originCode"], MAX_CODE);
  String destCode = displayText(doc["destCode"], MAX_CODE);
  String originCity = displayText(doc["originCity"], MAX_CITY);
  String destCity = displayText(doc["destCity"], MAX_CITY);
  long altitudeFt = doc["altitudeFt"].is<float>() ? constrain(doc["altitudeFt"].as<long>(), 0L, 99999L) : -1;
  long speedKt = doc["speedKt"].is<float>() ? constrain(doc["speedKt"].as<long>(), 0L, 9999L) : -1;
  // A real vertical rate can legitimately be 0 (level flight), so unlike
  // altitudeFt/speedKt above this can't use a "-1 means missing" sentinel --
  // check the JSON type directly instead.
  bool hasVerticalRate = doc["verticalRateFpm"].is<long>();
  long verticalRateFpm = hasVerticalRate ? (long)doc["verticalRateFpm"] : 0;

  String flightAlt = flight;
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
  String city = (originCity.length() && destCity.length()) ? (originCity + " -> " + destCity) : "";
  String airline = displayText(doc["airline"], MAX_AIRLINE);
  if (airline.length() == 0 && flightAlt.length() == 0 && city.length() == 0) {
    flightAlt = flight; // fallback if the payload was nearly empty
  }

  setLine(lineAirline, airline, scrollXAirline, PANEL_RES_X);
  setLine(lineFlightAlt, flightAlt, scrollXFlightAlt, PANEL_RES_X);
  setLine(lineMake, displayText(doc["make"], MAX_MAKE), scrollXMake, RIGHT_COL_AVAIL);
  setLine(lineModelShort, displayText(doc["modelShort"], MAX_MODEL), scrollXModelShort, RIGHT_COL_AVAIL);
  setLine(lineTail, displayText(doc["tail"], MAX_TAIL), scrollXTail, RIGHT_COL_AVAIL);
  setLine(lineIata, haveRoute ? (originCode + ">" + destCode) : "", scrollXIata, PANEL_RES_X);
  setLine(lineCity, city, scrollXCity, PANEL_RES_X);
  routeOrigin = haveRoute ? originCode : "";
  routeDest = haveRoute ? destCode : "";
  routeProgress = doc["progress"].is<float>() ? constrain(doc["progress"].as<float>(), 0.0f, 1.0f) : -1;

  lastDisplayPush = millis(); // see STALE_TIMEOUT_MS in loop()
  server.send(200, "application/json", "{\"ok\":true}");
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
  clearAircraftState();
  canvas.fillScreen(0);
  dma_display->flipDMABuffer();
  delay(1000 / dma_display->calculated_refresh_rate);
  dma_display->drawRGBBitmap(0, 0, canvas.getBuffer(), PANEL_RES_X, PANEL_RES_Y);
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
  sendBmp(canvas.getBuffer(), PANEL_RES_X, PANEL_RES_Y);
}
