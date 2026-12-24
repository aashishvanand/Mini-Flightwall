// Drawing: scrolling text, the aircraft and route layouts, night-mode brightness and the clock.
//
// One tab of the 03_aircraft_display sketch: the Arduino build joins every
// .ino in this folder after 03_aircraft_display.ino, which holds all includes
// and globals. Pure logic lives in logic.h (host-tested in tests/firmware/).

// target->print(), except the climb/descend glyphs are drawn in their accent
// colors; everything else in baseColor.
void printColored(GFXcanvas16 *target, const String &text, uint16_t baseColor) {
  for (size_t i = 0; i < text.length(); i++) {
    char c = text[i];
    target->setTextColor(c == GLYPH_CLIMB ? COLOR_CLIMB : c == GLYPH_DESCEND ? COLOR_DESCEND : baseColor);
    target->print(c);
  }
  target->setTextColor(textColor);
}

// Puts the canvas on the panel. Flips to the back buffer, then waits one frame
// period for the swap to actually take visual effect before blitting the
// freshly-drawn canvas -- flipDMABuffer() queues the swap for the next DMA scan
// pass rather than applying it synchronously, so drawing immediately after it
// would race the still-in-flight previous frame.
void showCanvas() {
  dma_display->flipDMABuffer();
  delay(1000 / dma_display->calculated_refresh_rate);
  dma_display->drawRGBBitmap(0, 0, canvas->getBuffer(), panelW, panelH);
}

// What the board is doing during setup(), where nothing else draws. Shown on
// both buffers, as no loop() follows to flip to it.
void drawBootScreen(const char *step, const String &detail) {
  canvas->fillScreen(0);
  canvas->setTextWrap(false);
  canvas->setTextSize(1);
  auto centered = [](const String &text, int y, uint16_t color) {
    String t = text.substring(0, panelW / mfw::GLYPH_W);
    canvas->setTextColor(color);
    canvas->setCursor((panelW - (int)t.length() * mfw::GLYPH_W) / 2, y);
    canvas->print(t);
  };
  centered(step, panelH / 2 - 9, textColor);
  centered(detail, panelH / 2 + 1, RGB565(0xA0, 0xA0, 0xA0));
  showCanvas();
  showCanvas();
}

// One text row of the layout: drawn into rowCanvas, then copied into the
// row's region of the frame -- clipped there, so a scrolling name never runs
// over the logo or past its column. Still at row.staticX when it fits in
// row.avail; otherwise scrolls right-to-left through the region using scrollX.
void drawRow(const String &text, const mfw::TextRow &row, int &scrollX, uint16_t baseColor) {
  if (!row.show || text.length() == 0) return;
  rowCanvas->fillScreen(0);
  rowCanvas->setTextSize(1);
  rowCanvas->setTextWrap(false);
  if (row.avail > 0 && !mfw::needsScroll(text.length(), row.avail)) {
    rowCanvas->setCursor(row.staticX, 0);
  } else {
    rowCanvas->setCursor(scrollX, 0);
    scrollX = mfw::nextScrollX(scrollX, text.length(), row.regionW);
  }
  printColored(rowCanvas, text, baseColor);
  const uint16_t *src = rowCanvas->getBuffer();
  for (int y = 0; y < 8; y++)
    for (int x = 0; x < row.regionW; x++) canvas->writePixel(row.regionX + x, row.y + y, src[y * panelW + x]);
}

// Route row: origin code flush left (1px margin), destination flush right,
// and between them a track with a marker at routeProgress -- solid over the
// part already flown, dotted over what's left. With no progress (FR24-only
// route, no coordinates) the marker sits centered and the track is all
// dotted. Codes that leave no room for a usable track (would need two
// 5+-letter codes) fall back to plain "SIN>KUL" text.
void drawRoute() {
  if (layout.routeY < 0 || routeOrigin.length() == 0 || routeDest.length() == 0) return;
  int y = layout.routeY;
  mfw::RouteLayout l = mfw::routeLayout(routeOrigin.length(), routeDest.length(), panelW, routeProgress);
  if (!l.fits) {
    drawRow(lineIata, mfw::fullRow(y, panelW), scrollXIata, textColor);
    return;
  }

  canvas->setCursor(l.originX, y);
  canvas->print(routeOrigin);
  canvas->setCursor(l.destX, y);
  canvas->print(routeDest);

  int trackY = y + 3; // the marker glyph's middle row
  for (int x = l.trackStart; x <= l.trackEnd; x++) {
    mfw::TrackPixel px = mfw::routeTrackPixel(l, x, routeProgress >= 0);
    if (px == mfw::TrackPixel::Flown) canvas->drawPixel(x, trackY, COLOR_TRACK_FLOWN);
    else if (px == mfw::TrackPixel::Ahead) canvas->drawPixel(x, trackY, COLOR_TRACK_AHEAD);
  }
  canvas->setTextColor(COLOR_ROUTE_MARKER);
  canvas->setCursor(l.markerX, y);
  canvas->print(GLYPH_ROUTE_MARKER);
  canvas->setTextColor(textColor);
}

