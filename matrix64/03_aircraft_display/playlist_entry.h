// One aircraft of a /api/display push, parsed into display-ready lines plus
// its decoded 24x24 icon. A header rather than part of the .ino because the
// Arduino builder inserts its generated function prototypes (which take
// PlaylistEntry&) above any struct defined in a sketch tab.
#pragma once

#include <Arduino.h>

constexpr int PLAYLIST_ICON_PIXELS = 24 * 24;  // checked against ICON_SIZE in the .ino

struct PlaylistEntry {
  String id;  // payload "id" (icao24), else the flight text
  String airline, flightAlt, make, modelShort, tail, iata, city, eta, origin, dest;
  float progress = -1;
  bool emergency = false;
  bool overhead = false;
  bool overheadCued = false;  // this pass's border blink has been shown
  bool hasIcon = false;
  bool newType = false;  // first sighting ever of its type / registration (this pass)
  bool newReg = false;
  // The raw (UTF-8, length-capped) values for the flight history log; the
  // display lines above are CP437 and decorated.
  String hFlight, hAirline, hOrigin, hDest, hType, hReg;
  uint16_t icon[PLAYLIST_ICON_PIXELS];  // little-endian RGB565, as drawn
};
