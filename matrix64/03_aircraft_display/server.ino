// Auth/Origin checks, /api/config, /api/reboot and the route table (setupServer).
//
// One tab of the 03_aircraft_display sketch: the Arduino build joins every
// .ino in this folder after 03_aircraft_display.ino, which holds all includes
// and globals. Pure logic lives in logic.h (host-tested in tests/firmware/).

// Gates POST /api/config, POST /api/reboot, GET /api/wifi/scan, and (via the
// two-phase check in handleOtaData(), since it's an upload) POST /api/ota.
// Every other endpoint on this board stays unauthenticated -- see
// secrets.h.example and the README for why specifically these. Reboot and
// WiFi-scan were added to this list alongside config/OTA because, unlike
// /api/display or /api/clear (worst case: a wrong flight number shows),
// leaving them open is a free, repeatable denial-of-service for anyone on
// the LAN (reboot knocks the panel offline; scan blocks loop() for ~1-2s
// each call). server.requestAuthentication() sends a real 401
// with WWW-Authenticate: Basic, which makes the browser show its native
// credential prompt (this works for a fetch()-initiated request too, not
// just a page navigation) and then cache the credentials for the origin,
// not just this one handler's response.
//
// That last part is also exactly the CSRF exposure worth guarding against
// here: once a browser has cached Basic Auth credentials for this origin,
// it attaches them automatically to *any* request to that origin --
// including one triggered by a form or fetch() on a completely different
// page the admin happens to have open at the same time. A cross-origin
// request can't forge the Origin header itself (the browser sets it, not
// the page's JS), so rejecting a mismatch here blocks that case without
// needing a CSRF token. A same-origin browser request always sends a
// matching Origin (or none, for older/simple requests, which this doesn't
// penalize), and script/CLI clients (curl, deploy_web.py) typically send no
// Origin at all -- so absence is allowed through; only a *mismatched*
// Origin is treated as suspicious.
// Cross-origin check shared by requireAuth() and the multipart upload
// handlers (which can't use requireAuth() mid-parse): a present Origin must
// be this board's own.
bool originAllowed() {
  if (!server.hasHeader("Origin")) return true;
  String origin = server.header("Origin");
  return origin == "http://" + server.hostHeader();
}

// Writes are refused outright while the compiled-in default password is in
// use -- "anyone who knows the default can flash firmware" isn't a state to
// run in. The setup page sets one (the panel itself still works without).
bool usingDefaultCreds() {
  return adminPass.isEmpty() || adminPass == "changeme";
}

bool requireAuth(bool isWrite) {
  if (!originAllowed()) {
    server.send(403, "application/json", "{\"error\":\"cross-origin request rejected\"}");
    return false;
  }
  if (isWrite && usingDefaultCreds()) {
    server.send(403, "application/json", "{\"error\":\"set an admin password first: hold the BOOT button for 10 seconds and join the hotspot the panel shows -- writes are disabled until one is set\"}");
    return false;
  }
  if (!server.authenticate(adminUser.c_str(), adminPass.c_str())) {
    server.requestAuthentication();
    return false;
  }
  return true;
}

