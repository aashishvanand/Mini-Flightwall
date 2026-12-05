// Drawing: scrolling text, the aircraft and route layouts, night-mode brightness and the clock.
//
// One tab of the 03_aircraft_display sketch: the Arduino build joins every
// .ino in this folder after 03_aircraft_display.ino, which holds all includes
// and globals. Pure logic lives in logic.h (host-tested in tests/firmware/).

// canvas.print(), except the climb/descend glyphs are drawn in their accent
// colors; everything else in textColor.
void printColored(const String &text) {
  for (size_t i = 0; i < text.length(); i++) {
    char c = text[i];
    canvas.setTextColor(c == GLYPH_CLIMB ? COLOR_CLIMB : c == GLYPH_DESCEND ? COLOR_DESCEND : textColor);
    canvas.print(c);
  }
  canvas.setTextColor(textColor);
}

// Draws `text` statically at `staticX` if it fits within `availWidth`;
// otherwise scrolls it across the full panel width using `scrollX`.
void drawScrollIfNeeded(const String &text, int y, int staticX, int availWidth, int &scrollX) {
  if (text.length() == 0) return;
  int textWidthPx = text.length() * 6;
  if (textWidthPx <= availWidth) {
    canvas.setCursor(staticX, y);
    printColored(text);
  } else {
    canvas.setCursor(scrollX, y);
    printColored(text);
    scrollX--;
    if (scrollX < -textWidthPx) scrollX = PANEL_RES_X;
  }
}

// Same idea as drawScrollIfNeeded(), but for the beside-icon column: text
// is drawn into rightColCanvas (exactly RIGHT_COL_AVAIL px wide) first,
// then blitted at (mainX, mainY) -- so a long scrolling name is clipped to
// the column and never overdraws the icon to its left.
void drawScrollClipped(const String &text, int mainX, int mainY, int availWidth, int &scrollX) {
  if (text.length() == 0) return;
  int textWidthPx = text.length() * 6;
  rightColCanvas.fillScreen(0);
  rightColCanvas.setTextSize(1);
  rightColCanvas.setTextWrap(false);
  rightColCanvas.setTextColor(textColor);
  if (textWidthPx <= availWidth) {
    rightColCanvas.setCursor(0, 0);
    rightColCanvas.print(text);
  } else {
    rightColCanvas.setCursor(scrollX, 0);
    rightColCanvas.print(text);
    scrollX--;
    if (scrollX < -textWidthPx) scrollX = availWidth;
  }
  canvas.drawRGBBitmap(mainX, mainY, rightColCanvas.getBuffer(), availWidth, 8);
}

// Route row: origin code flush left (1px margin), destination flush right,
// and between them a track with a marker at routeProgress -- solid over the
// part already flown, dotted over what's left. With no progress (FR24-only
// route, no coordinates) the marker sits centered and the track is all
// dotted. Codes that leave no room for a usable track (would need two
// 5+-letter codes) fall back to plain "SIN>KUL" text.
void drawRoute() {
  if (routeOrigin.length() == 0 || routeDest.length() == 0) return;
  const int markerW = 5;                             // glyph's inked columns
  const int originW = routeOrigin.length() * 6;
  const int destX = PANEL_RES_X - routeDest.length() * 6; // last inked column lands on x=62
  const int trackStart = 1 + originW + 1;            // one blank column past the glyph cell's own spacing
  const int trackEnd = destX - 2;
  const int trackLen = trackEnd - trackStart + 1;
  if (trackLen < markerW + 4) {
    drawScrollIfNeeded(lineIata, IATA_Y, 1, FULL_WIDTH_AVAIL, scrollXIata);
    return;
  }

  canvas.setCursor(1, IATA_Y);
  canvas.print(routeOrigin);
  canvas.setCursor(destX, IATA_Y);
  canvas.print(routeDest);

  float p = routeProgress >= 0 ? routeProgress : 0.5f;
  int markerX = trackStart + (int)(p * (trackLen - markerW) + 0.5f);
  int trackY = IATA_Y + 3; // the marker glyph's middle row
  for (int x = trackStart; x <= trackEnd; x++) {
    if (x >= markerX - 1 && x <= markerX + markerW) continue; // 1px breathing room around the marker
    if (routeProgress >= 0 && x < markerX) {
      canvas.drawPixel(x, trackY, COLOR_TRACK_FLOWN);
    } else if ((x - trackStart) % 2 == 0) {
      canvas.drawPixel(x, trackY, COLOR_TRACK_AHEAD);
    }
  }
  canvas.setTextColor(COLOR_ROUTE_MARKER);
  canvas.setCursor(markerX, IATA_Y);
  canvas.print(GLYPH_ROUTE_MARKER);
  canvas.setTextColor(textColor);
}

