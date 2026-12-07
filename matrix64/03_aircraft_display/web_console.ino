// Admin console static files from FATFS, staged web deploy (/api/web/*) and /api/fat/format.
//
// One tab of the 03_aircraft_display sketch: the Arduino build joins every
// .ino in this folder after 03_aircraft_display.ino, which holds all includes
// and globals. Pure logic lives in logic.h (host-tested in tests/firmware/).

// ---- Admin console static assets (React/MUI SPA, built separately under
// web/ and pushed to the board with tools/deploy_web.py) ----
//
// Unlike v1/v2 (a template string baked into the firmware image), the
// admin console now lives as pre-gzipped static files on the FATFS
// partition under /web/ (see setupFatFS() -- this partition has no
// DMA-unsafe window, so it's safe to read on every request even while the
// display is running). Keeping the UI off the firmware image means it can
// be redeployed without a full OTA reflash, and there's no meaningful
// firmware-size budget concern with 22MB of FATFS to work with.
//
// Every request this handler serves is looked up as its own path with a
// literal ".gz" suffix on FATFS (deploy_web.py gzips the whole build
// output before uploading) -- e.g. GET / -> /web/index.html.gz,
// GET /assets/index-XYZ.js -> /web/assets/index-XYZ.js.gz. There's no SPA
// client-side routing to fall back to index.html for: this is a single
// page with no route changes, so a missing file is just a 404.
const char *mimeTypeFor(const String &path) {
  if (path.endsWith(".html")) return "text/html";
  if (path.endsWith(".js")) return "application/javascript";
  if (path.endsWith(".css")) return "text/css";
  if (path.endsWith(".svg")) return "image/svg+xml";
  if (path.endsWith(".png")) return "image/png";
  if (path.endsWith(".ico")) return "image/x-icon";
  if (path.endsWith(".woff2")) return "font/woff2";
  if (path.endsWith(".json")) return "application/json";
  // Deliberately not "application/octet-stream": _streamFileCore() (the
  // ESP32 WebServer core) skips the Content-Encoding: gzip header for that
  // exact content type, and every file this handler serves is gzipped on
  // disk -- an unmapped extension falling back to octet-stream would be
  // served as raw gzip bytes with no header saying so, which the browser
  // can't render. "text/plain" keeps the gzip header without needing a
  // real guess at the type.
  return "text/plain";
}

// Sent on every response: the admin console is same-origin only, never
// framed, and nothing may be content-sniffed. MUI/emotion injects <style>
// tags at runtime, hence 'unsafe-inline' for styles (scripts stay 'self').
// These headers don't change the LAN-only boundary: Basic Auth and every
// API call are plaintext HTTP, so never port-forward this board.
void addSecurityHeaders() {
  server.sendHeader("X-Content-Type-Options", "nosniff");
  server.sendHeader("X-Frame-Options", "DENY");
  server.sendHeader("Referrer-Policy", "no-referrer");
  server.sendHeader("Content-Security-Policy",
                    "default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline'; "
                    "img-src 'self' data: blob:; connect-src 'self'; frame-ancestors 'none'; "
                    "base-uri 'none'; form-action 'self'");
}

void handleWebStatic() {
  addSecurityHeaders();
  if (captiveRedirect()) return;  // setup hotspot: every page leads to /setup
  String path = server.uri();
  if (path == "/") path = "/index.html";
  String fatPath = "/web" + path + ".gz";

  if (!FFat.exists(fatPath)) {
    server.send(404, "text/plain", "not found -- has the admin console been deployed? see tools/deploy_web.py");
    return;
  }

  File f = FFat.open(fatPath, FILE_READ);
  if (!f) {
    // FFat.exists() said yes, but the open still failed (e.g. a zero-length
    // file left behind by a deploy that was interrupted mid-upload) --
    // don't hand a File in an unknown state to streamFile().
    server.send(500, "text/plain", "failed to open " + fatPath);
    return;
  }
  // streamFile() (WebServer.cpp's _streamFileCore()) already adds
  // Content-Encoding: gzip itself whenever the File's name ends in ".gz"
  // and the given contentType isn't gzip/octet-stream -- which is every
  // request this handler serves. Don't also sendHeader() it here: headers
  // aren't deduped, so the response would carry "gzip, gzip" and the
  // browser would fail to decode it (ERR_CONTENT_DECODING_FAILED).
  // mimeTypeFor() is passed the un-suffixed `path`, not `fatPath`, so the
  // Content-Type itself still comes out correct (e.g. "application/javascript").
  server.streamFile(f, mimeTypeFor(path));
  f.close();
}

