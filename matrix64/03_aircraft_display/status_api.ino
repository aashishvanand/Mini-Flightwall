// /api/log, /api/wifi/scan and /api/status.
//
// One tab of the 03_aircraft_display sketch: the Arduino build joins every
// .ino in this folder after 03_aircraft_display.ino, which holds all includes
// and globals. Pure logic lives in logic.h (host-tested in tests/firmware/).

// GET /api/log -- the consoleLog ring buffer's contents (plain text, tail
// end is most recent).
void handleLog() {
  addSecurityHeaders();
  server.send(200, "text/plain", consoleLog.getTail());
}

// GET /api/wifi/scan -- JSON array of nearby SSIDs. WiFi.scanNetworks()
// blocks for ~1-2s, which will visibly stall the panel's scroll animation
// for that long (loop() can't run while this handler is blocked) -- an
// acceptable tradeoff for an admin action you trigger manually and
// infrequently, not something to run on a timer. Gated like /api/config and
// /api/reboot: unlike /api/display or /api/clear (worst case, a wrong
// flight number shows), an unauthenticated version of this is a free,
// repeatable panel-stalling DoS for anyone on the LAN.
void handleWifiScan() {
  addSecurityHeaders();
  // The setup page's network list: no admin login exists yet on a new board.
  if (!fromSetupAp() && !requireAuth(false)) return;
  // A failing STA connect attempt makes the scan fail; pause it (it resumes
  // from loop()'s reconnect check).
  if (WiFi.status() != WL_CONNECTED && wifiSsid.length()) WiFi.disconnect(false, false);
  esp_task_wdt_reset();
  int n = WiFi.scanNetworks();
  if (n < 0) {
    server.send(503, "application/json", "{\"error\":\"scan failed\"}");
    return;
  }
  JsonDocument doc;
  JsonArray arr = doc.to<JsonArray>();
  for (int i = 0; i < n; i++) {
    JsonObject net = arr.add<JsonObject>();
    net["ssid"] = WiFi.SSID(i);
    net["bssid"] = WiFi.BSSIDstr(i); // mesh/repeater networks repeat the SSID
    net["channel"] = WiFi.channel(i);
    net["rssi"] = WiFi.RSSI(i);
    net["secure"] = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
  }
  WiFi.scanDelete();
  String out;
  serializeJson(doc, out);
  server.send(200, "application/json", out);
}

// GET /api/status -- JSON status snapshot, polled by the admin page's JS to
// keep the numbers live without a full page reload.
// For JSON: CP437 glyph bytes (>= 0x80) aren't valid UTF-8.
String asciiOnly(const String &s) {
  String out = s;
  for (size_t i = 0; i < out.length(); i++)
    if ((uint8_t)out[i] >= 0x80) out.setCharAt(i, '?');
  return out;
}

void handleStatus() {
  addSecurityHeaders();
  JsonDocument doc;
  doc["firmwareVersion"] = FIRMWARE_VERSION;
  doc["uptimeSec"] = millis() / 1000;
  doc["secondsSinceLastPush"] = lastDisplayPush == 0 ? -1 : (long)((millis() - lastDisplayPush) / 1000);
  doc["pushStale"] = pushStale;  // over 5 minutes ago: the panel is back on the clock
  doc["freeHeapKB"] = ESP.getFreeHeap() / 1024;
  doc["freePsramKB"] = ESP.getFreePsram() / 1024;
  doc["wifiSsid"] = WiFi.SSID();
  doc["rssi"] = WiFi.RSSI();
  doc["ip"] = WiFi.localIP().toString();
  doc["mac"] = WiFi.macAddress();
  doc["iconShown"] = hasIcon;
  doc["brightness"] = cfgBrightness;
  doc["hostname"] = cfgHostname;
  doc["timezone"] = cfgTzOverrideEnabled ? "manual override" : "auto (IP-geolocation, refreshed daily)";
  doc["tzSource"] = tzSource;               // manual / auto / saved / fallback
  doc["activeTzOffsetSec"] = currentTzOffsetSec();
  doc["tzRule"] = cfgTzRule;
  doc["tzZone"] = cfgTzZone;
  doc["mdns"] = cfgHostname + ".local";
  doc["fatMounted"] = fatMounted;
  doc["signedOta"] = (bool)OTA_SIGNED;
  doc["imagePendingVerify"] = imagePendingVerify;
  // Raw config values (as opposed to the display-formatted "timezone" field
  // above) -- the admin console's Config tab uses these to pre-fill its
  // form on load (see ConfigForm.jsx's one-shot hydration).
  doc["tzOverrideEnabled"] = cfgTzOverrideEnabled;
  // The offset actually in use, so the Config form pre-fills with it (up to
  // 1.3.x this was the compiled-in fallback whenever auto mode was on).
  doc["tzOffsetSec"] = cfgTzOverrideEnabled ? cfgTzOverrideOffsetSec : currentTzOffsetSec();
  doc["nightModeEnabled"] = cfgNightModeEnabled;
  doc["nightBrightness"] = cfgNightBrightness;
  doc["nightStartHour"] = cfgNightStartHour;
  doc["nightEndHour"] = cfgNightEndHour;
  doc["ntpServer"] = cfgNtpServer;
  doc["rareEnabled"] = cfgRare.enabled;
  doc["rareTypes"] = cfgRare.types.c_str();
  doc["rareFirstType"] = cfgRare.firstType;
  doc["rareFirstReg"] = cfgRare.firstReg;
  // panel* are the saved settings (applied at boot); panelWidth/panelHeight
  // are what the panel is running at right now.
  doc["panel"] = mfw::panelSpec(cfgPanel).name;
  doc["panelDriver"] = mfw::panelDriverName(cfgPanelDriver);
  doc["panelDecoder"] = mfw::panelDecoderName(cfgPanelDecoder);
  doc["panelSwapRB"] = cfgPanelSwapRB;
  doc["panelClkPhase"] = cfgPanelClkPhase;
  doc["panelWidth"] = panelW;
  doc["panelHeight"] = panelH;
  doc["rareShowing"] = playlistIndex >= 0 && entryRare(playlist[playlistIndex]);
  // Surfaced in the admin console so the default-credentials warning isn't
  // serial-log-only (see setupServer()'s boot-time log line) -- most people
  // never look at USB serial once a board is deployed, so that log line
  // alone is easy to miss forever.
  doc["usingDefaultAdminCreds"] = usingDefaultCreds();
  doc["wifiConfigured"] = wifiSsid.length() > 0;  // SSID saved on the board (not the password)
  doc["setupHotspot"] = setupApActive ? setupApName : "";
  // The climb/descend glyphs are raw control bytes (0x1E/0x1F) -- mapped
  // back to ASCII here so the admin console doesn't render them as boxes.
  String nowShowing = lineFlightAlt;
  nowShowing.replace(String(GLYPH_CLIMB), "^");
  nowShowing.replace(String(GLYPH_DESCEND), "v");
  doc["nowShowing"] = nowShowing.length() ? asciiOnly(nowShowing) : radarUsable() ? "(radar)" : "(clock)";
  doc["radarContacts"] = radarUsable() ? radarContacts.size() : 0;  // drawn on the idle radar (1.9.0+)
  doc["route"] = lineIata.length() ? asciiOnly(lineIata) : "";
  doc["playlistSize"] = playlistCount;          // aircraft in the last push (1.5.0+)
  doc["playlistIndex"] = playlistIndex;        // which one is on screen, 0-based; -1 = none
  String out;
  serializeJson(doc, out);
  server.send(200, "application/json", out);
}
