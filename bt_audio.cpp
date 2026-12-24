#include "bt_audio.h"
#include <BluetoothA2DPSink.h>
#include <ESP_I2S.h>

static I2SClass i2s;
static BluetoothA2DPSink *a2dp = nullptr;
static bool btRunning = false;
static int btVolume = AUDIO_DEFAULT_VOLUME;
static String btStatus = "Idle";
static String btDevice = "ESP32-Player";

static void avrc_metadata_callback(uint8_t id, const uint8_t *text) {
  if (text && strlen((const char*)text) > 0) {
    Serial.printf("[BT] Meta %u: %s\n", id, (const char*)text);
    if (id == 0x1) {
      btStatus = String("Playing: ") + (const char*)text;
    }
  }
}

static void connection_state_changed(esp_a2d_connection_state_t state, void *ptr) {
  switch (state) {
    case ESP_A2D_CONNECTION_STATE_DISCONNECTED: btStatus = "Disconnected"; break;
    case ESP_A2D_CONNECTION_STATE_CONNECTING:   btStatus = "Connecting..."; break;
    case ESP_A2D_CONNECTION_STATE_CONNECTED:    btStatus = "Connected"; break;
    case ESP_A2D_CONNECTION_STATE_DISCONNECTING:btStatus = "Disconnecting..."; break;
    default: break;
  }
  Serial.printf("[BT] State: %s\n", btStatus.c_str());
}

static void audio_state_changed(esp_a2d_audio_state_t state, void *ptr) {
  switch (state) {
    case ESP_A2D_AUDIO_STATE_STARTED: btStatus = "Streaming"; break;
    // In ESP-IDF >=5, REMOTE_SUSPEND and STOPPED share the same enum value.
    // Use only ESP_A2D_AUDIO_STATE_SUSPEND alias for both.
    case ESP_A2D_AUDIO_STATE_SUSPEND:
      if (btStatus != "Disconnected") btStatus = "Paused/Stopped";
      break;
    default: break;
  }
  Serial.printf("[BT] Audio: %s\n", btStatus.c_str());
}

void bt_audio_init() {
  Serial.println("[BT] A2DP module ready (not started).");
}

void bt_audio_start() {
  if (btRunning) return;
  if (!a2dp) {
    a2dp = new BluetoothA2DPSink(i2s); // route A2DP PCM to ESP_I2S (new I2S driver)
  }

  // Configure pins for new I2S driver (arduino-esp32 3.x)
  i2s.setPins(I2S_BCLK_PIN, I2S_LRC_PIN, I2S_DOUT_PIN);
  if (!i2s.begin(I2S_MODE_STD, 44100, I2S_DATA_BIT_WIDTH_16BIT,
                 I2S_SLOT_MODE_STEREO, I2S_STD_SLOT_BOTH)) {
    Serial.println("[BT] Failed to init I2S!");
    return;
  }

  a2dp->set_avrc_metadata_callback(avrc_metadata_callback);
  a2dp->set_on_connection_state_changed(connection_state_changed);
  a2dp->set_on_audio_state_changed(audio_state_changed);

  uint8_t v = (uint8_t)map(constrain(btVolume, 0, AUDIO_MAX_VOLUME), 0, AUDIO_MAX_VOLUME, 0, 127);
  a2dp->set_volume(v);

  a2dp->start((char*)btDevice.c_str());
  btRunning = true;
  btStatus = "Waiting connection";
  Serial.println("[BT] A2DP sink started.");
}

void bt_audio_stop() {
  if (!btRunning || !a2dp) return;
  // Pass releaseMemory=false so Classic BT controller memory stays usable
  // when switching between BT Receiver, BT Transmitter, and Speaker modes.
  a2dp->end(false);
  delete a2dp;
  a2dp = nullptr;
  i2s.end();
  btRunning = false;
  btStatus = "Stopped";
  Serial.println("[BT] A2DP sink stopped.");
}

void bt_audio_loop() {}

bool bt_audio_is_running() { return btRunning; }

void bt_audio_set_volume(int vol) {
  btVolume = constrain(vol, 0, AUDIO_MAX_VOLUME);
  if (a2dp) {
    uint8_t v = (uint8_t)map(btVolume, 0, AUDIO_MAX_VOLUME, 0, 127);
    a2dp->set_volume(v);
  }
}
int bt_audio_get_volume() { return btVolume; }

const char* bt_audio_device_name() { return btDevice.c_str(); }
const char* bt_audio_status() { return btStatus.c_str(); }
