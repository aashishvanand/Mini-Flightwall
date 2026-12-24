// FATFS mount, panel bring-up, mDNS, WiFi, timezone lookup and NTP.
//
// One tab of the 03_aircraft_display sketch: the Arduino build joins every
// .ino in this folder after 03_aircraft_display.ino, which holds all includes
// and globals. Pure logic lives in logic.h (host-tested in tests/firmware/).

// Mounts FATFS on the internal flash partition (see the 32MB partition
// scheme in README "Arduino IDE setup"). No DMA-unsafe window -- it's the
// same flash chip the firmware itself runs from -- so it's mounted early and
// can be written to anytime, including while the display is live.
//
// Formatting is restricted to first-time provisioning: a virgin partition
// (no "fatOk" flag in NVS yet) is formatted on its first failed mount, as
// before. Once a mount has succeeded, a later mount failure is treated as a
// fault and logged, not "fixed" by erasing the deployed admin console; the
// deliberate recovery path is POST /api/fat/format (admin auth).

void setupFatFS() {
  if (FFat.begin(false)) {
    fatMounted = true;
  } else if (!prefs.getBool("fatOk", false)) {
    consoleLog.println("FATFS: first mount on this partition -- formatting (~22MB, may take a while)...");
    fatMounted = FFat.begin(true);
  } else {
    consoleLog.println("FATFS: mount FAILED on a previously working partition -- not formatting. "
                       "Check /api/log; POST /api/fat/format (admin) erases and re-creates it.");
  }
  if (fatMounted) {
    if (!prefs.getBool("fatOk", false)) prefs.putBool("fatOk", true);
    consoleLog.println("FATFS mounted");
  }
}

// Panel size and layout from the Config tab (cfgPanel). Called right after
// loadConfig(), before anything draws or sets a scroll position.
void initPanelGeometry() {
  const mfw::PanelSpec &spec = mfw::panelSpec(cfgPanel);
  panelW = spec.w;
  panelH = spec.h;
  layout = mfw::layoutFor(cfgPanel);
}

void setupMatrix() {
  HUB75_I2S_CFG mxconfig(panelW, panelH, PANEL_CHAIN);
  // The ESP32-S3 defaults match the Waveshare board's HUB75 header; only E
  // (row address line 5) is board-specific. Panels taller than 32 rows
  // (1/20 scan and up) need it; on 64x32 (1/16 scan) it stays unassigned.
  if (mfw::panelNeedsE(cfgPanel)) mxconfig.gpio.e = 9;
  // Some panels (e.g. the 96x48 V2) have red and blue swapped on the connector.
  if (cfgPanelSwapRB) {
    std::swap(mxconfig.gpio.r1, mxconfig.gpio.b1);
    std::swap(mxconfig.gpio.r2, mxconfig.gpio.b2);
  }
  mxconfig.clkphase = cfgPanelClkPhase;
  mfw::PanelDriver driver = mfw::resolvePanelDriver(cfgPanelDriver, cfgPanel);
  mxconfig.driver = driver == mfw::PanelDriver::FM6126A ? HUB75_I2S_CFG::FM6126A : HUB75_I2S_CFG::SHIFTREG;
  if (cfgPanelDecoder == mfw::PanelDecoder::SM5368) mxconfig.line_decoder = HUB75_I2S_CFG::SM5368;
  mxconfig.double_buff = true;
  consoleLog.printf("Panel: %s, driver %s, decoder %s%s%s\n", mfw::panelSpec(cfgPanel).name,
                    mfw::panelDriverName(driver), mfw::panelDecoderName(cfgPanelDecoder),
                    cfgPanelSwapRB ? ", R/B swapped" : "", cfgPanelClkPhase ? ", clock phase inverted" : "");

  canvas = new GFXcanvas16(panelW, panelH);
  rowCanvas = new GFXcanvas16(panelW, 8);

  dma_display = new MatrixPanel_I2S_DMA(mxconfig);
  dma_display->begin();
  dma_display->setRotation(DISPLAY_ROTATION);
  dma_display->setBrightness8(cfgBrightness);
  dma_display->clearScreen();
  textColor = 0xFFFF; // white, RGB565
  // Real CP437 glyph indices for bytes >= 176 (Adafruit GFX's default keeps
  // an old off-by-one there); displayText() emits CP437.
  canvas->cp437(true);
  rowCanvas->cp437(true);
}

