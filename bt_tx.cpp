#include "bt_tx.h"
#include "audio_player.h"
#include "settings_store.h"

#include <BluetoothA2DPSource.h>
#include <esp_heap_caps.h>
#include <atomic>
#include <cstring>
#include <algorithm>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/timers.h"

// Lock-free SPSC PCM ring buffer (44.1 kHz, 16-bit signed stereo interleaved).
// 64 KB ~= 371 ms of audio, allocated in PSRAM when available to save internal DRAM.
static constexpr size_t BT_TX_RING_BYTES   = 65536;
static constexpr size_t BT_TX_PREBUF_BYTES = 16384; // ~93 ms pre-buffer
static constexpr size_t BT_TX_MAX_DEVICES  = 24;

static uint8_t *g_rb = nullptr;
static std::atomic<size_t> g_rbWrite{0};
static std::atomic<size_t> g_rbRead{0};
static volatile bool       g_rbPrebuf = true;
static volatile uint32_t   g_rbResetGen = 0;
static uint32_t            g_rbLastResetGen = 0;

static volatile bool g_txEnabled = false;
static volatile bool g_txActive = false;
static volatile bool g_txConnected = false;
static volatile bool g_txStreaming = false;
static volatile bool g_txScanning = false;
static volatile bool g_savePending = false;
static std::atomic<uint32_t> g_devVersion{0};

static SemaphoreHandle_t g_stateMutex = nullptr;
static char g_status[48] = "Off";
static char g_targetName[MAX_NAME_LEN] = "";
static uint8_t g_targetBda[6] = {0};
static bool g_hasTarget = false;
static std::vector<BtTxDevice> g_devices;

// Forward declarations for callbacks
static bool tx_ssid_cb(const char *ssid, esp_bd_addr_t address, int rssi);
static void tx_conn_state_cb(esp_a2d_connection_state_t state, void *ptr);
static void tx_audio_state_cb(esp_a2d_audio_state_t state, void *ptr);
static void tx_discovery_mode_cb(esp_bt_gap_discovery_state_t mode);
static void tx_avrc_passthru_cb(uint8_t key, bool isReleased);
static int32_t tx_audio_data_cb(uint8_t *data, int32_t len);

// Helper: format MAC address
static void format_bda(const uint8_t bda[6], char *out, size_t sz) {
  snprintf(out, sz, "%02X:%02X:%02X:%02X:%02X:%02X",
           bda[0], bda[1], bda[2], bda[3], bda[4], bda[5]);
}

static void set_status(const char *msg) {
  if (g_stateMutex) xSemaphoreTake(g_stateMutex, portMAX_DELAY);
  strncpy(g_status, msg ? msg : "", sizeof(g_status) - 1);
  g_status[sizeof(g_status) - 1] = 0;
  if (g_stateMutex) xSemaphoreGive(g_stateMutex);
}

static void set_target(const uint8_t bda[6], const char *name) {
  if (g_stateMutex) xSemaphoreTake(g_stateMutex, portMAX_DELAY);
  if (bda) memcpy(g_targetBda, bda, 6);
  if (name && name[0]) {
    strncpy(g_targetName, name, sizeof(g_targetName) - 1);
    g_targetName[sizeof(g_targetName) - 1] = 0;
  } else if (bda) {
    format_bda(bda, g_targetName, sizeof(g_targetName));
  }
  g_hasTarget = (bda != nullptr);
  if (g_stateMutex) xSemaphoreGive(g_stateMutex);
}

