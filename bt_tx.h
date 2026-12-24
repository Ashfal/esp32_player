#pragma once
#include <Arduino.h>
#include <vector>
#include "config.h"

struct BtTxDevice {
  uint8_t bda[6];
  char name[MAX_NAME_LEN];
  int rssi;
};

void bt_tx_init();
void bt_tx_start();
void bt_tx_stop();
void bt_tx_poll(); // call periodically from UI task (flushes deferred NVS saves)

bool bt_tx_is_enabled();        // user setting: BT TX output mode enabled
void bt_tx_set_enabled(bool en);

bool bt_tx_is_active();         // true while BT TX stack is running (mutes local I2S)
bool bt_tx_is_connected();      // true while A2DP sink (TWS) is connected
bool bt_tx_is_scanning();       // true while GAP inquiry is active

void bt_tx_scan();              // start/restart scanning for nearby TWS/speakers
void bt_tx_connect_device(const uint8_t bda[6], const char *name);
void bt_tx_disconnect();
void bt_tx_forget_device();     // disconnect + clear saved device from NVS

// Thread-safe status / device list getters
void bt_tx_get_status(char *out, size_t outSize);
void bt_tx_get_target_name(char *out, size_t outSize); // connected or saved name
bool bt_tx_has_saved_device();
void bt_tx_get_devices(std::vector<BtTxDevice> &out);
uint32_t bt_tx_devices_version();

// PCM audio bridge called from ESP32-audioI2S audio_process_i2s() hook
void bt_tx_push_pcm_s32(const int32_t *interleavedLR, size_t wordCount);
void bt_tx_clear_buffer();