void setupMDNS() {
  // <hostname>.local, so the DHCP address isn't needed to find the board.
  // Retried from loop() if WiFi wasn't up yet at boot.
  if (mdnsStarted || WiFi.status() != WL_CONNECTED) return;
  if (MDNS.begin(cfgHostname.c_str())) {
    mdnsStarted = true;
    MDNS.addService("http", "tcp", 80);
    consoleLog.printf("mDNS: http://%s.local/\n", cfgHostname.c_str());
  } else {
    consoleLog.println("mDNS: failed to start");
  }
}

void setupWiFi() {
  // Credentials are ours (NVS "mf", see setup.ino), not the WiFi driver's
  // own saved-config copy.
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(cfgHostname.c_str()); // must be set before begin() to take effect
  // The WiFi driver reconnects on its own after a drop; loop() only nudges it
  // with WiFi.reconnect() on a slow backoff (see wifiRetryMs) in case it
  // gave up.
  WiFi.setAutoReconnect(true);
  if (wifiSsid.isEmpty()) {
    consoleLog.println("WiFi: no network configured -- starting the setup hotspot");
    startSetupAp();
    return;
  }
  WiFi.begin(wifiSsid.c_str(), wifiPass.c_str());
  consoleLog.printf("Connecting to %s", wifiSsid.c_str());
  // Bounded, not infinite: setupWatchdog() runs before this (see setup()),
  // and an AP that's simply down would otherwise spin here forever with
  // nothing feeding the watchdog -- exactly the kind of hang it exists to
  // catch. 30s (matches WDT_TIMEOUT_SEC) gives WiFi a real chance to
  // connect while still guaranteeing this function returns either way;
  // the periodic reconnect check in loop() keeps trying afterward if
  // this attempt timed out.
  unsigned long wifiDeadline = millis() + 30000;
  while (WiFi.status() != WL_CONNECTED && millis() < wifiDeadline) {
    delay(300);
    consoleLog.print(".");
  }

  if (WiFi.status() == WL_CONNECTED) {
    consoleLog.printf("\nConnected. IP: %s\n", WiFi.localIP().toString().c_str());
    lineCity = READY_PREFIX + WiFi.localIP().toString();
    scrollXCity = layout.city.regionW;
  } else {
    consoleLog.println("\nWiFi connect timed out after 30s -- continuing boot, loop() will keep retrying");
    // Wrong password, new router, moved house: open the setup hotspot too,
    // so the network can be changed without a USB cable. It closes again
    // once the board is back on WiFi (serviceSetupAp()).
    startSetupAp();
  }
}

// Resolves the UTC offset for wherever the board's WAN IP currently
// geolocates to -- no lat/lon needed, no API key, and it means moving the
// board to a new city no longer means editing a #define and reflashing.
// TLS validated against the ESP32 core's built-in CA bundle (see
// useBuiltinCACertBundle() above), not setInsecure().
// Returns false (leaving *offsetSec untouched) on any failure -- network
// down, an API down/rate-limited, unexpected JSON shape -- so the caller
// can fall back to TIMEZONE_OFFSET_SEC_FALLBACK.
//
// Two hops, both to timeapi.io (previously worldtimeapi.org/api/ip -- a
// single hop, but a small hobby-run service with a documented history of
// extended outages; confirmed down, TLS handshake hanging, while building
// this):
//   1. api.ipify.org -- this board's own public IP as a bare text body (no
//      JSON, no key). timeapi.io's IP-lookup endpoint, unlike
//      worldtimeapi.org's, doesn't auto-detect the caller's IP -- it needs
//      one passed explicitly, hence this first hop.
//   2. timeapi.io/api/timezone/ip?ipAddress=<that ip> -- currentUtcOffset
//      already has any active DST shift folded in (distinct from
//      standardUtcOffset, which doesn't), so this is one field, not two to
//      sum, and configTime() below doesn't need Timezone.h's POSIX-TZ DST
//      rule parsing.
//
// Runs at boot from setupNTP() and then once a day from loop() (see
// refreshTimezoneIfDue()), so a DST transition is picked up within a day.
//
// http.setTimeout() doesn't cover the TLS handshake, which may otherwise take
// 120s -- four times the watchdog's limit -- against a server that accepts the
// connection and then stalls. Hence setHandshakeTimeout() on both clients, and
// a watchdog feed between the two requests.
#define TZ_HANDSHAKE_TIMEOUT_SEC 8

