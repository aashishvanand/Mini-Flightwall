
# TODO

## Delay colours on the route row (n8n + matrix64/03_aircraft_display)

Color the route row's origin/destination codes by schedule status: green
when running early, red/amber when late, plain white when on time or
unknown. Shape stays the same, color only reinforces it -- same rule as the
climb/descend arrows.

Blocked on a data source. None of the current ones has schedule times:

- FR24's `feed.js` (what the workflow uses) has live position + route, no
  scheduled/estimated times.
- FR24's per-flight details endpoint (`data-live.flightradar24.com/clickhandler`)
  does have them, but returns 403 from its bot protection -- not an option.
- adsbdb and OpenSky have no schedule data at all.

So this needs a third-party flight-schedule/status API with an API key and a
request quota. Decide whether that's worth it before building anything:
compare providers' free tiers against ~1 lookup per new flight (cache per
callsign per day in workflow static data -- the schedule doesn't change
every 30s poll).

Proposed display, once a source exists:

- n8n computes `delayMin` (estimated or actual arrival minus scheduled
  arrival; departure delay if arrival isn't available yet) and adds it to
  the Matrix64 payload. Absent = unknown = white.
- Firmware colors both route codes: early by >5 min green, within +-15 min
  white (the usual A15 on-time definition), 15-45 min late amber, >45 min
  red. Thresholds are a starting guess -- tune once there's real data.

## Radar idle screen (n8n + matrix64/03_aircraft_display)

When no aircraft is being featured, replace the clock with a live ADS-B radar
scope instead of leaving the panel on the clock. Home sits at the center with
range rings and compass directions; nearby aircraft appear as blips positioned
by bearing and distance, with heading ticks and altitude/climb coloring. Show
the nearest aircraft's callsign plus a small clock/contact-count readout.

- **n8n:** send an array of nearby contacts with latitude, longitude, track,
  distance from home, altitude, and flight/callsign. Reuse the merged
  OpenSky/FR24 position data and the playlist's array plumbing (`livePool` in
  `Nearest Aircraft`, `aircraft` arrays in the firmware)
  rather than adding another data source.
- **Firmware:** retain the contact list, render it when the featured-aircraft
  view clears, and expire stale contacts. Return to the clock if the workflow
  stops sending usable position data.
- **Animation:** a rotating sweep line is cosmetic only; blips must reflect
  actual ADS-B positions, not a simulated radar return.
- **Readability:** keep the scope usable at 64x64, use shape as well as color
  for aircraft state, and make sure the decorative sweep does not obscure
  callsigns or blips. Decide whether a featured aircraft temporarily replaces
  the radar or gets an inset/nearest-contact treatment.
- **Optional follow-up:** alternate the radar with an aviation-weather
  (METAR) idle screen; that needs a separate weather data source.
