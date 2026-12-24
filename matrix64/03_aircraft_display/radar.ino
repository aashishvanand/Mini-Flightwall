// The idle radar: nearby aircraft around home, in place of the clock.
//
// One tab of the 03_aircraft_display sketch: the Arduino build joins every
// .ino in this folder after 03_aircraft_display.ino, which holds all includes
// and globals. Pure logic lives in logic.h (host-tested in tests/firmware/).
//
// The contacts arrive with /api/clear, which n8n calls on every poll that finds
// no aircraft to show:
//   {"radar": {"rangeKm": 40, "total": 2, "contacts": [
//     {"flight": "SIA1", "distanceKm": 12.3, "bearingDeg": 45, "trackDeg": 270,
//      "altitudeFt": 3000, "verticalRateFpm": -900, "squawk": "7700"}, ...]}}
// nearest first; trackDeg, verticalRateFpm and squawk are optional. Without
// usable contacts the panel shows the clock.

// Replaces the contact list with the one in a /api/clear body. A body that
// can't be read counts as "no radar", so a clear always clears.
void setRadar(const String &body) {
  radarContacts.clear();
  if (body.length() == 0 || body.length() > MAX_DISPLAY_BODY) return;
  JsonDocument doc;
  if (deserializeJson(doc, body)) return;
  JsonObjectConst radar = doc["radar"].as<JsonObjectConst>();
  radarRangeKm = radar["rangeKm"] | 0.0f;
  if (!(radarRangeKm > 0)) return;
  for (JsonObjectConst c : radar["contacts"].as<JsonArrayConst>()) {
    if (radarContacts.size() >= RADAR_MAX_CONTACTS) break;
    if (!c["distanceKm"].is<float>() || !c["bearingDeg"].is<float>()) continue;
    mfw::RadarContact r;
    r.flight = mfw::utf8ToCp437(c["flight"] | "", MAX_FLIGHT);
    r.distanceKm = c["distanceKm"].as<float>();
    r.bearingDeg = c["bearingDeg"].as<float>();
    r.trackDeg = c["trackDeg"].is<float>() ? c["trackDeg"].as<float>() : -1;
    r.mark = mfw::radarMark(mfw::isEmergencySquawk(c["squawk"].as<const char *>()), c["verticalRateFpm"] | 0L);
    if (r.distanceKm >= 0 && r.distanceKm <= radarRangeKm) radarContacts.push_back(r);
  }
  radarTotal = constrain(radar["total"] | 0, (int)radarContacts.size(), 99);
  radarAt = millis();
}

// Positions are only drawn while they're recent; then the clock takes over.
// Expired ones are dropped, or they'd look fresh again when millis() wraps.
bool radarUsable() {
  if (radarContacts.empty()) return false;
  if (!mfw::radarFresh(radarContacts.size(), millis() - radarAt)) radarContacts.clear();
  return !radarContacts.empty();
}

// Three rows of three pixels, so the state reads from the shape as well.
void drawRadarMark(int x, int y, mfw::RadarMark mark) {
  uint16_t color = mark == mfw::RadarMark::Climb     ? COLOR_CLIMB
                   : mark == mfw::RadarMark::Descend ? COLOR_DESCEND
                   : mark == mfw::RadarMark::Emergency ? COLOR_EMERGENCY
                                                       : textColor;
  for (int dy = -1; dy <= 1; dy++)
    for (int dx = -1; dx <= 1; dx++)
      if (mfw::radarMarkPixel(mark, dx, dy)) canvas->drawPixel(x + dx, y + dy, color);
}

void drawRadar() {
  const mfw::RadarLayout l = mfw::radarLayoutFor(panelW, panelH);
  canvas->fillScreen(0);
  canvas->setTextWrap(false);
  canvas->setTextSize(1);

  // Back to front: sweep, rings, compass, home, contacts. The sweep is only
  // decoration, and nothing is hidden behind it.
  mfw::RadarPoint tip = mfw::radarPoint(l, (millis() % RADAR_SWEEP_MS) * 360.0f / RADAR_SWEEP_MS, 1.0f);
  canvas->drawLine(l.cx, l.cy, tip.x, tip.y, COLOR_RADAR_SWEEP);
  canvas->drawCircle(l.cx, l.cy, l.r, COLOR_RADAR_RING);
  canvas->drawCircle(l.cx, l.cy, l.r / 2, COLOR_RADAR_RING);
  canvas->setFont(&TomThumb);  // 3x5 px; the cursor is on the baseline
  canvas->setTextColor(COLOR_RADAR_TEXT);
  const char *compass = "NESW";
  for (int i = 0; i < (l.allCompass ? 4 : 1); i++) {
    mfw::RadarPoint p = mfw::radarPoint(l, i * 90.0f, 1.0f);
    int x = constrain(p.x - 1, 0, panelW - 3), y = constrain(p.y - 2, 0, panelH - 5);
    canvas->fillRect(x - 1, y - 1, 5, 7, 0);
    canvas->setCursor(x, y + 5);
    canvas->print(compass[i]);
  }
  canvas->drawPixel(l.cx, l.cy, textColor);

  // Farthest first, so the nearest ends up on top. All heading ticks go under
  // all marks.
  for (const mfw::RadarContact &c : radarContacts) {
    if (c.trackDeg < 0) continue;
    mfw::RadarPoint p = mfw::radarPoint(l, c.bearingDeg, c.distanceKm / radarRangeKm);
    mfw::RadarPoint t = mfw::radarTick(p, c.trackDeg);
    canvas->drawLine(p.x, p.y, t.x, t.y, COLOR_RADAR_TEXT);
  }
  for (size_t i = radarContacts.size(); i-- > 0;) {
    const mfw::RadarContact &c = radarContacts[i];
    mfw::RadarPoint p = mfw::radarPoint(l, c.bearingDeg, c.distanceKm / radarRangeKm);
    drawRadarMark(p.x, p.y, c.mark);
  }

  // Time, number of aircraft, and the nearest one's callsign and distance.
  const mfw::RadarContact &nearest = radarContacts.front();
  String km = String((int)lroundf(nearest.distanceKm)) + "KM";
  if (!l.column) {
    // Beside the callsign, right-aligned; still in the small font.
    canvas->setCursor(panelW - 4 * (int)km.length(), l.nearest.y + 6);
    canvas->print(km);
  }
  canvas->setFont(nullptr);
  if (l.column) {
    canvas->setCursor(l.textX, l.distanceY);
    canvas->print(km);
  }
  String count = String(radarTotal) + " AC";
  canvas->setCursor(l.column ? l.textX : panelW - mfw::textWidthPx(count.length()), l.countY);
  canvas->print(count);
  canvas->setTextColor(textColor);
  struct tm timeinfo;
  if (getLocalTime(&timeinfo, 0)) {
    char timeBuf[6];
    snprintf(timeBuf, sizeof(timeBuf), "%02d:%02d", timeinfo.tm_hour, timeinfo.tm_min);
    canvas->setCursor(l.textX, l.timeY);
    canvas->print(timeBuf);
  }
  drawRow(nearest.flight.c_str(), l.nearest, scrollXRadar,
          nearest.mark == mfw::RadarMark::Emergency ? COLOR_EMERGENCY : textColor);
}