bool fetchTimezoneOffset(long *offsetSec) {
  String publicIp;
  {
    WiFiClientSecure client;
    client.useBuiltinCACertBundle();
    client.setHandshakeTimeout(TZ_HANDSHAKE_TIMEOUT_SEC);
    HTTPClient http;
    http.setTimeout(8000);
    http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
    if (!http.begin(client, "https://api.ipify.org")) {
      consoleLog.println("Timezone lookup: failed to start ipify request");
      return false;
    }
    int code = http.GET();
    if (code != HTTP_CODE_OK) {
      consoleLog.printf("Timezone lookup: ipify HTTP %d\n", code);
      http.end();
      return false;
    }
    publicIp = http.getString();
    http.end();
    publicIp.trim();
    if (publicIp.length() == 0) {
      consoleLog.println("Timezone lookup: empty IP from ipify");
      return false;
    }
  }

  // At boot this runs before setupWatchdog(), when this task isn't watched yet.
  if (esp_task_wdt_status(NULL) == ESP_OK) esp_task_wdt_reset();

  WiFiClientSecure client;
  client.useBuiltinCACertBundle();
  client.setHandshakeTimeout(TZ_HANDSHAKE_TIMEOUT_SEC);
  HTTPClient http;
  http.setTimeout(8000);
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
  String url = "https://timeapi.io/api/timezone/ip?ipAddress=" + publicIp;
  if (!http.begin(client, url)) {
    consoleLog.println("Timezone lookup: failed to start timeapi.io request");
    return false;
  }

  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    consoleLog.printf("Timezone lookup: timeapi.io HTTP %d\n", code);
    http.end();
    return false;
  }

  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, http.getStream());
  http.end();
  if (err) {
    consoleLog.printf("Timezone lookup: bad JSON (%s)\n", err.c_str());
    return false;
  }

  if (!doc["currentUtcOffset"]["seconds"].is<long>()) {
    consoleLog.println("Timezone lookup: response missing currentUtcOffset.seconds");
    return false;
  }
  *offsetSec = doc["currentUtcOffset"]["seconds"];
  const char *tzName = doc["timeZone"] | "unknown";
  consoleLog.printf("Timezone lookup: %s, UTC%+ld:%02ld\n", tzName, *offsetSec / 3600, labs(*offsetSec / 60) % 60);
  return true;
}