// Subclass BluetoothA2DPSource to:
//  1) Skip the 10s blocking delay in av_hdl_stack_evt on startup
//  2) Connect directly to any discovered TWS/speaker without restarting BT
//  3) Trigger fresh GAP discovery on demand
class TxA2DPSource : public BluetoothA2DPSource {
 public:
  void connectToDevice(const uint8_t bda[6], const char *name) {
    if (s_a2d_state == APP_AV_STATE_CONNECTING ||
        s_a2d_state == APP_AV_STATE_DISCOVERED) {
      Serial.println("[BT-TX] Connect already in progress, ignoring duplicate request.");
      return;
    }

    memcpy(peer_bd_addr, bda, ESP_BD_ADDR_LEN);
    memcpy(last_connection, bda, ESP_BD_ADDR_LEN);
    if (name && name[0]) {
      strncpy((char *)s_peer_bdname, name, ESP_BT_GAP_MAX_BDNAME_LEN);
      s_peer_bdname[ESP_BT_GAP_MAX_BDNAME_LEN] = 0;
    } else {
      format_bda(bda, (char *)s_peer_bdname, ESP_BT_GAP_MAX_BDNAME_LEN + 1);
    }

    is_autoreconnect_allowed = false;
    reconnect_status = NoReconnect;

    if (is_connected()) {
      disconnect();
      for (int i = 0; i < 20 && is_connected(); i++) {
        vTaskDelay(pdMS_TO_TICKS(50));
      }
    }

    if (discovery_active) {
      // Setting DISCOVERED makes app_gap_callback connect as soon as inquiry stops.
      s_a2d_state = APP_AV_STATE_DISCOVERED;
      esp_err_t err = esp_bt_gap_cancel_discovery();
      if (err != ESP_OK) {
        Serial.printf("[BT-TX] cancel_discovery err=%d, connecting directly\n", err);
        s_a2d_state = APP_AV_STATE_CONNECTING;
        esp_a2d_connect(peer_bd_addr);
      }
    } else {
      s_a2d_state = APP_AV_STATE_CONNECTING;
      esp_a2d_connect(peer_bd_addr);
    }
  }

  void startScan() {
    if (is_connected()) {
      set_status("Scanning...");
      disconnect();
      for (int i = 0; i < 20 && is_connected(); i++) {
        vTaskDelay(pdMS_TO_TICKS(50));
      }
    }
    if (discovery_active) return;
    is_end = false;
    is_autoreconnect_allowed = false;
    reconnect_status = NoReconnect;
    s_a2d_state = APP_AV_STATE_DISCOVERING;
    esp_bt_gap_start_discovery(ESP_BT_INQ_MODE_GENERAL_INQUIRY, 10, 0);
  }

  void disconnectPeer() {
    is_autoreconnect_allowed = false;
    reconnect_status = NoReconnect;
    if (is_connected()) {
      disconnect();
    }
  }

  void disableVolumeControl() {
    volume_control()->set_enabled(false);
  }

 protected:
  static constexpr uint16_t kBtAppEvtStackUp = 0; // matches BT_APP_EVT_STACK_UP in BluetoothA2DPSource.cpp

  void av_hdl_stack_evt(uint16_t event, void *p_param) override {
    (void)p_param;
    if (event != kBtAppEvtStackUp) {
      BluetoothA2DPSource::av_hdl_stack_evt(event, p_param);
      return;
    }

    esp_bt_gap_set_device_name(dev_name);
    esp_bt_gap_register_callback(ccall_app_gap_callback);

    esp_avrc_ct_init();
    esp_avrc_ct_register_callback(ccall_app_rc_ct_callback);

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(4, 0, 0)
    if (is_passthru_active) {
      esp_avrc_tg_init();
      esp_avrc_tg_register_callback(ccall_app_rc_tg_callback);
    }

    esp_avrc_rn_evt_cap_mask_t evt_set = {0};
    for (auto ev : avrc_rn_events) {
      esp_avrc_rn_evt_bit_mask_operation(ESP_AVRC_BIT_MASK_OP_SET, &evt_set, ev);
    }
    if (is_passthru_active) {
      esp_avrc_tg_set_rn_evt_cap(&evt_set);
    }
#endif

    esp_a2d_source_init();
    esp_a2d_register_callback(&ccall_app_a2d_callback);
    esp_a2d_source_register_data_callback(&ccall_bt_app_a2d_data_cb);

    set_scan_mode_connectable(false);

    if (reconnect_status == AutoReconnect && has_last_connection()) {
      set_status("Reconnecting...");
      memcpy(peer_bd_addr, last_connection, ESP_BD_ADDR_LEN);
      connect_to(last_connection);
      s_a2d_state = APP_AV_STATE_CONNECTING;
    } else {
      set_status("Scanning...");
      s_a2d_state = APP_AV_STATE_DISCOVERING;
      esp_bt_gap_start_discovery(ESP_BT_INQ_MODE_GENERAL_INQUIRY, 10, 0);
    }

    int tmr_id = 0;
    s_tmr = xTimerCreate("connTmr", (10000 / portTICK_PERIOD_MS), pdTRUE,
                         (void *)&tmr_id, ccall_a2d_app_heart_beat);
    if (s_tmr) xTimerStart(s_tmr, portMAX_DELAY);
  }
};

