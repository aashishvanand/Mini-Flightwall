// First-run WiFi setup: credentials in NVS, a setup hotspot with a captive
// portal, and the panel screen that says how to join it.
//
// One tab of the 03_aircraft_display sketch: the Arduino build joins every
// .ino in this folder after 03_aircraft_display.ino, which holds all includes
// and globals. Pure logic lives in logic.h (host-tested in tests/firmware/).
//
// Flow: a board with no WiFi saved (fresh flash of a release image) starts a
// WPA2 hotspot "MFW-XXXX" whose password is shown on the panel. Joining it
// pops the phone's captive-portal sheet on /setup: pick a network and the
// panel size, set an admin password, save, the board reboots onto that
// network. A board whose
// saved network fails (wrong password, new router) opens the same hotspot
// alongside its reconnect attempts and closes it once it is back online.

#define SETUP_AP_IP IPAddress(192, 168, 4, 1)
#define SETUP_AP_REOPEN_MS (5UL * 60 * 1000)  // WiFi down this long at runtime: reopen the hotspot

// NVS first; secrets.h (if the build has one) seeds it. A seed is applied
// again only when the built-in values change, so a network picked on the
// setup page survives OTA updates, and an edited secrets.h still takes
// effect on the next flash.
void loadCredentials() {
  String builtInSsid = WIFI_SSID;
  if (builtInSsid.length() && builtInSsid != "YOUR_WIFI_SSID") {
    String seed = builtInSsid + "\n" + WIFI_PASSWORD;
    if (prefs.getString("wifiSeed", "") != seed) {
      prefs.putString("wifiSsid", builtInSsid);
      prefs.putString("wifiPass", WIFI_PASSWORD);
      prefs.putString("wifiSeed", seed);
      consoleLog.println("WiFi: saved the network from secrets.h to the board");
    }
  }
  if (strcmp(ADMIN_PASSWORD, "changeme") != 0) {
    String seed = String(ADMIN_USER) + "\n" + ADMIN_PASSWORD;
    if (prefs.getString("adminSeed", "") != seed) {
      prefs.putString("adminUser", ADMIN_USER);
      prefs.putString("adminPass", ADMIN_PASSWORD);
      prefs.putString("adminSeed", seed);
      consoleLog.println("Admin: saved the credentials from secrets.h to the board");
    }
  }
  wifiSsid = prefs.getString("wifiSsid", "");
  wifiPass = prefs.getString("wifiPass", "");
  adminUser = prefs.getString("adminUser", ADMIN_USER);
  adminPass = prefs.getString("adminPass", "changeme");
}

void startSetupAp() {
  if (setupApActive) return;
  // AP+STA, even with no network saved: scanning needs the STA interface,
  // and a saved network keeps being retried behind the hotspot.
  WiFi.mode(WIFI_AP_STA);
  uint8_t mac[6];
  WiFi.macAddress(mac);
  setupApName = mfw::setupApSsid(mac[4], mac[5]).c_str();
  // One password per board, kept across boots, shown on the panel. Only
  // openSetupByButton() changes it.
  setupApPass = prefs.getString("apPass", "");
  if (setupApPass.length() != 8) {
    setupApPass = mfw::makeApPassword([] { return (uint32_t)esp_random(); }).c_str();
    prefs.putString("apPass", setupApPass);
  }
  WiFi.softAPConfig(SETUP_AP_IP, SETUP_AP_IP, IPAddress(255, 255, 255, 0));
  if (!WiFi.softAP(setupApName.c_str(), setupApPass.c_str())) {
    consoleLog.println("Setup hotspot: failed to start");
    return;
  }
  // Every name resolves to the board, which is what makes phones show the
  // captive-portal sheet.
  dnsServer.setErrorReplyCode(DNSReplyCode::NoError);
  dnsServer.start(53, "*", SETUP_AP_IP);
  setupApActive = true;
  consoleLog.printf("Setup hotspot: %s (password on the panel), page at http://192.168.4.1/setup\n", setupApName.c_str());
}