// POST /api/config -- standard HTML form post (application/x-www-form-urlencoded),
// not JSON, since it's submitted by the plain <form> in handleAdmin() above.
// Persists to NVS via Preferences; brightness and night-mode settings apply
// immediately (via applyBrightnessForTime() at the end, not a direct
// setBrightness8() call here -- see that function's comment for why: a
// direct call would ignore whether it's currently inside the night window),
// hostname, a newly-enabled/changed TZ override, and the NTP server all
// need a reboot (WiFi.setHostname() only takes effect before WiFi.begin(),
// and re-running configTime() live is more moving parts than just asking
// for a reboot, same UX as hostname).
void handleConfig() {
  addSecurityHeaders();
  if (!requireAuth()) return;

  mfw::ConfigState cur;
  cur.hostname = cfgHostname.c_str();
  cur.brightness = cfgBrightness;
  cur.tzOverride = cfgTzOverrideEnabled;
  cur.tzOffsetSec = cfgTzOverrideOffsetSec;
  cur.tzRule = cfgTzRule.c_str();
  cur.tzZone = cfgTzZone.c_str();
  cur.nightMode = cfgNightModeEnabled;
  cur.nightBrightness = cfgNightBrightness;
  cur.nightStart = cfgNightStartHour;
  cur.nightEnd = cfgNightEndHour;
  cur.ntpServer = cfgNtpServer.c_str();
  cur.rare = cfgRare;
  cur.panel = cfgPanel;
  cur.panelDriver = cfgPanelDriver;
  cur.panelDecoder = cfgPanelDecoder;
  cur.panelSwapRB = cfgPanelSwapRB;
  cur.panelClkPhase = cfgPanelClkPhase;

  mfw::ConfigResult r = mfw::applyConfigUpdate(
    [](const char *key, std::string *value) {
      if (!server.hasArg(key)) return false;
      String v = server.arg(key);
      v.trim();
      *value = v.c_str();
      return true;
    },
    cur);

  JsonDocument doc;
  if (!r.errors.empty()) {
    doc["ok"] = false;
    JsonObject errors = doc["errors"].to<JsonObject>();
    for (auto &e : r.errors) errors[e.first.c_str()] = e.second.c_str();
    String out;
    serializeJson(doc, out);
    server.send(422, "application/json", out);
    return;
  }

  const mfw::ConfigState &n = r.updated;
  if (n.hostname != cur.hostname) { cfgHostname = n.hostname.c_str(); prefs.putString("hostname", cfgHostname); }
  if (n.brightness != cur.brightness) { cfgBrightness = n.brightness; prefs.putUChar("brightness", cfgBrightness); }
  if (n.tzOverride != cur.tzOverride) { cfgTzOverrideEnabled = n.tzOverride; prefs.putBool("tzOverride", n.tzOverride); }
  if (n.tzOffsetSec != cur.tzOffsetSec) { cfgTzOverrideOffsetSec = n.tzOffsetSec; prefs.putLong("tzOffsetSec", n.tzOffsetSec); }
  if (n.tzRule != cur.tzRule) { cfgTzRule = n.tzRule.c_str(); prefs.putString("tzRule", cfgTzRule); }
  if (n.tzZone != cur.tzZone) { cfgTzZone = n.tzZone.c_str(); prefs.putString("tzZone", cfgTzZone); }
  // Which offset the rule and zone belong to, see loadConfig().
  if (prefs.getLong("tzRuleFor", LONG_MIN) != n.tzOffsetSec) prefs.putLong("tzRuleFor", n.tzOffsetSec);
  if (n.nightMode != cur.nightMode) { cfgNightModeEnabled = n.nightMode; prefs.putBool("nightEnabled", n.nightMode); }
  if (n.nightBrightness != cur.nightBrightness) { cfgNightBrightness = n.nightBrightness; prefs.putUChar("nightBright", cfgNightBrightness); }
  if (n.nightStart != cur.nightStart) { cfgNightStartHour = n.nightStart; prefs.putUChar("nightStart", cfgNightStartHour); }
  if (n.nightEnd != cur.nightEnd) { cfgNightEndHour = n.nightEnd; prefs.putUChar("nightEnd", cfgNightEndHour); }
  if (n.ntpServer != cur.ntpServer) { cfgNtpServer = n.ntpServer.c_str(); prefs.putString("ntpServer", cfgNtpServer); }
  if (n.rare.enabled != cur.rare.enabled) prefs.putBool("rareOn", n.rare.enabled);
  if (n.rare.types != cur.rare.types) prefs.putString("rareTypes", n.rare.types.c_str());
  if (n.rare.firstType != cur.rare.firstType) prefs.putBool("rareNewType", n.rare.firstType);
  if (n.rare.firstReg != cur.rare.firstReg) prefs.putBool("rareNewReg", n.rare.firstReg);
  cfgRare = n.rare;
  // Panel settings are saved now and used by setupMatrix() on the next boot;
  // until then the panel keeps running as it started (panelW/panelH).
  if (n.panel != cur.panel) prefs.putString("panel", mfw::panelSpec(n.panel).name);
  if (n.panelDriver != cur.panelDriver) prefs.putString("panelDriver", mfw::panelDriverName(n.panelDriver));
  if (n.panelDecoder != cur.panelDecoder) prefs.putString("panelDecoder", mfw::panelDecoderName(n.panelDecoder));
  if (n.panelSwapRB != cur.panelSwapRB) prefs.putBool("panelSwapRB", n.panelSwapRB);
  if (n.panelClkPhase != cur.panelClkPhase) prefs.putBool("panelClkPhase", n.panelClkPhase);
  cfgPanel = n.panel;
  cfgPanelDriver = n.panelDriver;
  cfgPanelDecoder = n.panelDecoder;
  cfgPanelSwapRB = n.panelSwapRB;
  cfgPanelClkPhase = n.panelClkPhase;

  applyBrightnessForTime(); // pick up any brightness/night-mode change immediately, night-window-aware

  doc["ok"] = true;
  doc["rebootRequired"] = r.rebootRequired; // hostname, timezone override, NTP server and panel apply on reboot
  String out;
  serializeJson(doc, out);
  server.send(200, "application/json", out);
}