void drawAircraft() {
  canvas.fillScreen(0);
  canvas.setTextSize(1);
  canvas.setTextWrap(false);
  canvas.setTextColor(textColor);

  drawScrollIfNeeded(lineAirline, AIRLINE_Y, 1, FULL_WIDTH_AVAIL, scrollXAirline);
  drawScrollIfNeeded(lineFlightAlt, FLIGHTALT_Y, 1, FULL_WIDTH_AVAIL, scrollXFlightAlt);

  if (hasIcon) {
    canvas.drawRGBBitmap(ICON_X, ICON_Y, iconBuf, ICON_SIZE, ICON_SIZE);
  }
  drawScrollClipped(lineMake, RIGHT_COL_X, MAKE_Y, RIGHT_COL_AVAIL, scrollXMake);
  drawScrollClipped(lineModelShort, RIGHT_COL_X, MODELSHORT_Y, RIGHT_COL_AVAIL, scrollXModelShort);
  drawScrollClipped(lineTail, RIGHT_COL_X, TAIL_Y, RIGHT_COL_AVAIL, scrollXTail);

  drawRoute();

  // City names always scroll -- full airport names routinely exceed 64px
  // even alone, so there's no meaningful "fits statically" case here.
  // Same 6x8 size-1 text as every other row (tried 2x here to fill the old
  // layout's dead space at the bottom -- looked disproportionately large
  // next to the rest of the display, reverted; see the SECTION_GAP layout
  // above for how that space is used instead).
  if (lineCity.length()) {
    canvas.setCursor(scrollXCity, CITY_Y);
    canvas.print(lineCity);
    scrollXCity--;
    if (scrollXCity < -(int)(lineCity.length() * 6)) scrollXCity = PANEL_RES_X;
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

// Idle screen shown whenever there's no aircraft payload loaded (i.e. after
// /api/clear, or before the first /api/display). NTP sync runs in the
// background from setupNTP(); until getLocalTime() first succeeds, this
// just shows "SYNCING..." instead of a wrong/zeroed time.
void drawClock() {
  canvas.fillScreen(0);
  canvas.setTextWrap(false);
  canvas.setTextColor(textColor);

  struct tm timeinfo;
  if (!getLocalTime(&timeinfo, 100)) {
    canvas.setTextSize(1);
    canvas.setCursor(4, 28);
    canvas.print("SYNCING...");
    return;
  }

  char timeBuf[6];
  snprintf(timeBuf, sizeof(timeBuf), "%02d:%02d", timeinfo.tm_hour, timeinfo.tm_min);
  canvas.setTextSize(2);
  int timeWidthPx = 5 * 12; // "HH:MM" = 5 chars * 12px/char at size 2
  canvas.setCursor((PANEL_RES_X - timeWidthPx) / 2, 24);
  canvas.print(timeBuf);

  char dateBuf[12];
  snprintf(dateBuf, sizeof(dateBuf), "%02d/%02d/%04d", timeinfo.tm_mday, timeinfo.tm_mon + 1, timeinfo.tm_year + 1900);
  canvas.setTextSize(1);
  int dateWidthPx = strlen(dateBuf) * 6;
  canvas.setCursor((PANEL_RES_X - dateWidthPx) / 2, 44);
  canvas.print(dateBuf);
}
