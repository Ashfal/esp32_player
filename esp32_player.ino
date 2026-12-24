#include <Arduino.h>
#include "config.h"
#include "display.h"
#include "input.h"
#include "storage.h"
#include "audio_player.h"
#include "bt_audio.h"
#include "bt_tx.h"
#include "settings_store.h"
#include "ui.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include <esp_sleep.h>

// Global application state
static AppMode g_mode = MODE_PLAYER;
static volatile uint32_t g_lastBatteryMs = 0;
static volatile uint32_t g_lastUiMs = 0;

// UI is only touched by UiTask, so no LVGL mutex needed.
// Mode changes are performed from UiTask context.
static TaskHandle_t uiTaskHandle = nullptr;

static void applyMode(AppMode mode) {
  g_mode = mode;
  if (mode == MODE_PLAYER) {
    // Stop BT sink first (releases I2S), then reinit audio output
    bt_audio_stop();
    delay(50); // small settle time for I2S driver release
    audio_player_reinit_output();
    audio_player_set_enabled(true);
    // Resume BT transmitter if the user left it enabled in Settings
    if (bt_tx_is_enabled()) {
      bt_tx_start();
    }
    ui_set_mode(MODE_PLAYER);
  } else {
    // Stop BT transmitter and audio decode before starting BT sink
    bt_tx_stop();
    audio_player_stop();
    audio_player_set_enabled(false);
    delay(20);
    bt_audio_start();
    ui_set_mode(MODE_BLUETOOTH);
  }
  settings_set_mode((uint8_t)mode);
}

void app_set_mode(AppMode mode) {
  if (mode == g_mode) return;
  applyMode(mode);
}

AppMode app_get_mode() {
  return g_mode;
}

static void UiTask(void *param) {
  (void)param;
  Serial.printf("[UI] Task started on core %d\n", xPortGetCoreID());

  for (;;) {
    // 1) Input (wake screen on any button; consume the wake press)
    input_update();
    ButtonEvent ev;
    while (input_poll_event(ev)) {
      display_note_activity();
      if (display_wake_if_asleep()) continue; // swallow the wake button
      ui_handle_button(ev);
    }

    // 2) Periodic UI updates
    uint32_t now = millis();
    if (now - g_lastBatteryMs >= 2000) {
      g_lastBatteryMs = now;
      ui_set_battery_percent(display_read_battery_percent());
    }
    if (now - g_lastUiMs >= 250) {
      g_lastUiMs = now;
      ui_update_player_status();
    }

    // 3) Screen auto-off
    display_update_power();

    // 4) LVGL handler (must be called only from this task)
    display_loop();

    // Yield to let other tasks run (audio/BT/IDLE)
    vTaskDelay(pdMS_TO_TICKS(5));
  }
}

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println();
  Serial.println("[ESP32Player] Booting...");

  // PSRAM info
  if (psramFound()) {
    Serial.printf("[ESP32Player] PSRAM found: %u bytes\n", ESP.getPsramSize());
  } else {
    Serial.println("[ESP32Player] PSRAM not found (enable PSRAM in board settings).");
  }

  // GPIO33 (LEFT) is the only ext0 wake source, so EXT0 means the user just
  // woke the device with that button. input_init() will swallow that press.
  esp_sleep_wakeup_cause_t wakeCause = esp_sleep_get_wakeup_cause();
  bool wokeByLeft = (wakeCause == ESP_SLEEP_WAKEUP_EXT0);
  if (wokeByLeft) Serial.println("[ESP32Player] Woke from deep sleep (LEFT).");

  settings_init();
  input_init(wokeByLeft);
  display_init();
  ui_init();

  bt_audio_init();
  bt_tx_init();

  if (!storage_init()) {
    ui_show_message("SD Card Error", "Gagal mount SD card.\nPeriksa kartu dan koneksi.");
  } else {
    audio_player_init();
    // Scan SD asynchronously in audio task context
    audio_player_scan_music_async();
  }

  // Restore settings
  uint8_t savedMode = settings_get_mode((uint8_t)MODE_PLAYER);
  int vol = settings_get_volume(AUDIO_DEFAULT_VOLUME);
  int bri = settings_get_brightness(200);
  int scrOff = settings_get_screen_off(30);
  int eqb = settings_get_eq_bass(0);
  int eqm = settings_get_eq_mid(0);
  int eqt = settings_get_eq_treble(0);

  display_set_brightness((uint8_t)bri);
  display_set_screen_timeout(scrOff);
  audio_player_set_volume(vol);
  bt_audio_set_volume(vol);
  audio_player_set_eq(eqb, eqm, eqt);

  ui_set_volume(vol);
  ui_set_brightness(bri);
  ui_set_screen_timeout(scrOff);
  ui_set_eq(eqb, eqm, eqt);

  applyMode((AppMode)savedMode);

  // Start RTOS tasks
  // Audio feeder task: core 0, keeps SD reads / command queue away from the
  // library's decoder task which is pinned to core 1 (FLAC needs the CPU).
  audio_player_start_task();

  // UI task: LVGL + input, also core 0 (same priority, fair scheduling).
  xTaskCreatePinnedToCore(UiTask, "UiTask", 8192, nullptr, 2, &uiTaskHandle, 0);

  Serial.println("[ESP32Player] RTOS tasks started.");
}

void loop() {
  // Nothing to do here; work is done in FreeRTOS tasks.
  vTaskDelay(pdMS_TO_TICKS(1000));
}
