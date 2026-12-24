#pragma once

// ===================== PINOUT =====================
// I2S Audio
#define I2S_BCLK_PIN      26
#define I2S_LRC_PIN       25
#define I2S_DOUT_PIN      22

// SD Card (HSPI)
#define SD_CS_PIN         15
#define SD_MOSI_PIN       13
#define SD_MISO_PIN       12
#define SD_SCK_PIN        14

// Display ST7789 (VSPI) - see LGFX_Config.h
#define TFT_MOSI_PIN      23
#define TFT_SCLK_PIN      18
#define TFT_DC_PIN        2
#define TFT_RST_PIN       4
#define TFT_BL_PIN        27

// Buttons (INPUT_PULLUP, active LOW)
#define BTN_UP_PIN        32
#define BTN_DOWN_PIN      21
#define BTN_RIGHT_PIN     5
#define BTN_LEFT_PIN      33
#define BTN_CENTER_PIN    0

// Battery ADC
#define PIN_BATTERY       35

// ===================== AUDIO =====================
#define AUDIO_DEFAULT_VOLUME   12   // 0-21 (ESP8266Audio gain scale mapped)
#define AUDIO_MAX_VOLUME       21
#define MAX_PLAYLIST           200
#define MAX_PATH_LEN           128
#define MAX_NAME_LEN           64

// ===================== DISPLAY / UI =====================
#define SCREEN_WIDTH      240
#define SCREEN_HEIGHT     240
#define LVGL_BUF_LINES    40

// ===================== SETTINGS (NVS) =====================
#define NVS_NAMESPACE     "player"
#define SETTINGS_KEY_VOL  "vol"
#define SETTINGS_KEY_BRI  "bri"
#define SETTINGS_KEY_MODE "mode"
#define SETTINGS_KEY_EQB  "eq_bass"
#define SETTINGS_KEY_EQM  "eq_mid"
#define SETTINGS_KEY_EQT  "eq_treb"
#define SETTINGS_KEY_SCR  "scr_off"   // seconds, 0 = never
#define SETTINGS_KEY_BT_TX   "bt_tx"  // 0 = speaker/I2S, 1 = BT transmitter
#define SETTINGS_KEY_TX_BDA  "tx_bda" // 6-byte MAC of last paired TWS/sink
#define SETTINGS_KEY_TX_NAME "tx_name"

// ===================== BATTERY =====================
// Voltage divider R1=10k, R2=10k => Vbat = Vadc * 2
#define BAT_R1            10000.0f
#define BAT_R2            10000.0f
#define BAT_ADC_REF       3.3f
#define BAT_ADC_MAX       4095.0f
#define BAT_MIN_V         3.2f
#define BAT_MAX_V         4.2f

// ===================== APP MODES =====================
enum AppMode : uint8_t {
  MODE_PLAYER = 0,
  MODE_BLUETOOTH = 1
};

// ===================== PLAYER STATE =====================
enum PlayState : uint8_t {
  PLAY_STOPPED = 0,
  PLAY_PLAYING,
  PLAY_PAUSED
};