static TxA2DPSource *g_tx = nullptr;

// ---------- Ring buffer helpers ----------
static bool ensure_ring_buffer() {
  if (g_rb) return true;
  if (psramFound()) {
    g_rb = (uint8_t *)ps_malloc(BT_TX_RING_BYTES);
  }
  if (!g_rb) {
    g_rb = (uint8_t *)malloc(BT_TX_RING_BYTES);
  }
  if (!g_rb) {
    Serial.println("[BT-TX] Failed to allocate PCM ring buffer!");
    return false;
  }
  g_rbWrite.store(0, std::memory_order_relaxed);
  g_rbRead.store(0, std::memory_order_relaxed);
  g_rbPrebuf = true;
  g_rbResetGen = 0;
  g_rbLastResetGen = 0;
  return true;
}

static size_t rb_available(size_t w, size_t r) {
  return (w >= r) ? (w - r) : (BT_TX_RING_BYTES - r + w);
}

void bt_tx_clear_buffer() {
  g_rbResetGen++;
}

// Producer: called from ESP32-audioI2S audio_process_i2s() hook.
// wordCount is number of int32_t words (stereo interleaved L, R).
void bt_tx_push_pcm_s32(const int32_t *interleavedLR, size_t wordCount) {
  if (!g_rb || !interleavedLR || wordCount < 2) return;
  if (!g_txConnected) return;

  size_t frames = wordCount / 2;
  int16_t chunk[256]; // 128 stereo frames (512 bytes) per batch

  size_t pos = 0;
  while (pos < frames) {
    size_t nFrames = std::min(frames - pos, (size_t)128);
    size_t bytes = nFrames * 4;

    size_t w = g_rbWrite.load(std::memory_order_relaxed);
    size_t r = g_rbRead.load(std::memory_order_acquire);
    size_t freeBytes = (BT_TX_RING_BYTES - 4) - rb_available(w, r);
    if (freeBytes < bytes) {
      // Ring buffer full (minor clock drift between I2S and BT sink).
      // Drop excess frames cleanly instead of blocking the decoder task.
      break;
    }

    for (size_t i = 0; i < nFrames; i++) {
      size_t idx = (pos + i) * 2;
      chunk[i * 2]     = (int16_t)(interleavedLR[idx] >> 16);
      chunk[i * 2 + 1] = (int16_t)(interleavedLR[idx + 1] >> 16);
    }

    size_t first = std::min(bytes, BT_TX_RING_BYTES - w);
    memcpy(g_rb + w, chunk, first);
    if (first < bytes) {
      memcpy(g_rb, ((uint8_t *)chunk) + first, bytes - first);
    }
    w = (w + bytes) % BT_TX_RING_BYTES;
    g_rbWrite.store(w, std::memory_order_release);
    pos += nFrames;
  }
}

// Consumer: called by Bluedroid BTC task to fill SBC encoder input (44.1 kHz stereo 16-bit).
static int32_t tx_audio_data_cb(uint8_t *data, int32_t len) {
  if (!data || len <= 0) return 0;
  if (!g_rb) {
    memset(data, 0, len);
    return len;
  }

  size_t w = g_rbWrite.load(std::memory_order_acquire);
  size_t r = g_rbRead.load(std::memory_order_relaxed);

  uint32_t gen = g_rbResetGen;
  if (gen != g_rbLastResetGen) {
    g_rbLastResetGen = gen;
    r = w;
    g_rbRead.store(r, std::memory_order_release);
    g_rbPrebuf = true;
    memset(data, 0, len);
    return len;
  }

  size_t avail = rb_available(w, r);
  if (g_rbPrebuf) {
    if (avail < BT_TX_PREBUF_BYTES) {
      memset(data, 0, len);
      return len;
    }
    g_rbPrebuf = false;
  }

  // Keep reads aligned to 4-byte stereo frames.
  size_t want = (size_t)len & ~((size_t)3);
  size_t toCopy = std::min(want, avail & ~((size_t)3));

  if (toCopy > 0) {
    size_t first = std::min(toCopy, BT_TX_RING_BYTES - r);
    memcpy(data, g_rb + r, first);
    if (first < toCopy) {
      memcpy(data + first, g_rb, toCopy - first);
    }
    r = (r + toCopy) % BT_TX_RING_BYTES;
    g_rbRead.store(r, std::memory_order_release);
  }

  if (toCopy < (size_t)len) {
    memset(data + toCopy, 0, (size_t)len - toCopy);
    if (toCopy == 0) {
      g_rbPrebuf = true;
    }
  }
  return len;
}

