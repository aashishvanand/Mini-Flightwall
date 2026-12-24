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
    drawBootScreen("FORMATTING", "PLEASE WAIT");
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
  drawBootScreen("WIFI", wifiSsid);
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

// ---- Timezone ----
//
// Resolves the UTC offset for wherever the board's WAN IP currently
// geolocates to -- no lat/lon needed, no API key, and it means moving the
// board to a new city no longer means editing a #define and reflashing.
// TLS validated against the ESP32 core's built-in CA bundle (see
// useBuiltinCACertBundle() above), not setInsecure().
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
//      sum.
//
// Runs in its own task, so a slow server neither stops the scrolling nor keeps
// loop() from feeding the watchdog. The task touches nothing but tzLookup, and
// loop() reads that only once `done` is set.
//
// http.setTimeout() doesn't cover the TLS handshake, which may otherwise take
// 120s, hence setHandshakeTimeout().
#define TZ_HANDSHAKE_TIMEOUT_SEC 8

struct TzLookup {
  volatile bool running = false;
  std::atomic<bool> done{false};
  bool ok = false;
  long offsetSec = 0;
  char message[96] = "";  // for the log, which only loop() may write to
};
TzLookup tzLookup;

static bool tzHttpGet(const char *url, String *body) {
  WiFiClientSecure client;
  client.useBuiltinCACertBundle();
  client.setHandshakeTimeout(TZ_HANDSHAKE_TIMEOUT_SEC);
  HTTPClient http;
  http.setTimeout(8000);
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
  if (!http.begin(client, url)) {
    snprintf(tzLookup.message, sizeof(tzLookup.message), "could not start the request");
    return false;
  }
  int code = http.GET();
  if (code == HTTP_CODE_OK) *body = http.getString();
  else snprintf(tzLookup.message, sizeof(tzLookup.message), "%.40s: HTTP %d", url, code);
  http.end();
  return code == HTTP_CODE_OK;
}

static bool fetchTimezoneOffset() {
  String ip;
  if (!tzHttpGet("https://api.ipify.org", &ip)) return false;
  ip.trim();
  IPAddress parsed;
  if (!parsed.fromString(ip)) {
    snprintf(tzLookup.message, sizeof(tzLookup.message), "ipify sent no IP address");
    return false;
  }
  String body;
  if (!tzHttpGet(("https://timeapi.io/api/timezone/ip?ipAddress=" + ip).c_str(), &body)) return false;
  JsonDocument doc;
  if (deserializeJson(doc, body) || !doc["currentUtcOffset"]["seconds"].is<long>()) {
    snprintf(tzLookup.message, sizeof(tzLookup.message), "timeapi.io: no currentUtcOffset.seconds");
    return false;
  }
  tzLookup.offsetSec = doc["currentUtcOffset"]["seconds"];
  snprintf(tzLookup.message, sizeof(tzLookup.message), "%.60s", doc["timeZone"] | "unknown");
  return true;
}

static void tzLookupTask(void *) {
  tzLookup.ok = fetchTimezoneOffset();  // its objects are gone before vTaskDelete(), which runs no destructors
  tzLookup.done = true;
  vTaskDelete(NULL);
}

// Fixed offset (no rule): dst_offset is already folded into offsetSec.
// cfgNtpServer is the admin-configurable primary server (Config tab,
// validated by isPlausibleNtpServer()); "time.nist.gov" stays a fixed
// secondary regardless, so a bad/unreachable primary still has a
// fallback instead of leaving the clock unsynced entirely.
static void applyTzOffset(long offsetSec, const char *source) {
  activeTzOffsetSec = offsetSec;
  tzSource = source;
  configTime(offsetSec, 0, cfgNtpServer.c_str(), "time.nist.gov");
}

// The offset the clock is using right now: with a rule it changes over the year.
long currentTzOffsetSec() {
  if (!cfgTzOverrideEnabled || cfgTzRule.isEmpty()) return activeTzOffsetSec;
  time_t now = time(nullptr);
  struct tm local, utc;
  localtime_r(&now, &local);
  gmtime_r(&now, &utc);
  return mfw::utcOffsetSec(local, utc);
}

// Called once at boot. Nothing here waits: SNTP syncs in the background (also
// if WiFi only comes up later), the clock screen shows "SYNCING..." until it
// has, and an auto offset is looked up from loop() (serviceTimezone()). Until
// then the clock uses the last offset looked up.
void setupNTP() {
  if (cfgTzOverrideEnabled && cfgTzRule.length()) {
    tzSource = "manual";
    activeTzOffsetSec = cfgTzOverrideOffsetSec;
    configTzTime(cfgTzRule.c_str(), cfgNtpServer.c_str(), "time.nist.gov");
    consoleLog.printf("Timezone: %s (%s)\n", cfgTzZone.c_str(), cfgTzRule.c_str());
    return;
  }
  if (cfgTzOverrideEnabled) applyTzOffset(cfgTzOverrideOffsetSec, "manual");
  else if (prefs.isKey("tzLastAuto")) applyTzOffset(prefs.getLong("tzLastAuto", TIMEZONE_OFFSET_SEC_FALLBACK), "saved");
  else applyTzOffset(TIMEZONE_OFFSET_SEC_FALLBACK, "fallback");
  consoleLog.printf("Timezone: %s, UTC%+.2f\n", tzSource, activeTzOffsetSec / 3600.0);
}

// From loop(): starts a lookup when one is due (at once after boot, then daily;
// sooner after a failure, see mfw::tzRetryMs()) and applies its result.
void serviceTimezone() {
  if (tzLookup.running) {
    if (!tzLookup.done) return;
    tzLookup.running = false;
    lastTzResolve = millis();
    if (tzLookup.ok) {
      tzFailures = 0;
      consoleLog.printf("Timezone lookup: %s, UTC%+.2f\n", tzLookup.message, tzLookup.offsetSec / 3600.0);
      if (prefs.getLong("tzLastAuto", LONG_MIN) != tzLookup.offsetSec) prefs.putLong("tzLastAuto", tzLookup.offsetSec);
      // An override switched on meanwhile applies on reboot; leave the clock as it is.
      if (cfgTzOverrideEnabled) return;
      if (tzLookup.offsetSec != activeTzOffsetSec) applyTzOffset(tzLookup.offsetSec, "auto");
      tzSource = "auto";
    } else {
      tzFailures++;
      consoleLog.printf("Timezone lookup failed (%s) -- next try in %lu min\n", tzLookup.message,
                        mfw::tzRetryMs(tzFailures) / 60000);
    }
    return;
  }
  if (cfgTzOverrideEnabled || WiFi.status() != WL_CONNECTED) return;
  if (tzEverTried && millis() - lastTzResolve < mfw::tzRetryMs(tzFailures)) return;
  tzEverTried = true;
  tzLookup.done = false;
  tzLookup.running = true;
  // Core 0: loop() runs on core 1. TLS needs the deep stack.
  if (xTaskCreatePinnedToCore(tzLookupTask, "tzLookup", 12288, nullptr, 1, nullptr, 0) != pdPASS) {
    tzLookup.ok = false;
    snprintf(tzLookup.message, sizeof(tzLookup.message), "not enough memory for the task");
    tzLookup.done = true;
  }
}
