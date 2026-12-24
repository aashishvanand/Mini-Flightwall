# Mini Flightwall

A 64×64 RGB LED matrix (or another Waveshare HUB75 panel, see [Supported panels](#supported-panels)) that shows whatever aircraft is currently flying overhead — flight number, altitude, airline logo, aircraft type and registration, and route with a flight-progress marker — updated automatically every 30 seconds. When there's nothing overhead, it falls back to a clock.

An n8n workflow polls [OpenSky Network](https://opensky-network.org/) and [FlightRadar24](https://www.flightradar24.com/)'s live feed for aircraft near a configured home location, enriches the match with route/aircraft-type data from [adsbdb](https://www.adsbdb.com/) (cross-checked against FR24's live data, since adsbdb's callsign→route table can be stale), and POSTs a JSON payload to a small HTTP server running on an ESP32-S3.

| ![Singapore Airlines](docs/screenshots/singapore-airlines.png) | ![Cathay Pacific](docs/screenshots/cathay-pacific.png) | ![Malaysian Airlines](docs/screenshots/malaysian-airlines.png) | ![Air India](docs/screenshots/air-india.png) |
|---|---|---|---|

*Frames pulled straight off the panel's own `/debug/screenshot.bmp` endpoint — no camera needed.*

## How it works

```
n8n (every 30s)
  -> OpenSky Network + FlightRadar24  (nearest aircraft near HOME_LAT/HOME_LON,
                                        merged/de-duplicated by icao24)
  -> adsbdb           (route + aircraft type lookup by callsign / icao24)
  -> airline_icons    (n8n data table: the airline's 24x24 logo, sent inline)
  -> FlightRadar24    (cross-checks adsbdb's route; falls back to FR24's live
                        route/aircraft type when adsbdb has nothing or looks stale)
  -> HTTP POST /api/display  -> ESP32-S3 -> 64x64 HUB75 panel
```

If nothing is found nearby, n8n instead calls `POST /api/clear` and the panel shows a radar of the aircraft farther out (firmware 1.9.0+, see [Radar](#radar-firmware-190)), or an NTP-synced clock when there are none. A small marker in the clock's top-right corner (firmware 1.8.0+) tells a quiet sky from a problem: three amber dots mean nothing has arrived from n8n for 5 minutes, a red x means WiFi is down.

## Hardware

| Product | Qty | Unit Price (INR) | Total (INR) | Total (SGD, approx.) |
|---|---|---|---|---|
| [Waveshare RGB Full-Color LED Matrix Panel](https://www.waveshare.com/rgb-matrix-p2-64x64.htm), 2mm pitch, 64×64 pixels, adjustable brightness | 1 | ₹2,809 | ₹2,809 | ~S$37.70 |
| [Waveshare ESP32-S3 RGB Matrix Driver Board](https://www.waveshare.com/esp32-s3-rgb-matrix.htm) (part number **ESP32-S3-RGB-Matrix**; not the similarly named ESP32-S3-Matrix, a small board with its own 8×8 LEDs), dual mic array, Wi-Fi + BLE 5, AI voice interaction support | 1 | ₹2,669 | ₹2,669 | ~S$35.85 |
| **Total** | | | **₹5,478** | **~S$73.55** |

*SGD figures are a rough conversion at ~74.5 INR/SGD (August 2026) for reference only — check a live rate before budgeting.*

You'll also need:
- A 5V DC power supply of at least 4 A, which is what Waveshare recommends for this panel (rated 5V / 3A, 15 W at most). The panel comes with a power terminal adapter and a 16-pin cable, but no supply. The firmware's default brightness (60 of 255) draws much less
- A USB-C data cable, for the first flash
- For the [case](#case): 4 screws for the corners (4.3 mm holes, so M4) and 6 for the panel (3.4 mm holes, so M3). Those sizes are read from the version 2 model; check the screw lengths against your print and your panel's threads before buying

The total above covers only the panel and the driver board; these parts and the printed case come on top.

Software and accounts:
- A machine running [n8n](https://n8n.io/) (self-hosted or cloud) to run the workflow
- A free [OpenSky Network](https://opensky-network.org/) API client ID/secret (OAuth2 client credentials)

### Supported panels

Since firmware 1.6.0, one firmware build drives any of these. Choose the panel on the admin console's **Config** tab; it applies on reboot. Pitch (2–5 mm), GOB coating and flexible PCBs make no difference to the firmware. Only the pixel count does.

| Panel | Waveshare variants | Layout | Driver chip | Row decoder | Notes |
|---|---|---|---|---|---|
| 64×64 | P2, P2.5, P3, P3 flexible | the original five sections, 24 px logo | Auto (FM6126A) | Standard | The panel this project was built on. Uses the E line (set automatically) |
| 64×32 | P2.5, P3, P4, P5 | 16 px logo + flight and type, route, airline + cities | Auto (shift register) | Standard | 1/16 scan, no E line |
| 80×40 | P4 | 16 px logo + flight and type, airline, route, cities | Auto (shift register) | Standard | 1/20 scan, uses E (set automatically). Not yet tested on hardware: if the image is banded, try the other driver and decoder |
| 96×48 | P2.5 flexible | airline, flight, 16 px logo + make and type, route, cities | Auto (shift register) | **SM5368** | Newer (V2) panels use the SM5368 decoder and have red and blue swapped: set **Row decoder = SM5368** and tick **Swap red and blue** |

On the smaller layouts the board scales the pushed 24×24 logo down to 16×16 and puts the registration after the type (`A359 9V-SHM`). On 64×32 the airline name is part of the scrolling city row, before the cities. The n8n workflow doesn't need to know which panel is fitted.

**Why the panel isn't detected automatically:** HUB75 is a one-way interface. The board sends pixel data, row addresses and clock pulses, and the panel sends nothing back: no ID chip, no return wire. Driving a 64×32 panel as if it were 64×64 doesn't fail on the board's side; the panel just shows garbled rows. The driver chip and row decoder can't be sensed either. So the panel is chosen by the person who can see it: once, on the Config tab. Nothing needs to be hardcoded or reflashed.

**If the picture is wrong after switching panels:**

- Nothing, or random lines: try the other **Driver chip** (FM6126A or plain shift register).
- Only half the rows, or the image repeated in bands: check the panel size, then the **Row decoder**.
- Red where blue should be: tick **Swap red and blue**.
- Everything shifted or ghosted by one pixel: tick **Invert clock phase**.
- Wrong size picked and the panel is unreadable: the admin console still works at `http://<hostname>.local/` (the IP is also in the serial log). Change it back there and reboot.

Sources for the per-panel settings: Waveshare's [RGB-Matrix-P4-80x40 page](https://docs.waveshare.com/RGB-Matrix-Px-80x40), [ESP32 LED-matrix tutorial](https://docs.waveshare.com/ESP32-Peripheral-Tutorials/Display/LED-Matrix) and [RGB-Matrix-P2.5-96x48-F wiki](https://www.waveshare.com/wiki/RGB-Matrix-P2.5-96x48-F); the HUB75 DMA library's [discussion of the 96×48 V2 panel](https://github.com/mrcodetastic/ESP32-HUB75-MatrixPanel-DMA/discussions/550); [petus/LED_Matrix_Panel](https://github.com/petus/LED_Matrix_Panel) and its chiptron.eu write-up.

## Repo layout

```
case/                     3D-printable enclosure: front bezel and back shell (v2/ is the current one)
matrix64/
  03_aircraft_display/    Aircraft Overhead Display -- production firmware
    web/                  Admin console SPA (React + MUI) -- deployed to the board's
                          FATFS partition, not baked into the firmware, see
                          "Admin web console" below
icons/                    Legacy 24x24 raw RGB565 icon set from firmware <=1.2.x's SD card -- unused since 1.3.0, see "Icons"
n8n/
  matrix64_aircraft_workflow.json   n8n workflow: OpenSky+FR24 -> adsbdb (FR24-verified) -> matrix
  airline_icons.csv       357 airline logos + the generic fallback, for the airline_icons data table
  airports.csv            City and position of 5,892 airports, for the airports data table
tools/
  import_icons_n8n.py     Creates the airline_icons table (or, with --airports, the airports one) in your n8n and loads a CSV into it
  build_airports.py       Regenerates n8n/airports.csv from the airport-data-js package
  add_web_console.py      Puts the admin console into the releases' first-flash images
  convert_tiles.py        Converts source logos into airline_icons CSV rows (--csv), or legacy .bin files
  deploy_web.py           Builds web/ and pushes it to a board's FATFS partition
```

## Assembly / wiring

The Waveshare ESP32-S3 RGB Matrix Driver Board is built to plug directly onto the back of the panel — there's no point-to-point jumper wiring to do:

1. **Panel <-> driver board**: connect the driver board to the panel's HUB75 input using the IDC ribbon cable that ships with the driver board. The connector is keyed (notched), so it only seats one way — don't force it.
2. **Power**: feed 5V into the panel's power input (screw terminal or barrel jack, depending on your panel), sized for your brightness setting. The firmware defaults to `setBrightness8(60)` (roughly 25% duty) specifically to keep current draw modest until you've confirmed your supply can handle full brightness — a 64×64 panel at full white, full brightness can pull several amps.
3. **USB-C**: connect the driver board to your computer for flashing and for Serial Monitor output (WiFi connection status, the assigned IP, etc.).

No SD card is needed (since firmware 1.3.0 -- icons arrive inline with every push). The driver board's GPIO wiring to the panel is fixed by Waveshare and already baked into the sketches — you don't need to configure it, but it's documented here since it explains a couple of the config lines in the code:

| Signal | GPIO | Where it's set |
|---|---|---|
| HUB75 row-address line E (panels taller than 32 rows; left unassigned on 64×32) | 9 | `mxconfig.gpio.e` in `setupMatrix()` |

### Case

`case/` has a two-piece printable enclosure, commissioned by Aashish Vivekanand for this project. **Print version 2**, in `case/v2/`: it comes as STL and as STEP. Most slicers (Bambu Studio, OrcaSlicer, PrusaSlicer) import either.

| File | Part | Size (mm) |
|---|---|---|
| `v2/mini_flightwall_case_front_v2` | Front bezel: panel window, 6 counterbored panel screws | 143.9 × 143.9 × 21.5 |
| `v2/mini_flightwall_case_back_v2` | Back shell: room for the driver board and wiring | 143.9 × 143.9 × 38.4 |
| `mini_flightwall_case_front.step` | Version 1 front bezel: panel window, 6 counterbored panel screws | 143.9 × 143.9 × 20 |
| `mini_flightwall_case_back.step` | Version 1 back shell: room for the driver board and wiring, keyhole wall-mount slot | 143.9 × 143.9 × 38.4 |
| `mini_flightwall_case_assembly.step` | Version 1 parts in position, for reference only (don't print this one) | 143.9 × 143.9 × 58.4 |

Version 2's front is 1.5 mm deeper than version 1's, and its six panel screw holes are 3.4 mm wide instead of 2.8 mm.

Four corner screws join the two halves. A 35 mm slot on the side, cut across the seam, lets the USB-C cable out sideways so the case can sit flush against a wall.

## Arduino IDE setup

1. Install the [Arduino IDE](https://www.arduino.cc/en/software) (2.x).
2. Add the ESP32 board package: **File > Preferences > Additional Boards Manager URLs**, add `https://raw.githubusercontent.com/espressif/arduino-esp32/gh-pages/package_esp32_index.json`, then install **esp32** via **Tools > Board > Boards Manager**.
3. Select the board: **Tools > Board > esp32 > ESP32S3 Dev Module**.
4. Under **Tools**, set:
   - **USB CDC On Boot**: Enabled (so Serial Monitor works over USB-C without a separate UART adapter)
   - **PSRAM**: OPI PSRAM (large allocations such as the TLS buffers and JSON documents land there — required for Aircraft Overhead Display; flashing without it leaves the board heap-starved). This board (Waveshare's ESP32-S3-N32R16 driver board) has 16MB of Octal PSRAM, which is what "OPI" refers to.
   - **Flash Size**: **32MB (256Mb)** — this board's chip is the N32R16 variant (32MB flash, 16MB PSRAM). The IDE's default is 4MB regardless of board choice; leaving it on the default doesn't break anything (the firmware still fits fine either way), it just leaves ~28MB of the chip's actual flash completely unpartitioned and unusable.
   - **Partition Scheme**: **32M Flash (4.8MB APP/22MB FATFS)** — pick this only after Flash Size above is set to 32MB (a 32MB-sized partition table on a board set to 4MB will fail to flash). Gives 4.8MB of app space instead of ~1.2MB, comfortable headroom for the admin web console and anything added to it later. The 22MB FATFS partition holds the admin web console (see "Admin web console"); config lives in NVS/Preferences.
   - **Port**: whichever `/dev/cu.usbmodem*` (macOS) or `COM*` (Windows) appears when the board is plugged in
5. Install libraries via **Tools > Manage Libraries**:
   - `ESP32 HUB75 LED MATRIX PANEL DMA Display` by mrfaptastic
   - `ArduinoJson` by Benoit Blanchon
   - `Adafruit GFX Library` (Aircraft Overhead Display only)
6. Open the `.ino` file for the sketch you're building (Arduino IDE will open the whole sketch folder), hit **Upload**, then open **Tools > Serial Monitor** at 115200 baud to watch it connect to WiFi and print its IP (or start its setup hotspot, see "WiFi setup").

Double-check board-specific settings (exact partition scheme, PSRAM mode) against Waveshare's own wiki page for this exact driver board — defaults above worked for this build, but Waveshare occasionally revises recommended settings between firmware/SDK versions.

## Prebuilt releases

Every [release](../../releases) carries a ready-built firmware, so you don't need the Arduino toolchain:

| File | Use |
|---|---|
| `miniflightwall-<version>-ota.bin` | Update a board that's already running, any panel size (it keeps its saved size): admin console, System tab, **Firmware update** |
| `miniflightwall-<version>-full-<size>.bin` | First flash over USB, admin console included. **Erases everything on the board**, saved settings too. Pick your panel's size (`64x64`, `64x32`, `80x40`, `96x48`) so the setup screen shows correctly: `esptool.py --chip esp32s3 write_flash 0x0 miniflightwall-<version>-full-64x64.bin` |
| `miniflightwall-<version>-web-console.zip` | The admin console alone, to update it on a running board (the `-ota.bin` doesn't contain it): unzip into `matrix64/03_aircraft_display/web/dist`, then `python3 tools/deploy_web.py <board> --skip-build` |

Release images contain no WiFi or password: the board asks for them on first boot (see "WiFi setup"). Boards set up for signed OTA refuse them, since they're unsigned.

To publish one: bump `FIRMWARE_VERSION`, commit, then `git tag v<version> && git push origin v<version>`. The `Release` workflow checks the tag matches, builds without `secrets.h` and attaches the files.

## WiFi setup (firmware 1.7.0+)

WiFi and the admin login are stored on the board, not compiled in:

1. A board with no WiFi saved starts a hotspot named `MFW-XXXX`. The panel shows its name and password.
2. Join it from a phone. The setup page opens by itself (or browse to `http://192.168.4.1/`).
3. Pick your network, enter its password, check the panel size, choose an admin user name and password, and save. The board restarts and joins your network; the panel shows its address, and it's also at `http://miniflightwall.local/`.

A board that can't join its saved network (wrong password, new router, moved house) opens the same hotspot after 30 seconds at boot, or after 5 minutes offline, while it keeps retrying. It closes again once the board is back online. On a board that already has an admin password, the setup page asks for it before changing the network. Once online, the admin console's WiFi tab can switch networks too.

**Forgotten admin login** (firmware 1.8.0+): hold the board's BOOT button for 10 seconds. The hotspot opens with a new password (shown on the panel), and its setup page asks for a new login instead of the old one; leave the network name empty to keep the current network. This also sets a first password on a board whose WiFi was built in. The hotspot closes after 10 minutes if nobody joins. To change a login you know, use the System tab.

`secrets.h` is optional: if a build has one, its WiFi and admin values are copied to the board on first boot (and again whenever you change them in `secrets.h`).

## Firmware setup

1. **Panel bring-up test** (not included here): run Waveshare's own stock examples (`01_SimpleTestShapes` / `07_Pixel_Mapping_Test`) with `PANEL_RES_Y` changed to 64, to confirm the panel lights up correctly before writing any custom code. An earlier bring-up sketch of our own (`matrix64/02_http_display` -- WiFi + a bare HTTP endpoint, validating networking and the double-buffer/flip drawing pattern) has since been removed now that the production firmware is working end-to-end; those config decisions (panel driver, GPIO wiring, buffer-flip timing) are documented inline in `03_aircraft_display.ino` instead.
2. **Aircraft Overhead Display** — `matrix64/03_aircraft_display`: the production firmware — renders the aircraft layout from each n8n push (airline logo included inline), and falls back to an NTP clock when idle. Also serves `/debug/screenshot.bmp` so you can see exactly what's on the panel from a browser, no camera needed.

   The sketch is split into Arduino tabs (the IDE shows them all; the build joins them after the main file): `03_aircraft_display.ino` holds the includes, configuration, every global and `setup()`/`loop()`; `boot.ino` (reset reasons, OTA image verification, watchdog), `connectivity.ino` (FATFS, panel, mDNS, WiFi, timezone/NTP), `display_api.ino` (`/api/display`, `/api/clear`, screenshot), `ota.ino`, `status_api.ino`, `web_console.ino` (admin console files, staged deploy, FATFS format), `server.ino` (auth, `/api/config`, routes) and `render.ino` (drawing), `setup.ino` (stored credentials, setup hotspot and page). Pure logic is in `logic.h`, host-tested with `make -C tests/firmware`. The workflow's Code nodes have tests too: `node --test tests/n8n/*.test.js`, and so do the console's timezone rules: `node --test tests/web/*.test.mjs`. New globals go in the main tab.

Optionally, to build your WiFi and admin login in instead of using the setup hotspot:

```bash
cp secrets.h.example secrets.h
# edit secrets.h with your real WiFi SSID/password
```

`secrets.h` is gitignored — never commit it.

### Icons (Aircraft Overhead Display only)

The board stores no icons. The n8n workflow's **Build Payload (Matrix64)** node resolves which logo to show from the `airline_icons` data table (see "n8n workflow setup" for loading it): the airline's ICAO designator first, then its IATA code, then the generic `00` row (a blank tail) — so a missing logo reads as "no art yet" instead of a stale or wrong one. Every push carries the pixels inline as `iconData`: the row's `icon24` column, 24×24 raw little-endian RGB565 (1,152 bytes, no header — the simplest thing the ESP32 can draw straight from a `uint16_t` buffer), base64-encoded to 1,536 chars. The firmware decodes it once per push; anything that isn't exactly 1,152 bytes after decoding blanks the icon slot and logs why.

Adding or changing a logo means adding or updating a table row. Neither the workflow nor the firmware changes, and the new logo shows on the very next push:

```bash
python3 -m venv venv && venv/bin/pip install pillow numpy
# name each source logo after the airline code: sq.png (IATA) or asy.webp (ICAO-only operator)
venv/bin/python tools/convert_tiles.py --input logos/ --csv new_icons.csv
# fill in the icao/iata/name columns the filename didn't cover, then:
python3 tools/import_icons_n8n.py --csv new_icons.csv
```

`convert_tiles.py` uses emblem-focus detection: it crops tightly around the logo's actual mark (bird, crane, flag, flower) so it fills the 24×24 tile instead of sitting small in a letterboxed square. Rows are upserted by `code`, so re-importing replaces an existing logo. Each `icao` must belong to only one row; a wrong ICAO code puts the wrong logo on screen, so leave it blank if unsure and the row matches on IATA alone.

Airline logos are trademarks of their respective owners. They're included for personal, non-commercial display only, and the repo's GPL-3.0 licence doesn't cover them (see [License](#license)).

Firmware up to 1.2.x instead preloaded `icons/*.bin` from an SD card and synced them from a remote manifest; that path is gone as of 1.3.0. `icons/` holds those tiles; every one is also in `n8n/airline_icons.csv`.

### Playlist (firmware 1.5.0+)

The matrix shows every aircraft in the rotation pool (within 8 km by default), not just
one per poll. Each push carries up to 6 aircraft, nearest first, and the panel
shows each for 10 seconds, or until the city row has scrolled through once
(20 seconds at most), before moving to the next. Next is always the one shown
longest ago (1.8.0+), so none is skipped when the distances change. A new push replaces the
list but keeps the aircraft that's on screen (the 30s re-push doesn't restart
the rotation or its scrolling). An emergency squawk holds the panel on that
aircraft for as long as it's listed. The "overhead now" blink happens once per
aircraft per pass, not every time the rotation comes back to it.
`/api/status` reports `playlistSize` and `playlistIndex`.

### Radar (firmware 1.9.0+)

Updating from an older version needs both the firmware and the workflow. In your n8n, add `RADAR_RADIUS_KM` to `Config (edit per location)` and take over `Clear Matrix`, `Nearest Aircraft`, `Compare Routes` and both `Fetch Nearby States` nodes from the new template, keeping your own values and credentials. With the firmware alone, the panel keeps showing the clock.

While there's no aircraft to show, but there are some farther out, the panel draws them on a radar instead of the clock:

- Home is in the middle and north is up. The outer ring is `RADAR_RADIUS_KM` (40 km by default), the inner one half of that.
- Each mark is an aircraft at its last reported position: an arrowhead up (green) when climbing, an arrowhead down (amber) when descending, a white plus when level, a red x with an emergency squawk. The short line shows its heading.
- The text gives the time, the number of aircraft in range, and the nearest one's callsign and distance.
- The rotating line is decoration. It's drawn behind everything else and says nothing about when an aircraft was heard.

An aircraft inside `RADIUS_DEG` (and the bearing window, if set) replaces the radar for as long as it's there. The clock comes back when nothing is in range, or 90 seconds after the last positions arrived. To always have the clock, set `RADAR_RADIUS_KM` to `0`.

### Display layout

This is the 64×64 layout; the other panels are described under [Supported panels](#supported-panels).

Five sections of 6×8 px text (size 1), separated by 2 px gaps. The logo sits at the left edge of the middle section, and the text beside it is clipped to its own column so a scrolling name never runs over the logo:

```
 y  0-7    Singapore Airlines                  airline name
 y 10-17   SQ962   1950ft▲ 174kt               flight, altitude, climb/descend, speed
 y 20-43   ┌──────┐ Boeing                     make          (y 20)
           │ logo │ B38M                       ICAO type     (y 28)
           └──────┘ 9V-MBL                     registration  (y 36)
 y 46-53   SIN ━━━►┈┈┈┈┈┈┈ CGK                 route + progress marker
 y 56-63   Singapore Changi -> Soekarno-Hatta  city names (always scrolls)
```

- **Logo**: 24×24 px at x 0–23, y 20–43, drawn from the push's `iconData` (see "Icons" above). If a push has no valid icon, that space stays blank and the text column doesn't move.
- **Beside the logo**: make, ICAO type and registration on three 8px rows starting at x 26, which exactly fill the logo's 24px height (a 6-character registration like `9V-SMA` exactly fills the column; anything longer scrolls within it). Before 1.3.1 there were only make and type, spaced out at y 24 and y 34.
- **City row** (firmware 1.5.0+): when the payload has `etaMin`, a rough time to the destination: `lands ~1h 23m   Singapore Changi -> Soekarno-Hatta`. It comes first since 1.8.0, so it's read before the panel moves on. "International" and "Airport" are left out of the names.
- **Overhead now** (firmware 1.5.0+): when the shown aircraft comes within 3 km of home (`overhead: true`), the panel's 1px border blinks green three times (~1.5s). The 30s re-push of the same aircraft doesn't blink again; a different flight arriving overhead does.
- **Other rows** stay still when the text fits, and scroll when it doesn't. The flight/altitude row is usually long enough to scroll.
- **Emergency squawk** (firmware 1.5.0+): when the payload carries `squawk` with 7500 (unlawful interference), 7600 (radio failure) or 7700 (general emergency), the code leads the flight row (`7700 SQ12   35000ft▲ 460kt`) and the whole row is drawn red. The text carries the meaning; the color reinforces it.
- **Climb/descend**: a green ▲ (climbing) or amber ▼ (descending) after the altitude, omitted within ±200 ft/min of level. Both are CP437 glyphs (`0x1E`/`0x1F`) from Adafruit GFX's built-in font — no custom bitmaps.
- **Route row**: origin code flush left, destination flush right, and a track between them with a green ► (`0x10`) at the payload's `progress` — solid over the part already flown, dotted over what's left. Without `progress` (an FR24-only route, which has no airport coordinates) the marker sits centered on an all-dotted track.

## n8n workflow setup

`n8n/matrix64_aircraft_workflow.json` here is a standalone, self-contained
template — just the matrix panel's branch, no Ulanzi AWTRIX/TC002 clock
nodes. It is **generated** from the live combined workflow (which also drives
two Ulanzi clocks) by the sibling `Ulanzi Feeder` repo's `export_template.py`,
so it always carries the same logic; don't edit it by hand. The combined
workflow's local copy is `matrix64_aircraft_workflow.local.json` here
(gitignored), byte-identical to `Ulanzi Feeder/n8n_aircraft_workflow.local.json`.

Nodes, in order:

```
Every 30s
  -> Config (edit per location)
  -> Fetch Nearby States (OpenSky, OAuth2 credential) -\
     Fetch Nearby States (FR24)                         >-- Merge Position Data -> Nearest Aircraft
  -> Aircraft Found?
       true  -> Lookup Route (adsbdb, cached) -> Compare Routes -> Lookup Icon -\
                Lookup Aircraft (adsbdb, cached) -------------------------------- >-- Merge Matrix Data
                  -> Lookup Airports (Matrix64) -> Build Payload (Matrix64)
                  -> Build Playlist (Matrix64) -> Push to Matrix
                  -> Record Push (Matrix) -> Health Alert
       false -> Sky Empty?
                  true  (EMPTY: a feed answered, nothing in range)  -> Clear Matrix
                  false (UPSTREAM_ERROR: both feeds failed)         -> nothing (display left as is)

Nearest Aircraft, Lookup Route, Lookup Icon, Clear Matrix -> Track Health -> Health Alert
```

- **Position**: OpenSky and FlightRadar24's live feed are merged and
  de-duplicated by `icao24` — the two networks' ADS-B ground receivers
  overlap but aren't identical, so combining them catches aircraft one
  network's receivers missed but the other's caught. Altitude is
  normalized to feet here (OpenSky reports metres, FR24 feet). Positions
  more than 90 seconds old are dropped. If *both*
  feeds fail, that's treated as an outage, not an empty sky: the panel is
  left alone (and falls back to the clock by itself after 5 minutes, see
  "Reliability"), instead of being cleared.
- **Route**: adsbdb resolves a callsign to an airline/origin/destination,
  but that table is static and can go stale (flight numbers get reused
  across seasons/codeshares). `Compare Routes` cross-checks it against
  FlightRadar24's live feed (the same response the position step already
  fetched, matched by `icao24` first, then callsign) and trusts the FR24
  match when one exists; adsbdb's route is only used when FR24 has
  nothing *and* the aircraft is near one of adsbdb's airports or within
  100 km of the track between them. adsbdb's flight number (`SQ12`) is
  only shown alongside adsbdb's own route; otherwise the panel shows the
  ATC callsign.
- **Playlist**: route, aircraft and logo lookups still run for one aircraft
  per poll, the rotation's pick (the one shown least recently), shared with
  the clocks. `Build Playlist
  (Matrix64)` keeps each built payload in workflow static data
  (`matrixPlaylist`) and re-sends it while that aircraft stays in the
  rotation pool, with altitude, speed, climb/descend, progress, ETA, overhead
  and squawk refreshed from the current poll. A newly arrived aircraft joins
  on its first rotation turn; one that leaves the pool (or whose entry is
  over 10 minutes old) is dropped. The list is capped at 6, nearest first.
  An aircraft with no known route or type (often private) is left out while
  others are listed, and shown with just its callsign, altitude and speed
  when it's the only one, or when it sends an emergency code.
- **Caching**: adsbdb routes are cached per callsign in workflow static
  data for 1h (30 min when adsbdb has no record) and aircraft records per
  `icao24` for 6h (1h for unknown hexes), so an aircraft that stays in range
  isn't re-queried on every 30s poll. Network errors aren't cached.
- **Aircraft type**: adsbdb's `/v0/aircraft/{icao24}` lookup is the
  richer source (full manufacturer name + ICAO type), but doesn't have
  every hex (private/GA aircraft, newly registered, or a hex reassigned
  since adsbdb's table was last refreshed). When it has nothing, `Build
  Payload (Matrix64)` falls back to the bare type code FlightRadar24's
  live feed reports for that `icao24` (no manufacturer name, just
  e.g. `B738`).
- **Logo**: `Lookup Icon` reads the `airline_icons` data table, matching
  the airline's ICAO code, its IATA code, or the generic `00` row, and
  `Build Payload (Matrix64)` picks the best match (see "Icons" above).
- **Airports**: when only FR24 knows the route, `Lookup Airports (Matrix64)`
  reads both airports' city and position from the `airports` data table, for
  the city row, the progress marker and the landing time. Without the table
  the panel shows the two airport codes alone.

Setup (needs an n8n version with Data tables, and the n8n API enabled for step 1):

1. **Load the logos and airports.** Create an API key under **Settings > n8n API**, then:
   ```bash
   export N8N_URL=http://<your-n8n-host>:5678
   export N8N_API_KEY=<your key>
   python3 tools/import_icons_n8n.py
   python3 tools/import_icons_n8n.py --airports
   ```
   This creates the `airline_icons` table and loads 357 airline logos plus the generic fallback tail from `n8n/airline_icons.csv`, then the `airports` table with 5,892 airports from `n8n/airports.csv` (one request each, so it takes a while). Both are safe to re-run.
2. **Import** `n8n/matrix64_aircraft_workflow.json` (**Workflows > Import from File**).
3. **Open the `Lookup Icon` node and select the `airline_icons` table** (the template has a `YOUR_AIRLINE_ICONS_TABLE_ID` placeholder; table IDs differ per n8n instance). Without this step, no logo appears on the panel. Do the same in `Lookup Airports (Matrix64)` with the `airports` table.
4. **Create the OpenSky credential:** an **OAuth2 API** credential named `OpenSky API` — Grant Type *Client Credentials*, Access Token URL `https://auth.opensky-network.org/auth/realms/opensky-network/protocol/openid-connect/token`, your [OpenSky API client](https://opensky-network.org/apidoc/rest.html#authentication) id/secret, Authentication *Send credentials in body* — and select it in **Fetch Nearby States**. n8n stores and refreshes the token encrypted, so the secret never appears in the workflow or its executions.
5. **Fill in `Config (edit per location)`:**
   - `HOME_LAT` / `HOME_LON` — your location's coordinates (placeholders are `0` — replace before running)
   - `RADIUS_DEG` — search radius in degrees (default `0.15` ≈ ~16km)
   - `BEARING_MIN_DEG` / `BEARING_MAX_DEG` — optional viewing window: only aircraft whose bearing from home lies between these, clockwise from min, are shown (`300`/`60` wraps through north). Default `0`/`360` = off. An emergency squawk is shown even outside the window
   - `ROTATION_RADIUS_KM` — aircraft this close form the rotation pool (default `8`, 0.5 to 50); if none is, the closest one is shown
   - `RADAR_RADIUS_KM` — range of the idle radar (default `40`, at most 100; `0` = off, keep the clock). When it's wider than `RADIUS_DEG`, both feeds are asked for the larger area, but only aircraft within `RADIUS_DEG` are ever featured
   - `MATRIX_IP` — your ESP32's LAN IP (placeholder `YOUR_MATRIX_IP`)
6. Optional: connect a notification node (ntfy, email, ...) to **Health Alert**'s output. It emits an item when both position feeds have been down for ~5 minutes or one of them for ~30, when 10 pushes in a row to the matrix have failed, when adsbdb, the icon lookup or the clear request has failed 10 times in a row over at least 30 minutes, and once more when each recovers.

The workflow settings in the template keep successful executions out of the database (`saveDataSuccessExecution: none`), give every HTTP request a timeout (5s feeds, 4s adsbdb, 3s matrix) with no retries inside a run (the next 30s poll is the retry), and cap a run at 28s so runs never overlap.

Then activate it. It polls every 30 seconds, picks the next aircraft in rotation, looks up and verifies its route and aircraft type, and pushes the matrix every nearby aircraft it has built so far (see "Playlist" above). FlightRadar24's feed here is its unofficial public `data-cloud.flightradar24.com/zones/fcgi/feed.js` endpoint. It isn't an official or documented API: FR24 can change, rate-limit or block it at any time, and using it may go against their terms of service. Keep it to personal use and proceed with caution, or use [FR24's official API](https://fr24api.flightradar24.com/) for anything dependable or commercial. If it's ever unreachable, the workflow just falls back to OpenSky-only positioning and adsbdb-only routing (via the plausibility check above), same as before FR24 was added.

### Payload shape

The workflow sends `{ "aircraft": [ <entry>, ... ] }`: up to 6 entries,
nearest first. Firmware 1.5.0+ uses `aircraft` when it's present, and
otherwise treats the body as a single entry (the pre-1.5.0 shape). It accepts
bodies up to 16 KB. **Firmware before 1.5.0 refuses anything over 4 KB, which
includes every playlist body, so flash 1.5.0 before importing a workflow with
`Build Playlist (Matrix64)`.** One entry:

```json
{
  "id": "76cdb6",
  "flight": "SQ123",
  "altitudeFt": 35000,
  "speedKt": 460, "verticalRateFpm": 1200,
  "airline": "Singapore Airlines",
  "originCode": "SIN", "destCode": "KUL", "progress": 0.42, "etaMin": 38,
  "originCity": "Singapore Changi Airport",
  "destCity": "Kuala Lumpur International Airport",
  "icon": "sq_logo", "iconData": "<1536 base64 chars>",
  "make": "Airbus", "modelShort": "A388", "tail": "9V-SKA",
  "squawk": "7700", "overhead": true
}
```

`squawk` is only sent for an emergency code (7500/7600/7700). `Nearest
Aircraft` shows such an aircraft every cycle until the code clears, ahead of
the normal rotation; firmware older than 1.5.0 ignores the field.
`tail` is the registration (FR24 first, then adsbdb), shown under the type
beside the logo; omitted when neither source has it (typically private/GA).
`progress` (0–1, share of the trip flown) is distance-from-origin over
origin + remaining distance, and is only sent when adsbdb supplied both
airports' coordinates. `etaMin` (minutes to the destination) is the
remaining great-circle distance over the ground speed, plus up to 10 minutes
for the approach: same condition as `progress`, and only at 60 kt or more.
During climb-out, or low with over 200 km to go, a typical cruise speed
stands in for the actual one. A rough figure: winds change. `overhead` is `true` when the aircraft is
within 3 km of home (ground distance) and omitted otherwise.
Firmware older than 1.5.0 ignores `etaMin` and `overhead`. `iconData` is described under "Icons" above; `icon`
(the logo code) is ignored by firmware 1.3.0+ and kept for older builds.

`id` identifies the aircraft (its icao24, or `callsign:XXX` without one), so
the firmware can keep its place in the playlist across pushes; without it the
flight text is used.

`speedKt` / `verticalRateFpm` are `null` when the source feed didn't report
them for that aircraft (firmware omits the line rather than showing `0`).
`originCity`/`destCity` are airport names when adsbdb's route data was trusted
(see "n8n workflow setup" above). For a FR24-sourced route they're city names
from the `airports` table, or `null` when it doesn't list the airport, and
`airline` comes from the logo's row in `airline_icons`.

## API reference (firmware)

| Endpoint | Method | Purpose |
|---|---|---|
| `/api/display` | POST | Push a new display payload (JSON: one aircraft, or `{"aircraft": [...]}` for the playlist, 1.5.0+) -- this is what the n8n workflow calls every 30s. Answers `{"ok":true,"entries":N}` |
| `/api/clear` | POST | Clear the display and fall back to the radar or the NTP clock. Optional JSON body (1.9.0+): `{"radar":{"rangeKm":40,"total":1,"contacts":[{"flight":"SIA1","distanceKm":12.3,"bearingDeg":45,"trackDeg":270,"altitudeFt":3000,"verticalRateFpm":-900}]}}`, nearest first, at most 24 contacts; `squawk` is added for an emergency code. No body or no contacts means the clock |
| `/debug/screenshot.bmp` | GET | Returns the current frame as a BMP -- no camera needed to see what's on the panel |

The endpoints below back the admin web console at `http://<board-ip>/` (see
"Admin web console" below) -- none of them need to be called directly for
normal operation, they exist for the page's own JS to call.

| Endpoint | Method | Purpose |
|---|---|---|
| `/` | GET | Admin dashboard -- live preview, status, WiFi scan, config, log, reboot, firmware update |
| `/api/status` | GET | JSON status snapshot (uptime, heap/PSRAM, WiFi, whether an icon is showing, current config, what's showing) |
| `/api/config` | POST | Update hostname / brightness / timezone override (`tzOverrideEnabled`, `tzOffset`; 1.8.0+ also `tzRule`, a POSIX daylight-saving rule, and `tzZone`, its name) / night mode / NTP server / rare-aircraft alerts (`rareEnabled`, `rareTypes`, `rareFirstType`, `rareFirstReg`; 1.5.0+) / LED panel (`panel` = `64x64`/`64x32`/`80x40`/`96x48`, `panelDriver` = `auto`/`shiftreg`/`fm6126a`, `panelDecoder` = `standard`/`sm5368`, `panelSwapRB`, `panelClkPhase`; 1.6.0+, applied on reboot) (form-encoded, persisted to NVS). Only the fields sent change (booleans as `1`/`0`); all fields are validated first and a `422` lists every bad one, with nothing saved. Answers `{"ok":true,"rebootRequired":...}`. **Auth** |
| `/api/login` | POST | Change the admin login (1.8.0+; form-encoded `currentPassword`, `adminUser`, `adminPassword`), effective at once. **Auth** |
| `/api/reboot` | POST | Reboot the board. **Auth** |
| `/api/log` | GET | Tail of the in-memory log ring buffer (plain text) |
| `/api/wifi/scan` | GET | JSON list of nearby networks (SSID, BSSID, channel, RSSI; blocks ~1-2s, the panel's scroll pauses). **Auth**, except from the setup hotspot |
| `/setup` | GET | The WiFi setup page (setup hotspot only; see "WiFi setup") |
| `/api/setup` | POST | Save a WiFi network (form-encoded `ssid`, `password`, optional `panel` = `64x64`/`64x32`/`80x40`/`96x48`; plus `adminUser`/`adminPassword` while no admin password is set, or after holding the BOOT button) and reboot onto it. From the setup hotspot: no login while no admin password is set or after holding the BOOT button, otherwise `currentPassword`. From the home network: **Auth** |
| `/api/ota` | POST | Flash a new firmware `.bin` (multipart/form-data: optional `version`, `size` -- required for signed OTA -- then the file) and reboot into it. A request without a file is refused. **Auth** -- see "OTA firmware updates" below |
| `/api/web/clear` | POST | Empty the staging area `/web.next/` ahead of a deploy. **Auth** |
| `/api/web/upload` | POST | Write one file (multipart, field `file`, filename = the relative target path, e.g. `assets/index-XYZ.js.gz`) into `/web.next/`. Safe relative `.gz` paths only, 4MB per file; answers with the bytes written. **Auth**. Used by `tools/deploy_web.py` |
| `/api/web/commit` | POST | Swap the staged `/web.next/` in for the live `/web/` (refused unless it has an `index.html.gz`). **Auth** |
| `/api/history` | GET | The flight history log (1.5.0+): one JSON object per line, oldest first (`application/x-ndjson`), `{"t":unix-seconds,"id","f":flight,"al":airline,"o","d":route,"ty":type,"r":registration}`, plus `"nt":1` / `"nr":1` on the first sighting ever of that type / registration. See "Flight history" below |
| `/api/history/clear` | POST | Delete the flight history and the seen type/registration sets. **Auth** |
| `/api/fat/format` | POST | Erase and re-create the FATFS partition -- the recovery path if it stops mounting (the firmware never formats a previously working partition by itself). Erases the admin console (redeploy it afterwards) and the flight history. **Auth** |

**Auth** = HTTP Basic Auth with `ADMIN_USER`/`ADMIN_PASSWORD`, plus a same-origin check (a request whose `Origin` isn't the board itself is refused). Until an admin password is set (setup page, or `secrets.h`), all of these writes are refused outright. `/api/display` rejects bodies over 16KB (4KB before 1.5.0) and caps every text field; text is converted from UTF-8 to the panel font's code page, so accented city and airline names render properly.

## Admin web console

`http://<board-ip>/` or `http://<hostname>.local/` (mDNS, hostname from the Config tab; default `miniflightwall.local`) -- a React + MUI single-page app (source under
`matrix64/03_aircraft_display/web/`), not a status page: the panel preview
and status numbers auto-refresh via JS polling `/api/status` and
`/debug/screenshot.bmp` (no need to reload the page). From it you can scan
for WiFi networks, browse the flight history, watch the
live log, edit hostname/brightness/timezone-override, pick the LED panel, reboot, and flash new
firmware -- all documented in the API table above.

Unlike the previous plain-HTML version, the built app isn't baked into the
firmware image at all -- it's deployed separately as static files on the
board's internal FATFS partition (`/web/`, the same 22MB FATFS partition
described in "Arduino IDE setup"), served by `handleWebStatic()` in the
firmware. That partition has no DMA-unsafe window, so
it's safe to read/write at any time, including while the display is
running. This means UI changes can be redeployed without a full firmware
reflash, and there's no realistic firmware-size pressure from the UI's
bundle size (React + MUI, gzipped, is well under 1% of the partition).

To build and deploy it (firmware 1.4.0+):

```bash
python3 tools/deploy_web.py <board-ip-or-hostname.local>
```

`deploy_web.py` runs `npm ci`/`npm run build` in `web/` (skip with
`--skip-build` if you've already built it) and gzips every output file (the
firmware only ever looks up `<path>.gz` on FATFS). The deploy is staged: it
empties `/web.next/` on the board, uploads every file there and checks each
one's size against what the board wrote, then calls `/api/web/commit` to swap
the new build in for the live one, and finally fetches every file back
through the live server and compares it byte for byte. A failed or
interrupted deploy leaves the running console untouched. The admin password
comes from `$MFW_ADMIN_PASSWORD` or a prompt -- never a command-line flag,
which other local users could see in the process list.

The console pauses its polling in background tabs, backs off and shows a
"board unreachable" banner when the board stops answering, and loads the
non-Dashboard tabs on demand.

**Network boundary:** responses carry a Content-Security-Policy, `nosniff`
and `frame-ancestors 'none'`, but Basic Auth and every API call are still
plaintext HTTP. Keep the board LAN-only -- no port forwarding or WAN
exposure -- and ideally on an IoT VLAN that only your n8n host and admin
machine can reach.

Like every other endpoint on this board, most of the console has **no
authentication** -- it trusts the LAN the same way `/api/display` always
has. That's an explicit, accepted tradeoff for a board that's meant to
never be exposed to the WAN, not an oversight. Changing config, flashing
firmware, and deploying the web console itself are the exceptions, gated
behind HTTP Basic Auth; see "OTA firmware updates" below for why.

### Flight history (firmware 1.5.0+)

The board logs every aircraft it's sent: one line per aircraft per pass in
`/history/sightings.jsonl` on FATFS, with the time, id, flight, airline,
route, type and registration. A pass is the time an aircraft stays in the
pushes: it's written once, and again only after 30 minutes without a write,
so the 30s re-push doesn't touch the flash each time. After a reboot that
memory is rebuilt from the log first. Nothing is logged until NTP has synced,
since a sighting needs a timestamp. The log rotates at 256 KB to one previous
file, so roughly the last 3,000 sightings are kept.

The **History** tab reads `/api/history` and works out, in the browser:
sightings today, in the last 7 days and in total; the top airlines, aircraft
types and routes of the last 7 days; and the 100 most recent sightings. **Clear
history** (admin login) deletes the log, along with the rare-aircraft memory below.

### Rare-aircraft alerts (firmware 1.5.0+)

Opt-in, from the Config tab. An aircraft counts as rare when it's:

- a type on the **watch list**: up to 16 ICAO type codes. The default is
  `A388,B748,B744,A124,A225,AN22,B52,C5M,CONC`.
- a type the board has **never seen before** (on by default once the alerts
  are enabled).
- a registration it has **never seen before** (off by default: at first,
  every registration is new).

A rare aircraft gets a steady gold border and a 20-second playlist slot
instead of 10. An emergency squawk takes precedence: no gold border then. The
"overhead now" blink still draws on top of either.

"Never seen" is permanent rather than limited to the kept log: every type and
registration the history has recorded is kept as a 4-byte hash in
`/history/seen_types.bin` and `seen_regs.bin`. That happens whether or not the
alerts are enabled, so turning them on later doesn't flag everything. A hash
collision can only hide a "first", never invent one. A first sighting is
logged with `"nt":1` / `"nr":1`, and the History tab shows **new type**,
**new reg** and **watched** badges, plus a count of new types in the last 7
days. "Clear history" clears these sets too.

### OTA firmware updates

The Firmware update section of `/` accepts a compiled `.bin` (a release's
`-ota.bin`, Arduino IDE: **Sketch > Export Compiled Binary**, or
`arduino-cli compile --output-dir <dir>`) and flashes it to the board's spare `ota_0`/`ota_1` app partition
(the 32MB scheme's partitions both being ~4.5MB is what makes this
practical -- see "Arduino IDE setup"), rebooting into it automatically on
success.

The endpoints that write to flash or change the board (OTA, web deploy,
config, reboot, FATFS format) and the WiFi scan require HTTP Basic Auth --
your browser will prompt once and cache the credentials for the origin --
and refuse cross-origin requests, including the multipart uploads. The
login is the one chosen on the setup page (or `ADMIN_USER`/`ADMIN_PASSWORD`
in `secrets.h`). Until one is set, those writes are **refused** (from 1.4.0;
earlier builds only logged a warning) -- the panel itself keeps working.

**Upgrading from 1.6.x or earlier with a release `-ota.bin`:** those builds
kept WiFi and the admin login only in the firmware, so the release image
boots without them and opens the setup hotspot -- join it once from a phone.
Flashing a 1.7.0+ build of your own (with your `secrets.h`) first avoids
that: it copies them onto the board, and later release images keep them. The UI's progress bar, version check after the reboot and
duplicate-submit blocking are in the System tab.

**Automatic rollback:** the ESP32 core's bootloader has app rollback
enabled. A freshly OTA-flashed image boots as "pending verification" and is
only marked valid after it has run healthily for 90 seconds (loop running,
web server serving, watchdog fed). If it crashes, hangs into the watchdog or
resets for any other reason before that -- including before `setup()` even
runs -- the bootloader boots the previous image instead. (Up to 1.3.x this
was a hand-rolled boot counter in NVS that only covered `setup()`.)

**Signed OTA (optional):** with a public key compiled in, `/api/ota` only
accepts images signed by your private key -- the `version` field is a
downgrade guard, not an authenticity check. To enable it:

```bash
TOOL=~/Library/Arduino15/packages/esp32/hardware/esp32/3.3.12/tools/bin_signing.py   # pip install cryptography
mkdir -p ~/.config/miniflightwall
python3 $TOOL --generate-key rsa-2048 --out ~/.config/miniflightwall/ota_private_key.pem
python3 $TOOL --extract-pubkey ~/.config/miniflightwall/ota_private_key.pem \
  --out matrix64/03_aircraft_display/ota_public_key.pem    # also writes ota_public_key.h
```

Then flash once over USB (the board must be running a key-aware build before
it can verify anything). From then on, sign every OTA image:
`python3 $TOOL --bin 03_aircraft_display.ino.bin --key ~/.config/miniflightwall/ota_private_key.pem --out signed.bin`
and upload `signed.bin`. `ota_public_key.*` and `*.pem` are gitignored; keep the
private key backed up and out of the repo -- without it, only a USB flash
can update the board.

**FATFS:** a virgin partition is formatted on its first mount, as before.
After that the firmware never formats it on its own: a mount failure is
logged and the console is unavailable until you fix it or call
`/api/fat/format` deliberately.

### Reliability

A few things exist specifically to keep this board running unattended for
months, not weeks:

- **Watchdog**: if `loop()` ever stops running for 30s straight (a hung
  blocking call, a wedged request), the board reboots itself automatically
  instead of sitting frozen until someone notices.
- **Stale-data fallback**: if n8n stops pushing entirely -- the workflow
  deactivated, the n8n host down, a sustained network problem -- the panel
  falls back to the clock after 5 minutes of silence instead of showing an
  aircraft that flew off long ago with no indication anything's wrong. A
  routine `/api/clear` (no aircraft currently in range) counts as contact
  and doesn't trigger this -- only *nothing at all* arriving does. Visible
  in the admin page as "Last display push."
- **Boot diagnostics**: the reset reason (power-on, brownout, panic, task
  watchdog, ...) is logged at the top of every boot, visible in `/api/log`
  -- useful for diagnosing an unexpected reboot after the fact without
  physical USB access.
- **WiFi**: the driver's auto-reconnect handles drops; the firmware only
  nudges it with a reconnect on a backoff (5s doubling to 5 minutes) if it
  stays down, instead of hammering `WiFi.reconnect()` every 5 seconds.
  Uploads feed the watchdog only while data keeps arriving.
- **Timezone**: the auto (IP-geolocated) UTC offset is looked up at boot and
  once a day, in the background, so DST changes are picked up without a
  reboot. A failed lookup is retried after 5 minutes, backing off to an hour;
  until one succeeds the clock uses the last offset looked up. A zone chosen
  on the Config tab is stored with its daylight-saving rule (1.8.0+), so the
  board changes the clock by itself. A few zones follow no fixed rule (Morocco,
  for one): those keep the offset of the day you saved it, and the tab says
  so. `/api/status` reports the offset in use (`activeTzOffsetSec`) and where
  it came from (`tzSource`: `manual`, `auto`, `saved` or `fallback`).
- **Scrolling**: a re-push of the same aircraft (every 30s, with fresh
  altitude/progress) no longer restarts lines that are mid-scroll.
- **Night mode**: optional brightness schedule (Config section of `/`) --
  dims to a lower brightness during a configured local-time window (default
  23:00-06:00) instead of running at full brightness in a dark room all
  night. Applies live; the window can wrap past midnight.

## License

GPL-3.0 — see [LICENSE](LICENSE). It covers the code, the case and the documentation, but not the airline logos (`icons/`, the `icon24` column of `n8n/airline_icons.csv`, and those in the screenshots): they're trademarks of their owners, included for personal, non-commercial display only.

`n8n/airports.csv` is adapted from [airport-data-js](https://www.npmjs.com/package/airport-data-js) 4.1.2, licensed under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/): fewer airports and columns, coordinates rounded, city names shortened (see `tools/build_airports.py`).