// ---------- BT callbacks ----------
static bool tx_ssid_cb(const char *ssid, esp_bd_addr_t address, int rssi) {
  char nameBuf[MAX_NAME_LEN];
  if (ssid && ssid[0]) {
    strncpy(nameBuf, ssid, sizeof(nameBuf) - 1);
    nameBuf[sizeof(nameBuf) - 1] = 0;
  } else {
    format_bda(address, nameBuf, sizeof(nameBuf));
  }

  bool changed = false;
  if (g_stateMutex) xSemaphoreTake(g_stateMutex, portMAX_DELAY);
  bool found = false;
  for (auto &d : g_devices) {
    if (memcmp(d.bda, address, 6) == 0) {
      d.rssi = rssi;
      if (ssid && ssid[0] && strncmp(d.name, ssid, sizeof(d.name) - 1) != 0) {
        strncpy(d.name, nameBuf, sizeof(d.name) - 1);
        d.name[sizeof(d.name) - 1] = 0;
        changed = true;
      }
      found = true;
      break;
    }
  }
  if (!found && g_devices.size() < BT_TX_MAX_DEVICES) {
    BtTxDevice dev = {};
    memcpy(dev.bda, address, 6);
    strncpy(dev.name, nameBuf, sizeof(dev.name) - 1);
    dev.rssi = rssi;
    g_devices.push_back(dev);
    changed = true;
  }
  if (g_stateMutex) xSemaphoreGive(g_stateMutex);

  if (changed) {
    g_devVersion.fetch_add(1, std::memory_order_release);
    Serial.printf("[BT-TX] Found: %s (RSSI %d)\n", nameBuf, rssi);
  }
  // Never auto-connect to a random discovered device; let the user pick
  // (saved device is handled via auto-reconnect).
  return false;
}

static void tx_conn_state_cb(esp_a2d_connection_state_t state, void *ptr) {
  (void)ptr;
  switch (state) {
    case ESP_A2D_CONNECTION_STATE_DISCONNECTED:
      g_txConnected = false;
      g_txStreaming = false;
      bt_tx_clear_buffer();
      set_status(g_txScanning ? "Scanning..." : "Disconnected");
      break;
    case ESP_A2D_CONNECTION_STATE_CONNECTING:
      set_status("Connecting...");
      break;
    case ESP_A2D_CONNECTION_STATE_CONNECTED:
      g_txConnected = true;
      bt_tx_clear_buffer();
      set_status("Connected");
      g_savePending = true;
      break;
    case ESP_A2D_CONNECTION_STATE_DISCONNECTING:
      g_txConnected = false;
      g_txStreaming = false;
      set_status("Disconnecting...");
      break;
    default:
      break;
  }
  char st[48];
  bt_tx_get_status(st, sizeof(st));
  Serial.printf("[BT-TX] Conn state: %s\n", st);
}

static void tx_audio_state_cb(esp_a2d_audio_state_t state, void *ptr) {
  (void)ptr;
  switch (state) {
    case ESP_A2D_AUDIO_STATE_STARTED:
      g_txStreaming = true;
      set_status("Streaming");
      break;
    case ESP_A2D_AUDIO_STATE_SUSPEND:
      g_txStreaming = false;
      if (g_txConnected) {
        set_status("Connected");
      }
      break;
    default:
      break;
  }
}

static void tx_discovery_mode_cb(esp_bt_gap_discovery_state_t mode) {
  bool active = (mode == ESP_BT_GAP_DISCOVERY_STARTED);
  g_txScanning = active;
  if (active && !g_txConnected) {
    set_status("Scanning...");
  }
}