// Recursively deletes everything under dirPath (FATFS has real
// subdirectories, unlike SPIFFS, so this has to recurse rather than just
// listing one level -- web/assets/ is one level deep in practice, but this
// doesn't assume that). Collects paths up front rather than deleting while
// the directory handle from openNextFile() is still walking it: removing an
// entry mid-iteration can skip the next one or corrupt the FAT directory
// cursor.
//
// The 64/16 arrays cap how much one pass can hold (kept small deliberately
// -- each stack frame here is ~1.3KB against the ~8KB loop-task stack). If
// a directory has
// more entries than that, this recurses on itself to sweep the remainder
// instead of silently leaving them behind.
void deleteRecursive(const String &dirPath) {
  File dir = FFat.open(dirPath);
  if (!dir || !dir.isDirectory()) return;

  String files[64];
  String dirs[16];
  int nFiles = 0, nDirs = 0;
  bool truncated = false;

  File f = dir.openNextFile();
  while (f) {
    if (f.isDirectory()) {
      if (nDirs < 16) dirs[nDirs++] = String(f.path());
      else truncated = true;
    } else {
      if (nFiles < 64) files[nFiles++] = String(f.path());
      else truncated = true;
    }
    f = dir.openNextFile();
  }
  dir.close();

  for (int i = 0; i < nFiles; i++) FFat.remove(files[i]);
  for (int i = 0; i < nDirs; i++) {
    deleteRecursive(dirs[i]);
    FFat.rmdir(dirs[i]);
  }

  // Only recurse if this pass actually made progress -- otherwise a
  // FFat.remove() that keeps failing on the same entries would recurse
  // forever (the watchdog would eventually catch it, but there's no reason
  // to rely on that).
  if (truncated && nFiles > 0) deleteRecursive(dirPath);
}

void handleWebClear() {
  addSecurityHeaders();
  if (!requireAuth()) return;
  if (!fatMounted) { server.send(503, "application/json", "{\"ok\":false,\"error\":\"FATFS not mounted\"}"); return; }
  deleteRecursive(WEB_STAGING);
  FFat.rmdir(WEB_STAGING);
  FFat.mkdir(WEB_STAGING);
  server.send(200, "application/json", "{\"ok\":true,\"staging\":\"" WEB_STAGING "\"}");
}

// POST /api/web/commit -- make the staged build live.
void handleWebCommit() {
  addSecurityHeaders();
  if (!requireAuth()) return;
  if (!FFat.exists(WEB_STAGING "/index.html.gz")) {
    server.send(409, "application/json", "{\"ok\":false,\"error\":\"nothing staged (no index.html.gz in " WEB_STAGING ")\"}");
    return;
  }
  deleteRecursive(WEB_PREVIOUS);
  FFat.rmdir(WEB_PREVIOUS);
  bool hadLive = FFat.exists(WEB_LIVE);
  if (hadLive && !FFat.rename(WEB_LIVE, WEB_PREVIOUS)) {
    server.send(500, "application/json", "{\"ok\":false,\"error\":\"could not move the live build aside\"}");
    return;
  }
  if (!FFat.rename(WEB_STAGING, WEB_LIVE)) {
    if (hadLive) FFat.rename(WEB_PREVIOUS, WEB_LIVE); // put the old build back
    server.send(500, "application/json", "{\"ok\":false,\"error\":\"could not activate the staged build\"}");
    return;
  }
  deleteRecursive(WEB_PREVIOUS);
  FFat.rmdir(WEB_PREVIOUS);
  consoleLog.println("Web: staged admin console committed");
  server.send(200, "application/json", "{\"ok\":true}");
}

void webUploadFail(const String &msg) {
  if (webUploadError.length() == 0) webUploadError = msg;
  if (webUploadFile) webUploadFile.close();
  if (webUploadPath.length() && FFat.exists(webUploadPath)) FFat.remove(webUploadPath); // no partial files
}