void stopSetupAp() {
  if (!setupApActive) return;
  dnsServer.stop();
  WiFi.softAPdisconnect(true);  // AP off, STA stays
  setupApActive = false;
  setupByButton = false;
  consoleLog.println("Setup hotspot: closed");
}

// BOOT button held: the setup page then takes a new admin login without the old
// one, so the hotspot gets a new password, known only to who can see the panel.
void openSetupByButton() {
  stopSetupAp();
  prefs.remove("apPass");
  startSetupAp();
  setupByButton = true;
  setupByButtonAt = millis();
}

// From loop(), every iteration.
void serviceSetupAp(bool wifiUp) {
  if (setupApActive) dnsServer.processNextRequest();

  if (wifiUp) wifiDownSince = 0;
  else if (wifiDownSince == 0) wifiDownSince = millis() | 1;

  bool phoneOnHotspot = setupApActive && WiFi.softAPgetStationNum() > 0;
  bool buttonWait = setupByButton && millis() - setupByButtonAt < BUTTON_SETUP_MS;
  if (setupApActive && wifiUp && !phoneOnHotspot && !setupRebootAt && !buttonWait) stopSetupAp();
  if (setupByButton && !buttonWait && !phoneOnHotspot) setupByButton = false;
  if (!setupApActive && !wifiUp && wifiSsid.length() && millis() - wifiDownSince >= SETUP_AP_REOPEN_MS) {
    consoleLog.println("WiFi down for 5 minutes -- reopening the setup hotspot");
    startSetupAp();
  }

  // Reconnect attempts scan other channels and drop the phone off the
  // hotspot mid-setup: pause them while one is connected.
  static bool reconnectHeld = false;
  if (phoneOnHotspot != reconnectHeld) {
    reconnectHeld = phoneOnHotspot;
    WiFi.setAutoReconnect(!phoneOnHotspot);
    if (phoneOnHotspot && WiFi.status() != WL_CONNECTED && wifiSsid.length()) WiFi.disconnect(false, false);
  }
}

// The request came in on the hotspot (not the home network).
bool fromSetupAp() {
  return setupApActive && server.client().localIP() == SETUP_AP_IP;
}

// On the hotspot, "/" and any foreign host (captive-portal probes such as
// connectivitycheck.gstatic.com/generate_204 or captive.apple.com) go to
// /setup. Returns true if it sent the redirect.
bool captiveRedirect() {
  if (!fromSetupAp()) return false;
  if (server.hostHeader() == "192.168.4.1" && server.uri() != "/") return false;
  server.sendHeader("Location", "http://192.168.4.1/setup", true);
  server.send(302, "text/plain", "");
  return true;
}

// The setup page sets a new admin login: none is stored yet, or the hotspot was
// opened with the BOOT button (a forgotten login).
bool setupNeedsAdmin() {
  return usingDefaultCreds() || (setupByButton && fromSetupAp());
}