static void tx_avrc_passthru_cb(uint8_t key, bool isReleased) {
  if (isReleased) return; // act on key press only
  switch (key) {
    case ESP_AVRC_PT_CMD_PLAY:     audio_player_play(); break;
    case ESP_AVRC_PT_CMD_PAUSE:    audio_player_pause(); break;
    case ESP_AVRC_PT_CMD_STOP:     audio_player_stop(); break;
    case ESP_AVRC_PT_CMD_FORWARD:  audio_player_next(); break;
    case ESP_AVRC_PT_CMD_BACKWARD: audio_player_prev(); break;
    default: break;
  }
}

// ---------- Public API ----------
void bt_tx_init() {
  if (!g_stateMutex) g_stateMutex = xSemaphoreCreateMutex();
  g_txEnabled = settings_get_bt_tx(false);

  uint8_t bda[6] = {0};
  char name[MAX_NAME_LEN] = {0};
  if (settings_get_tx_device(bda, name, sizeof(name))) {
    set_target(bda, name);
    Serial.printf("[BT-TX] Saved TWS: %s\n", name);
  }
  Serial.println("[BT-TX] Module ready.");
}

void bt_tx_start() {
  if (g_txActive) return;
  if (!g_stateMutex) g_stateMutex = xSemaphoreCreateMutex();
  if (!ensure_ring_buffer()) return;

  g_devices.clear();
  g_devVersion.fetch_add(1, std::memory_order_release);

  g_tx = new TxA2DPSource();
  g_tx->set_local_name("ESP32-Player");
  g_tx->set_ssp_enabled(true);
  g_tx->set_pin_code("0000", ESP_BT_PIN_TYPE_FIXED);
  g_tx->set_data_callback(tx_audio_data_cb);
  g_tx->set_ssid_callback(tx_ssid_cb);
  g_tx->set_on_connection_state_changed(tx_conn_state_cb);
  g_tx->set_on_audio_state_changed(tx_audio_state_cb);
  g_tx->set_discovery_mode_callback(tx_discovery_mode_cb);
  g_tx->set_avrc_passthru_command_callback(tx_avrc_passthru_cb);

  // Keep player's ESP32-audioI2S Gain() as the single volume stage (no double attenuation).
  g_tx->disableVolumeControl();
  g_tx->set_reset_ble(false);

  // Check if a previously paired TWS device is saved for auto-reconnect.
  uint8_t savedBda[6] = {0};
  char savedName[MAX_NAME_LEN] = {0};
  if (settings_get_tx_device(savedBda, savedName, sizeof(savedName))) {
    set_target(savedBda, savedName);
    g_tx->set_auto_reconnect(savedBda, 3);
    set_status("Reconnecting...");
  } else {
    g_tx->set_auto_reconnect(false);
    set_status("Starting...");
  }

  // Resample player output to 44.1 kHz, shrink I2S DMA (frees 48 KB internal DRAM),
  // and mute local I2S DAC before starting Bluedroid.
  bt_tx_clear_buffer();
  g_txActive = true;
  audio_player_set_bt_tx(true);

  Serial.printf("[BT-TX] Internal DRAM before start: free=%u largest=%u\n",
                heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));

  g_tx->start();
  Serial.println("[BT-TX] A2DP source started.");
}

void bt_tx_stop() {
  if (!g_txActive && !g_tx) return;

  g_txConnected = false;
  g_txStreaming = false;
  g_txActive = false;
  bt_tx_clear_buffer();

  // Restore native sample rate and local I2S DAC output.
  audio_player_set_bt_tx(false);

  if (g_tx) {
    g_tx->cancel_discovery();
    for (int i = 0; i < 20 && g_tx->is_discovery_active(); i++) {
      vTaskDelay(pdMS_TO_TICKS(75));
    }
    // Destructor calls end(false), keeping Classic BT controller memory
    // intact so switching between BT TX, BT RX, and Speaker works anytime.
    delete g_tx;
    g_tx = nullptr;
  }

  g_txScanning = false;
  set_status("Off");
  Serial.println("[BT-TX] A2DP source stopped.");
}

