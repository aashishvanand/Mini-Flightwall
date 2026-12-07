// POST /api/ota: authenticated, optionally signed firmware upload with a downgrade guard.
//
// One tab of the 03_aircraft_display sketch: the Arduino build joins every
// .ino in this folder after 03_aircraft_display.ino, which holds all includes
// and globals. Pure logic lives in logic.h (host-tested in tests/firmware/).

// Version/offset/NTP/hostname parsing lives in logic.h (host-tested in
// tests/firmware/); these wrappers just adapt Arduino Strings.
bool isVersionOlder(const String &candidate, const String &current) {
  return mfw::isVersionOlder(candidate.c_str(), current.c_str());
}

// POST /api/ota (multipart/form-data, one file field: a compiled .bin from
// Arduino IDE's Sketch > Export Compiled Binary, or `arduino-cli compile
// --output-dir`) -- flashes it to the inactive ota_0/ota_1 app slot (see
// README "Arduino IDE setup" for the 32MB partition scheme this needs) and
// reboots into it on success. Gated by requireAuth() (see above) -- the
// one endpoint on this board where "anyone on the LAN can hit it" was
// judged too risky even under this project's usual no-auth convention (a
// bad /api/display push shows a wrong flight number; a bad /api/ota push
// replaces the firmware).

void resetOtaState() {
  otaUploadSeen = false;
  otaFlashComplete = false;
  otaHasError = false;
  otaUnauthorized = false;
  otaForbidden = false;
  otaForbiddenReason = "";
  otaDowngradeBlocked = false;
  otaErrorMessage = "";
}

bool originAllowed();
bool usingDefaultCreds();

void handleOtaData() {
  HTTPUpload &upload = server.upload();

  if (upload.status == UPLOAD_FILE_START) {
    resetOtaState();
    otaUploadSeen = true;
    if (!originAllowed()) {
      otaForbidden = true;
      otaForbiddenReason = "cross-origin request rejected";
    } else if (usingDefaultCreds()) {
      otaForbidden = true;
      otaForbiddenReason = "set an admin password first (setup page, or ADMIN_PASSWORD in secrets.h) -- writes are disabled until one is set";
    } else if (!server.authenticate(adminUser.c_str(), adminPass.c_str())) {
      otaUnauthorized = true;
    }
    if (otaForbidden || otaUnauthorized) {
      otaHasError = true; // also short-circuits the WRITE/END branches below
      consoleLog.printf("OTA: rejected (%s)\n", otaForbidden ? otaForbiddenReason.c_str() : "bad or missing credentials");
      return;
    }

    // Downgrade guard: FirmwareUpdate.jsx sends the .bin's declared version
    // as a "version" field before the file part. Missing/unparseable doesn't
    // block; a strictly older version does unless confirmDowngrade=1. A
    // convenience guard against a stale .bin, not a security boundary.
    String declaredVersion = server.arg("version");
    bool confirmDowngrade = server.arg("confirmDowngrade") == "1";
    if (declaredVersion.length() && isVersionOlder(declaredVersion, FIRMWARE_VERSION) && !confirmDowngrade) {
      otaHasError = true;
      otaDowngradeBlocked = true;
      otaErrorMessage = "downgrade blocked: board is on " + String(FIRMWARE_VERSION) +
                         ", upload is " + declaredVersion;
      consoleLog.printf("OTA: rejected downgrade attempt (%s -> %s)\n", FIRMWARE_VERSION, declaredVersion.c_str());
      return;
    }

    consoleLog.printf("OTA: starting update (%s, declared version %s)\n", upload.filename.c_str(),
                       declaredVersion.length() ? declaredVersion.c_str() : "unknown");
#if OTA_SIGNED
    // A signed image is the firmware followed by a 512-byte signature, and
    // the Updater needs the total size up front to know where the signature
    // starts -- so the client sends it as a "size" field before the file.
    long total = server.arg("size").toInt();
    if (total <= 512) {
      otaHasError = true;
      otaErrorMessage = "signed OTA needs the image size (send a 'size' field before the file)";
      consoleLog.println("OTA: rejected (no size field for a signed image)");
      return;
    }
    if (!otaVerifier) otaVerifier = new UpdaterRSAVerifier(PUBLIC_KEY, PUBLIC_KEY_LEN, HASH_SHA256);
    if (!Update.installSignature(otaVerifier) || !Update.begin((size_t)total)) {
#else
    if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
#endif
      Update.printError(consoleLog);
      otaHasError = true;
    }

  } else if (upload.status == UPLOAD_FILE_WRITE) {
    esp_task_wdt_reset(); // progress-aware: only fed while data keeps arriving
    if (!otaHasError && Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
      Update.printError(consoleLog);
      otaHasError = true;
    }

  } else if (upload.status == UPLOAD_FILE_END) {
    if (!otaHasError) {
      if (Update.end(true)) {
        otaFlashComplete = true;
        consoleLog.printf("OTA: wrote %u bytes, update complete%s\n", (unsigned)upload.totalSize,
                          OTA_SIGNED ? " (signature verified)" : "");
      } else {
        Update.printError(consoleLog);
        if (Update.getError() == UPDATE_ERROR_SIGN) otaErrorMessage = "signature verification failed";
        otaHasError = true;
      }
    }

  } else if (upload.status == UPLOAD_FILE_ABORTED) {
    Update.abort();
    otaHasError = true;
  }
}

void handleOtaDone() {
  addSecurityHeaders();
  if (!otaUploadSeen) {
    // No file part at all: authenticate like any other admin request, then
    // refuse -- never "succeed" and reboot.
    if (requireAuth()) server.send(400, "application/json", "{\"ok\":false,\"error\":\"no firmware file in the request\"}");
  } else if (otaForbidden) {
    server.send(403, "application/json", "{\"ok\":false,\"error\":\"" + otaForbiddenReason + "\"}");
  } else if (otaUnauthorized) {
    server.requestAuthentication();
  } else if (otaDowngradeBlocked) {
    server.send(409, "application/json", "{\"ok\":false,\"downgrade\":true,\"error\":\"" + otaErrorMessage + "\"}");
  } else if (otaHasError || !otaFlashComplete) {
    String msg = otaErrorMessage.length() ? otaErrorMessage : "update failed, see /api/log";
    server.send(400, "application/json", "{\"ok\":false,\"error\":\"" + msg + "\"}");
  } else {
    resetOtaState();
    server.send(200, "application/json", "{\"ok\":true,\"note\":\"flashed -- rebooting into new firmware\"}");
    delay(500); // let the response actually flush before the restart
    ESP.restart();
    return;
  }
  resetOtaState();
}