// POST /api/web/upload (multipart, field "file", uploaded with its filename
// set to the relative target path, e.g. "assets/index-XYZ.js.gz") -- one
// file of deploy_web.py's staged deploy, written under /web.next/.
void handleWebUploadData() {
  HTTPUpload &upload = server.upload();

  if (upload.status == UPLOAD_FILE_START) {
    webUploadStarted = true;
    webUploadError = "";
    webUploadPath = "";
    webUploadBytes = 0;
    webUploadForbidden = !originAllowed() || usingDefaultCreds();
    webUploadUnauthorized = !webUploadForbidden && !server.authenticate(adminUser.c_str(), adminPass.c_str());
    if (webUploadForbidden || webUploadUnauthorized) return;
    if (!fatMounted) { webUploadError = "FATFS not mounted"; return; }

    // Relative path, safe characters, no dot segments, .gz only.
    if (!mfw::isSafeWebPath(upload.filename.c_str())) {
      webUploadError = "invalid path";
      return;
    }
    if (FFat.totalBytes() - FFat.usedBytes() < WEB_MIN_FREE_BYTES) {
      webUploadError = "FATFS is full";
      return;
    }
    String path = String(WEB_STAGING "/") + upload.filename;
    // mkdir one level at a time -- FFat.mkdir() doesn't create parents.
    int from = strlen(WEB_STAGING) + 1;
    while (true) {
      int slash = path.indexOf('/', from);
      if (slash < 0) break;
      String prefix = path.substring(0, slash);
      if (!FFat.exists(prefix)) FFat.mkdir(prefix);
      from = slash + 1;
    }
    webUploadFile = FFat.open(path, FILE_WRITE);
    if (!webUploadFile) { webUploadError = "failed to open " + path; return; }
    webUploadPath = path;

  } else if (upload.status == UPLOAD_FILE_WRITE) {
    esp_task_wdt_reset();
    if (!webUploadFile || webUploadError.length()) return;
    webUploadBytes += upload.currentSize;
    if (webUploadBytes > WEB_MAX_FILE_BYTES) { webUploadFail("file too large"); return; }
    if (webUploadFile.write(upload.buf, upload.currentSize) != upload.currentSize) webUploadFail("short write (FATFS full?)");

  } else if (upload.status == UPLOAD_FILE_END) {
    if (webUploadFile) {
      webUploadFile.close();
      File check = FFat.open(webUploadPath, FILE_READ);
      size_t onDisk = check ? check.size() : 0;
      if (check) check.close();
      if (onDisk != webUploadBytes) webUploadFail("size mismatch after write");
    }

  } else if (upload.status == UPLOAD_FILE_ABORTED) {
    webUploadFail("upload aborted");
  }
}

void handleWebUploadDone() {
  addSecurityHeaders();
  bool started = webUploadStarted, forbidden = webUploadForbidden, unauthorized = webUploadUnauthorized;
  String err = webUploadError;
  webUploadStarted = webUploadForbidden = webUploadUnauthorized = false;
  webUploadError = "";
  if (!started) {
    if (requireAuth()) server.send(400, "application/json", "{\"ok\":false,\"error\":\"no file received\"}");
  } else if (forbidden) {
    server.send(403, "application/json", "{\"ok\":false,\"error\":\"forbidden (cross-origin request or default admin credentials)\"}");
  } else if (unauthorized) {
    server.requestAuthentication();
  } else if (err.length()) {
    server.send(400, "application/json", "{\"ok\":false,\"error\":\"" + err + "\"}");
  } else {
    server.send(200, "application/json", "{\"ok\":true,\"bytes\":" + String((unsigned long)webUploadBytes) + "}");
  }
}

// POST /api/fat/format -- the deliberate recovery path for a FATFS that no
// longer mounts (setupFatFS() never formats a previously working partition
// on its own). Erases the admin console; redeploy it with deploy_web.py.
void handleFatFormat() {
  addSecurityHeaders();
  if (!requireAuth()) return;
  FFat.end();
  bool ok = FFat.format() && FFat.begin(false);
  fatMounted = ok;
  consoleLog.printf("FATFS: format by admin request %s\n", ok ? "succeeded" : "FAILED");
  server.send(ok ? 200 : 500, "application/json", ok ? "{\"ok\":true}" : "{\"ok\":false,\"error\":\"format failed\"}");
}