void bt_tx_poll() {
  if (!g_savePending) return;
  g_savePending = false;
  uint8_t bda[6] = {0};
  char name[MAX_NAME_LEN] = {0};
  bool ok = false;
  if (g_stateMutex) xSemaphoreTake(g_stateMutex, portMAX_DELAY);
  if (g_hasTarget) {
    memcpy(bda, g_targetBda, 6);
    strncpy(name, g_targetName, sizeof(name) - 1);
    ok = true;
  }
  if (g_stateMutex) xSemaphoreGive(g_stateMutex);
  if (ok) {
    settings_set_tx_device(bda, name);
    Serial.printf("[BT-TX] Saved paired TWS: %s\n", name);
  }
}

bool bt_tx_is_enabled() {
  return g_txEnabled;
}

void bt_tx_set_enabled(bool en) {
  g_txEnabled = en;
  settings_set_bt_tx(en);
  if (en) {
    bt_tx_start();
  } else {
    bt_tx_stop();
  }
}

bool bt_tx_is_active()    { return g_txActive; }
bool bt_tx_is_connected() { return g_txConnected; }
bool bt_tx_is_scanning()  { return g_txScanning; }

void bt_tx_scan() {
  if (!g_txActive) {
    bt_tx_set_enabled(true);
    return;
  }
  if (g_stateMutex) xSemaphoreTake(g_stateMutex, portMAX_DELAY);
  g_devices.clear();
  if (g_stateMutex) xSemaphoreGive(g_stateMutex);
  g_devVersion.fetch_add(1, std::memory_order_release);
  if (g_tx) g_tx->startScan();
}

void bt_tx_connect_device(const uint8_t bda[6], const char *name) {
  if (!bda) return;
  Serial.printf("[BT-TX] Connecting to %s (internal free=%u largest=%u)\n",
                name ? name : "?",
                heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
  set_target(bda, name);
  set_status("Connecting...");
  if (!g_tx) return;
  g_tx->connectToDevice(bda, name);
}

void bt_tx_disconnect() {
  if (g_tx) g_tx->disconnectPeer();
  g_txConnected = false;
  g_txStreaming = false;
  bt_tx_clear_buffer();
  set_status("Disconnected");
}

void bt_tx_forget_device() {
  bt_tx_disconnect();
  settings_clear_tx_device();
  if (g_stateMutex) xSemaphoreTake(g_stateMutex, portMAX_DELAY);
  memset(g_targetBda, 0, 6);
  g_targetName[0] = 0;
  g_hasTarget = false;
  if (g_stateMutex) xSemaphoreGive(g_stateMutex);
}

void bt_tx_get_status(char *out, size_t outSize) {
  if (!out || outSize == 0) return;
  if (g_stateMutex) xSemaphoreTake(g_stateMutex, portMAX_DELAY);
  strncpy(out, g_status, outSize - 1);
  out[outSize - 1] = 0;
  if (g_stateMutex) xSemaphoreGive(g_stateMutex);
}

void bt_tx_get_target_name(char *out, size_t outSize) {
  if (!out || outSize == 0) return;
  if (g_stateMutex) xSemaphoreTake(g_stateMutex, portMAX_DELAY);
  if (g_hasTarget && g_targetName[0]) {
    strncpy(out, g_targetName, outSize - 1);
    out[outSize - 1] = 0;
  } else {
    strncpy(out, "None", outSize - 1);
    out[outSize - 1] = 0;
  }
  if (g_stateMutex) xSemaphoreGive(g_stateMutex);
}

bool bt_tx_has_saved_device() {
  if (g_stateMutex) xSemaphoreTake(g_stateMutex, portMAX_DELAY);
  bool v = g_hasTarget;
  if (g_stateMutex) xSemaphoreGive(g_stateMutex);
  return v;
}

void bt_tx_get_devices(std::vector<BtTxDevice> &out) {
  out.clear();
  if (!g_stateMutex) return;
  xSemaphoreTake(g_stateMutex, portMAX_DELAY);
  out = g_devices;
  xSemaphoreGive(g_stateMutex);
}

uint32_t bt_tx_devices_version() {
  return g_devVersion.load(std::memory_order_acquire);
}