// POST /api/login (form-encoded currentPassword, adminUser, adminPassword):
// changes the admin login, effective at once. The current password is asked for
// again on top of the Basic Auth login, which a browser keeps sending by itself.
void handleLoginSave() {
  addSecurityHeaders();
  if (!requireAuth()) return;
  if (setupSaved()) return;
  String user = server.arg("adminUser");
  String pass = server.arg("adminPassword");
  user.trim();
  JsonDocument doc;
  JsonObject errors = doc["errors"].to<JsonObject>();
  if (!sameSecret(server.arg("currentPassword"), adminPass)) {
    delay(1000);  // slows guessing
    errors["currentPassword"] = "wrong password";
  }
  if (!mfw::isValidAdminUser(user.c_str())) errors["adminUser"] = "1-32 characters, no spaces or ':'";
  if (!mfw::isValidAdminPassword(pass.c_str())) errors["adminPassword"] = "8-64 characters, not 'changeme'";
  bool ok = errors.size() == 0;
  if (ok) {
    doc.remove("errors");
    if (!saveAdminLogin(user, pass)) {
      server.send(500, "application/json", "{\"error\":\"the board could not store the new login; the old one still applies\"}");
      return;
    }
    adminUser = user;
    adminPass = pass;
    consoleLog.println("Admin: login changed from the admin console");
  }
  doc["ok"] = ok;
  String out;
  serializeJson(doc, out);
  server.send(ok ? 200 : 422, "application/json", out);
}

void handleReboot() {
  addSecurityHeaders();
  if (!requireAuth()) return;
  server.send(200, "text/plain", "Rebooting...");
  delay(200); // let the response actually flush before the restart
  ESP.restart();
}

void setupServer() {
  if (usingDefaultCreds()) {
    consoleLog.println("WARNING: no admin password set -- config, OTA, reboot and web deploys are DISABLED "
                        "until one is set on the setup page (or ADMIN_PASSWORD in secrets.h).");
  }
  // Origin must be collected explicitly for originAllowed() to see it.
  static const char *headerKeys[] = {"Origin"};
  server.collectHeaders(headerKeys, 1);
  server.on("/", HTTP_GET, handleWebStatic);
  server.on("/api/config", HTTP_POST, handleConfig);
  server.on("/api/login", HTTP_POST, handleLoginSave);
  server.on("/api/reboot", HTTP_POST, handleReboot);
  server.on("/api/status", HTTP_GET, handleStatus);
  server.on("/api/log", HTTP_GET, handleLog);
  server.on("/api/ota", HTTP_POST, handleOtaDone, handleOtaData);
  server.on("/api/web/clear", HTTP_POST, handleWebClear);
  server.on("/api/web/upload", HTTP_POST, handleWebUploadDone, handleWebUploadData);
  server.on("/api/web/commit", HTTP_POST, handleWebCommit);
  server.on("/api/fat/format", HTTP_POST, handleFatFormat);
  server.on("/api/wifi/scan", HTTP_GET, handleWifiScan);
  server.on("/setup", HTTP_GET, handleSetupPage);
  server.on("/setup.js", HTTP_GET, handleSetupJs);
  server.on("/api/setup", HTTP_POST, handleSetupSave);
  server.on("/api/display", HTTP_POST, handleDisplay);
  server.on("/api/clear", HTTP_POST, handleClear);
  server.on("/api/history", HTTP_GET, handleHistory);
  server.on("/api/history/clear", HTTP_POST, handleHistoryClear);
  server.on("/debug/screenshot.bmp", HTTP_GET, handleScreenshot);
  // Everything else (the SPA's hashed JS/CSS bundle under /assets/, any
  // future static file) falls through to the same FATFS-backed handler.
  server.onNotFound(handleWebStatic);
  server.begin();
}