// Plain HTML + /setup.js, nothing from FATFS: the admin console may not be
// deployed yet on a freshly flashed board. The script is a separate file
// because the CSP (addSecurityHeaders()) allows no inline script.
// %NEED_ADMIN% is replaced with 1/0, %PANEL% with the saved panel size, and
// %KEEP_WIFI% with 1 if the network name may stay empty (keeps the saved one).
static const char SETUP_PAGE[] PROGMEM = R"HTML(<!DOCTYPE html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Mini Flightwall setup</title>
<style>
body{font-family:system-ui,-apple-system,sans-serif;margin:0;background:#0f1115;color:#e8e8e8}
main{max-width:420px;margin:0 auto;padding:20px}
h1{font-size:1.3em;margin:0 0 4px}p{color:#a0a0a0;margin:4px 0 16px}
label{display:block;margin:14px 0 4px;font-size:.9em;color:#c0c0c0}
input,select{box-sizing:border-box;width:100%;padding:10px;border-radius:8px;border:1px solid #333;background:#1a1d23;color:#fff;font-size:1em}
button{padding:10px 14px;border-radius:8px;border:0;background:#3ee08a;color:#000;font-size:1em;font-weight:600}
button.sec{background:#2a2e36;color:#e8e8e8;font-weight:400}
#nets{margin:8px 0;border:1px solid #333;border-radius:8px;max-height:220px;overflow:auto}
#nets div{padding:10px;border-bottom:1px solid #222;display:flex;justify-content:space-between;cursor:pointer}
#nets div:last-child{border-bottom:0}#nets small{color:#888}
.err{color:#ff7070;font-size:.85em}#msg{margin-top:16px}h2{font-size:1em;margin:24px 0 0}
</style></head><body><main id="m" data-need-admin="%NEED_ADMIN%" data-panel="%PANEL%" data-keep-wifi="%KEEP_WIFI%">
<h1>Mini Flightwall setup</h1>
<p>Choose the WiFi network the display should join.<span id="keep" hidden> Leave the name empty to keep the current one.</span></p>
<button class="sec" type="button" id="scan">Scan for networks</button>
<div id="nets" hidden></div>
<form id="f">
<label for="ssid">Network name</label><input id="ssid" name="ssid" required maxlength="32" autocomplete="off">
<div class="err" id="e-ssid"></div>
<label for="password">Network password (empty for an open network)</label>
<input id="password" name="password" type="password" maxlength="64" autocomplete="off">
<div class="err" id="e-password"></div>
<label for="panel">LED panel size (width x height in LEDs)</label>
<select id="panel" name="panel"><option>64x64</option><option>64x32</option><option>80x40</option><option>96x48</option></select>
<div class="err" id="e-panel"></div>
<div id="newAdmin" hidden>
<h2>Admin login</h2><p>Needed for settings and firmware updates later.</p>
<label for="adminUser">Admin user name</label><input id="adminUser" name="adminUser" value="admin" maxlength="32">
<div class="err" id="e-adminUser"></div>
<label for="adminPassword">Admin password (at least 8 characters)</label>
<input id="adminPassword" name="adminPassword" type="password" maxlength="64" autocomplete="new-password">
<div class="err" id="e-adminPassword"></div>
<label for="confirm">Admin password again</label><input id="confirm" type="password" maxlength="64" autocomplete="new-password">
</div>
<div id="curAdmin" hidden>
<label for="currentPassword">Current admin password</label>
<input id="currentPassword" name="currentPassword" type="password" maxlength="64" autocomplete="current-password">
<div class="err" id="e-currentPassword"></div>
</div>
<p></p><button type="submit" id="save">Save and connect</button>
</form>
<div id="msg"></div>
</main><script src="/setup.js"></script></body></html>)HTML";

static const char SETUP_JS[] PROGMEM = R"JS(
const needAdmin=document.getElementById('m').dataset.needAdmin==='1';
const $=id=>document.getElementById(id);
$('panel').value=document.getElementById('m').dataset.panel;
if($('m').dataset.keepWifi==='1'){$('ssid').required=false;$('keep').hidden=false;}
$(needAdmin?'newAdmin':'curAdmin').hidden=false;
$(needAdmin?'adminPassword':'currentPassword').required=true;
function scan(){
  $('scan').disabled=true;$('scan').textContent='Scanning...';
  fetch('/api/wifi/scan').then(r=>r.json()).then(list=>{
    const seen=new Set(),box=$('nets');box.textContent='';
    list.sort((a,b)=>b.rssi-a.rssi).forEach(n=>{
      if(!n.ssid||seen.has(n.ssid))return;seen.add(n.ssid);
      const d=document.createElement('div'),s=document.createElement('span'),m=document.createElement('small');
      s.textContent=n.ssid;m.textContent=(n.secure?'locked ':'open ')+n.rssi+' dBm';
      d.append(s,m);d.onclick=()=>{$('ssid').value=n.ssid;$('password').focus();};box.append(d);
    });
    box.hidden=!seen.size;
  }).catch(()=>{}).finally(()=>{$('scan').disabled=false;$('scan').textContent='Scan again';});
}
$('scan').onclick=scan;scan();
$('f').onsubmit=e=>{
  e.preventDefault();
  document.querySelectorAll('.err').forEach(x=>x.textContent='');
  if(needAdmin&&$('adminPassword').value!==$('confirm').value){$('e-adminPassword').textContent='The two passwords differ';return;}
  $('save').disabled=true;
  fetch('/api/setup',{method:'POST',body:new URLSearchParams(new FormData($('f')))})
  .then(r=>r.json().then(b=>({ok:r.ok,b})))
  .then(({ok,b})=>{
    if(ok){$('f').hidden=true;$('scan').hidden=true;$('nets').hidden=true;
      $('msg').textContent='Saved. The display is restarting and joining "'+b.ssid+'". Reconnect this phone to your own WiFi, then open http://'+b.hostname+'.local/ (the panel also shows its address). If the password was wrong, this hotspot comes back in about a minute.';return;}
    for(const k in (b.errors||{})){const el=$('e-'+k);if(el)el.textContent=b.errors[k];}
    if(b.error)$('msg').textContent=b.error;
    $('save').disabled=false;
  }).catch(()=>{$('msg').textContent='The display did not answer. Check this phone is still on the setup hotspot.';$('save').disabled=false;});
};
)JS";

void handleSetupPage() {
  addSecurityHeaders();
  if (!fromSetupAp()) {
    // On the home network the admin console's System tab changes WiFi.
    server.sendHeader("Location", "/", true);
    server.send(302, "text/plain", "");
    return;
  }
  String page = FPSTR(SETUP_PAGE);
  page.replace("%NEED_ADMIN%", setupNeedsAdmin() ? "1" : "0");
  page.replace("%KEEP_WIFI%", setupNeedsAdmin() && wifiSsid.length() ? "1" : "0");
  page.replace("%PANEL%", mfw::panelSpec(cfgPanel).name);
  server.send(200, "text/html", page);
}

void handleSetupJs() {
  addSecurityHeaders();
  server.send_P(200, "application/javascript", SETUP_JS);
}

// Length-independent compare for the current-password check.
bool sameSecret(const String &a, const String &b) {
  size_t n = max(a.length(), b.length());
  uint8_t diff = a.length() != b.length();
  for (size_t i = 0; i < n; i++)
    diff |= (uint8_t)(i < a.length() ? a[i] : 0) ^ (uint8_t)(i < b.length() ? b[i] : 0);
  return diff == 0;
}

// Stores the admin login. False if the board couldn't; the old one is then kept.
bool saveAdminLogin(const String &user, const String &pass) {
  String oldUser = prefs.getString("adminUser", ADMIN_USER);
  if (user != oldUser && !prefs.putString("adminUser", user)) return false;
  if (prefs.putString("adminPass", pass)) return true;
  if (user != oldUser) prefs.putString("adminUser", oldUser);
  return false;
}

// Between a setup save and its reboot, nothing may replace the login it stored.
// Returns true if it refused the request.
bool setupSaved() {
  if (!setupRebootAt) return false;
  server.send(409, "application/json", "{\"error\":\"new settings were just saved, the board is restarting\"}");
  return true;
}

// POST /api/setup (form-encoded): ssid, password, optional panel ("64x32"
// etc., applied by the reboot), and adminUser/adminPassword (required while
// no admin password is set, or after opening the hotspot with the BOOT button;
// ssid may then be empty, to keep the saved network). From the setup hotspot a board
// that already has an admin password also needs currentPassword; from the
// home network it needs the admin login (requireAuth()). Saves, answers,
// then reboots onto the new network.
void handleSetupSave() {
  addSecurityHeaders();
  bool needAdmin = setupNeedsAdmin();
  if (fromSetupAp()) {
    if (!originAllowed()) {
      server.send(403, "application/json", "{\"error\":\"cross-origin request rejected\"}");
      return;
    }
    if (!needAdmin && !sameSecret(server.arg("currentPassword"), adminPass)) {
      delay(1000);  // slows guessing; the hotspot itself needs the panel's password
      server.send(422, "application/json", "{\"ok\":false,\"errors\":{\"currentPassword\":\"wrong password\"}}");
      return;
    }
  } else if (!requireAuth()) {
    return;
  }
  if (setupSaved()) return;

  String ssid = server.arg("ssid");
  String password = server.arg("password");
  ssid.trim();  // only what was typed: a saved name may have spaces around it
  if (needAdmin && ssid.isEmpty() && wifiSsid.length()) {
    ssid = wifiSsid;
    password = wifiPass;
  }
  String user = server.arg("adminUser");
  String newPass = server.arg("adminPassword");
  user.trim();
  auto errors = mfw::validateSetup(ssid.c_str(), password.c_str(), user.c_str(), newPass.c_str(), needAdmin);
  mfw::PanelSize panel = cfgPanel;
  if (server.hasArg("panel") && !mfw::parsePanelSize(server.arg("panel").c_str(), &panel))
    errors.push_back({"panel", "64x64, 64x32, 80x40 or 96x48"});
  JsonDocument doc;
  if (!errors.empty()) {
    doc["ok"] = false;
    JsonObject e = doc["errors"].to<JsonObject>();
    for (auto &kv : errors) e[kv.first.c_str()] = kv.second.c_str();
    String out;
    serializeJson(doc, out);
    server.send(422, "application/json", out);
    return;
  }

  if (newPass.length() && !saveAdminLogin(user, newPass)) {
    server.send(500, "application/json", "{\"error\":\"the board could not store the login; nothing was changed\"}");
    return;
  }
  prefs.putString("wifiSsid", ssid);
  prefs.putString("wifiPass", password);
  if (server.hasArg("panel")) prefs.putString("panel", mfw::panelSpec(panel).name);
  consoleLog.printf("Setup: saved network \"%s\"%s -- rebooting\n", ssid.c_str(), newPass.length() ? " and admin login" : "");

  doc["ok"] = true;
  doc["ssid"] = ssid;
  doc["hostname"] = cfgHostname;
  String out;
  serializeJson(doc, out);
  server.send(200, "application/json", out);
  setupRebootAt = millis() + 2000;  // let the page show its message first
}

// The panel while the hotspot is up and the board is offline.
static void drawSetupLine(int y, const String &text, uint16_t color) {
  // Centered. "192.168.4.1" is 66px; at x = -1 on a 64px panel only the
  // blank edge columns of its two '1's fall off, so it still reads whole.
  canvas->setTextColor(color);
  canvas->setCursor((panelW - (int)text.length() * 6) / 2, y);
  canvas->print(text);
}

void drawSetupScreen() {
  const uint16_t label = RGB565(0xA0, 0xA0, 0xA0);
  canvas->fillScreen(0);
  canvas->setTextWrap(false);
  canvas->setTextSize(1);
  if (panelH >= 64) {
    drawSetupLine(0, "WIFI SETUP", COLOR_DESCEND);
    drawSetupLine(11, "Join:", label);
    drawSetupLine(19, setupApName, 0xFFFF);
    drawSetupLine(30, "Password:", label);
    drawSetupLine(38, setupApPass, COLOR_CLIMB);
    drawSetupLine(49, "then open", label);
    drawSetupLine(57, "192.168.4.1", 0xFFFF);
  } else {
    // 32-48 rows: name, password (green), address.
    int gap = (panelH - 4 * 8) / 5;
    drawSetupLine(gap, "WIFI SETUP", COLOR_DESCEND);
    drawSetupLine(2 * gap + 8, setupApName, 0xFFFF);
    drawSetupLine(3 * gap + 16, setupApPass, COLOR_CLIMB);
    drawSetupLine(4 * gap + 24, "192.168.4.1", label);
  }
}
