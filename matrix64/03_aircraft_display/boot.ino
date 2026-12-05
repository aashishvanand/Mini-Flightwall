// Boot diagnostics, OTA image verification (app rollback) and the task watchdog.
//
// One tab of the 03_aircraft_display sketch: the Arduino build joins every
// .ino in this folder after 03_aircraft_display.ino, which holds all includes
// and globals. Pure logic lives in logic.h (host-tested in tests/firmware/).

// ---- Boot diagnostics ----

const char *resetReasonToString(esp_reset_reason_t reason) {
  switch (reason) {
    case ESP_RST_POWERON: return "power-on";
    case ESP_RST_EXT: return "external pin";
    case ESP_RST_SW: return "software (ESP.restart())";
    case ESP_RST_PANIC: return "panic/exception";
    case ESP_RST_INT_WDT: return "interrupt watchdog";
    case ESP_RST_TASK_WDT: return "task watchdog";
    case ESP_RST_WDT: return "other watchdog";
    case ESP_RST_DEEPSLEEP: return "deep sleep wake";
    case ESP_RST_BROWNOUT: return "brownout (low voltage)";
    case ESP_RST_SDIO: return "SDIO";
    default: return "unknown";
  }
}

// Logged as early as possible, before anything else, so the *previous*
// boot's fate (crash, watchdog reset, brownout, normal restart, ...) is
// visible in /api/log even without physical USB access -- useful now that
// there's a remote log viewer at all.
void logResetReason() {
  consoleLog.printf("Boot: reset reason = %s\n", resetReasonToString(esp_reset_reason()));
}

// ---- OTA rollback safety ----
//
// The ESP32 core's bootloader has app rollback enabled
// (CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE): a freshly OTA-flashed image boots
// in PENDING_VERIFY, and if it resets before being marked valid -- a crash
// before setup(), in setup(), or early in loop() -- the bootloader marks it
// invalid and boots the previous image. The core would normally mark the
// image valid at startup; overriding verifyRollbackLater() defers that to
// markImageValidIfHealthy(), called from loop() once the firmware has run
// for HEALTHY_RUN_MS with the web server serving and the watchdog fed.
// (Up to 1.3.x this was a hand-rolled boot counter in NVS that only ran
// inside setup().)

extern "C" bool verifyRollbackLater() {
  return true;
}

void checkPendingImage() {
  const esp_partition_t *running = esp_ota_get_running_partition();
  esp_ota_img_states_t state;
  if (running && esp_ota_get_state_partition(running, &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY) {
    imagePendingVerify = true;
    consoleLog.printf("OTA: new image on %s is pending verification -- marked valid after %lus of healthy running, "
                      "rolled back by the bootloader if it resets first\n", running->label, HEALTHY_RUN_MS / 1000);
  }
  // Left behind by the 1.3.x boot counter -- dead now.
  if (prefs.isKey("otaBootTries")) prefs.remove("otaBootTries");
  if (prefs.isKey("otaGoodPart")) prefs.remove("otaGoodPart");
}

void markImageValidIfHealthy() {
  if (!imagePendingVerify || millis() < HEALTHY_RUN_MS) return;
  imagePendingVerify = false;
  if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
    consoleLog.println("OTA: image marked valid, rollback cancelled");
  } else {
    consoleLog.println("OTA: failed to mark image valid -- it will roll back on the next reset");
  }
}

// ---- Watchdog ----

// If loop() ever stops running for WDT_TIMEOUT_SEC straight -- a hung
// blocking call, a wedged HTTP request, anything -- this reboots the board
// automatically instead of it sitting frozen until someone notices and
// power-cycles it by hand. Fed once per loop() iteration (see loop()
// below); esp_task_wdt_config_t is the current arduino-esp32 3.x API
// (older two-argument esp_task_wdt_init(timeout, panic) was removed).
//
// Deliberately called at the *end* of setup() (see setup() below), not the
// start: setup() itself blocks for a while -- WiFi connect, the timezone/NTP
// HTTPS round-trips, a first-boot FATFS format -- and nothing feeds the
// watchdog until loop() starts. Watching from the top of setup() would
// treat that normal startup time as a hang, tripping a false reset -- and,
// for a freshly OTA-flashed image still pending verification, a false
// rollback on nothing worse than a slow WiFi connect.
void setupWatchdog() {
  esp_task_wdt_config_t wdtConfig = {
    .timeout_ms = WDT_TIMEOUT_SEC * 1000,
    .idle_core_mask = 0,
    .trigger_panic = true
  };
  esp_err_t err = esp_task_wdt_init(&wdtConfig);
  if (err == ESP_ERR_INVALID_STATE) {
    // The core already initialized the task WDT itself (CONFIG_ESP_TASK_WDT_INIT)
    // before this ever ran -- esp_task_wdt_init() refuses to re-init an
    // already-running watchdog, which would otherwise silently leave
    // whatever timeout the core defaulted to (5s is a common default,
    // shorter than WDT_TIMEOUT_SEC) instead of the one configured here.
    // Reconfigure the existing instance instead.
    err = esp_task_wdt_reconfigure(&wdtConfig);
  }
  if (err != ESP_OK) {
    consoleLog.printf("Watchdog init/reconfigure failed (esp_err_t %d) -- no auto-recovery from a hang this boot\n", err);
  }
  esp_task_wdt_add(NULL); // watch the current (Arduino loop) task
}