void drawAircraft() {
  canvas->fillScreen(0);
  canvas->setTextSize(1);
  canvas->setTextWrap(false);
  canvas->setTextColor(textColor);

  drawRow(lineAirline, layout.airline, scrollXAirline, textColor);
  drawRow(lineFlightAlt, layout.flightAlt, scrollXFlightAlt, flightEmergency ? COLOR_EMERGENCY : textColor);

  if (hasIcon && layout.iconSize > 0) {
    canvas->drawRGBBitmap(layout.iconX, layout.iconY, iconBuf, layout.iconSize, layout.iconSize);
  }
  drawRow(lineMake, layout.make, scrollXMake, textColor);
  drawRow(lineModelShort, layout.model, scrollXModelShort, textColor);
  drawRow(lineTail, layout.tail, scrollXTail, textColor);

  drawRoute();

  // City names always scroll (layout.city.avail is 0) -- full airport names
  // routinely exceed the panel width even alone.
  int cityX = scrollXCity;
  drawRow(lineCity, layout.city, scrollXCity, textColor);
  if (lineCity.length() == 0 || scrollXCity > cityX) cityPassDone = true;  // jumped back to the right edge

  // Rare aircraft: a steady gold border (not during an emergency squawk).
  if (playlistIndex >= 0 && mfw::showRareBorder(entryRare(playlist[playlistIndex]), flightEmergency)) {
    canvas->drawRect(0, 0, panelW, panelH, COLOR_RARE);
  }

  // "Overhead now" border blink, drawn last so it sits on top of the text
  // edges for its ~1.5s.
  if (overheadCueActive) {
    unsigned long elapsed = millis() - overheadCueStartMs;
    if (mfw::overheadBorderOn(elapsed)) canvas->drawRect(0, 0, panelW, panelH, COLOR_OVERHEAD);
    else if (elapsed >= 2 * mfw::OVERHEAD_BLINK_MS * mfw::OVERHEAD_BLINKS) overheadCueActive = false;
  }
}

void applyBrightnessForTime() {
  if (!cfgNightModeEnabled) {
    if (lastAppliedBrightness != cfgBrightness) {
      dma_display->setBrightness8(cfgBrightness);
      lastAppliedBrightness = cfgBrightness;
    }
    return;
  }

  struct tm timeinfo;
  if (!getLocalTime(&timeinfo, 10)) return; // NTP not synced yet -- leave brightness as-is rather than guess

  // start > end spans midnight (23 -> 6); start == end is never night.
  bool isNight = mfw::isNightHour(timeinfo.tm_hour, cfgNightStartHour, cfgNightEndHour);

  uint8_t target = isNight ? cfgNightBrightness : cfgBrightness;
  if (lastAppliedBrightness != target) {
    dma_display->setBrightness8(target);
    lastAppliedBrightness = target;
  }
}

// Top-right corner of the clock: amber dots when nothing has arrived from the
// workflow for 5 minutes, a red x when WiFi is down. Three rows high, which is
// free above the time on every layout.
void drawClockMarker() {
  switch (mfw::clockMarker(WiFi.status() == WL_CONNECTED, millis() - lastDisplayPush)) {
    case mfw::ClockMarker::NoData:
      for (int i = 0; i < 3; i++) canvas->drawPixel(panelW - 2 - 2 * i, 1, COLOR_DESCEND);
      break;
    case mfw::ClockMarker::NoWifi:
      for (int i = 0; i < 3; i++) {
        canvas->drawPixel(panelW - 4 + i, i, COLOR_EMERGENCY);
        canvas->drawPixel(panelW - 2 - i, i, COLOR_EMERGENCY);
      }
      break;
    case mfw::ClockMarker::None:
      break;
  }
}

// Idle screen shown whenever there's no aircraft payload loaded (i.e. after
// /api/clear, or before the first /api/display). NTP sync runs in the
// background from setupNTP(); until getLocalTime() first succeeds, this
// just shows "SYNCING..." instead of a wrong/zeroed time.
void drawClock() {
  canvas->fillScreen(0);
  canvas->setTextWrap(false);
  canvas->setTextColor(textColor);
  drawClockMarker();

  struct tm timeinfo;
  if (!getLocalTime(&timeinfo, 100)) {
    canvas->setTextSize(1);
    canvas->setCursor((panelW - 10 * 6) / 2, panelH / 2 - 4);
    canvas->print("SYNCING...");
    return;
  }

  char timeBuf[6];
  snprintf(timeBuf, sizeof(timeBuf), "%02d:%02d", timeinfo.tm_hour, timeinfo.tm_min);
  canvas->setTextSize(2);
  int timeWidthPx = 5 * 12; // "HH:MM" = 5 chars * 12px/char at size 2
  canvas->setCursor((panelW - timeWidthPx) / 2, layout.clockTimeY);
  canvas->print(timeBuf);

  char dateBuf[12];
  snprintf(dateBuf, sizeof(dateBuf), "%02d/%02d/%04d", timeinfo.tm_mday, timeinfo.tm_mon + 1, timeinfo.tm_year + 1900);
  canvas->setTextSize(1);
  int dateWidthPx = strlen(dateBuf) * 6;
  canvas->setCursor((panelW - dateWidthPx) / 2, layout.clockDateY);
  canvas->print(dateBuf);
}