// Called once at boot, after WiFi is up. NTP sync happens in the background;
// the clock screen (drawClock) just shows "SYNCING..." until getLocalTime()
// first succeeds, so we don't need to block setup() waiting for it.
void setupNTP() {
  long offsetSec = TIMEZONE_OFFSET_SEC_FALLBACK;
  if (WiFi.status() != WL_CONNECTED) {
    // Setup hotspot / WiFi down: no lookup or sync wait (both would just time
    // out). SNTP syncs by itself once WiFi is up, and the auto offset is
    // marked due so refreshTimezoneIfDue() resolves it then.
    if (cfgTzOverrideEnabled) offsetSec = cfgTzOverrideOffsetSec;
    tzSource = cfgTzOverrideEnabled ? "manual" : "fallback";
    activeTzOffsetSec = offsetSec;
    lastTzResolve = millis() - TZ_REFRESH_MS;
    configTime(offsetSec, 0, cfgNtpServer.c_str(), "time.nist.gov");
    consoleLog.println("NTP: no WiFi yet -- the clock syncs once connected");
    return;
  }
  if (cfgTzOverrideEnabled) {
    // Manual override set via the admin page (POST /api/config) -- skip the
    // IP-geolocation lookup entirely rather than have it silently win a race
    // against a value the user explicitly chose.
    offsetSec = cfgTzOverrideOffsetSec;
    tzSource = "manual";
    consoleLog.printf("Timezone: manual override, UTC%+ld:%02ld\n", offsetSec / 3600, labs(offsetSec / 60) % 60);
  } else if (fetchTimezoneOffset(&offsetSec)) {
    tzSource = "auto";
  } else {
    consoleLog.printf("Timezone lookup failed -- falling back to UTC%+ld:%02ld\n",
                   TIMEZONE_OFFSET_SEC_FALLBACK / 3600, (TIMEZONE_OFFSET_SEC_FALLBACK / 60) % 60);
    offsetSec = TIMEZONE_OFFSET_SEC_FALLBACK;
    tzSource = "fallback";
  }
  activeTzOffsetSec = offsetSec;
  lastTzResolve = millis();
  // dst_offset is already folded into offsetSec above (or n/a on the
  // fallback path), so daylightOffset is always 0 here.
  // cfgNtpServer is the admin-configurable primary server (Config tab,
  // validated by isPlausibleNtpServer()); "time.nist.gov" stays a fixed
  // secondary regardless, so a bad/unreachable primary still has a
  // fallback instead of leaving the clock unsynced entirely.
  configTime(offsetSec, 0, cfgNtpServer.c_str(), "time.nist.gov");
  // configTime() only starts the SNTP exchange -- it returns immediately,
  // before any reply has actually arrived over UDP. Anything TLS-validated
  // after this (WiFiClientSecure's cert-validity check reads the system
  // clock) would "fail" with a generic HTTP -1 while it's still stuck at
  // the Unix epoch. Block
  // briefly for the clock to actually cross a sane recent date -- 10s is
  // comfortably more than NTP normally takes on a healthy connection --
  // rather than just logging that configTime() was *called*.
  time_t now = time(nullptr);
  unsigned long waitStart = millis();
  const time_t SANE_EPOCH = 1700000000; // 2023-11-14 -- just needs to be well past 1970
  while (now < SANE_EPOCH && millis() - waitStart < 10000) {
    delay(200);
    now = time(nullptr);
  }
  if (now < SANE_EPOCH) {
    consoleLog.println("NTP: time did not sync within 10s -- the clock screen will show SYNCING... until it does");
  } else {
    consoleLog.println("NTP configured");
  }
}

// Daily re-resolve of an auto (IP-geolocated) offset. Blocks for up to two
// HTTPS round-trips, so it waits for the idle clock screen (or an hour past
// due at most) and feeds the watchdog first.
void refreshTimezoneIfDue(bool idle) {
  if (cfgTzOverrideEnabled || WiFi.status() != WL_CONNECTED) return;
  unsigned long since = millis() - lastTzResolve;
  if (since < TZ_REFRESH_MS || (!idle && since < TZ_REFRESH_MS + 3600000UL)) return;
  lastTzResolve = millis();
  esp_task_wdt_reset();
  long offsetSec;
  if (fetchTimezoneOffset(&offsetSec)) {
    tzSource = "auto";
    if (offsetSec != activeTzOffsetSec) {
      consoleLog.printf("Timezone: offset changed to UTC%+ld:%02ld, re-applying\n", offsetSec / 3600, labs(offsetSec / 60) % 60);
      activeTzOffsetSec = offsetSec;
      configTime(offsetSec, 0, cfgNtpServer.c_str(), "time.nist.gov");
    }
  }
  esp_task_wdt_reset();
}
