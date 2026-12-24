#include "settings_store.h"
#include <Preferences.h>

static Preferences prefs;

void settings_init() {
  prefs.begin(NVS_NAMESPACE, false);
  Serial.println("[Settings] NVS ready.");
}

int settings_get_volume(int def) { return prefs.getInt(SETTINGS_KEY_VOL, def); }
void settings_set_volume(int v) { prefs.putInt(SETTINGS_KEY_VOL, v); }

int settings_get_brightness(int def) { return prefs.getInt(SETTINGS_KEY_BRI, def); }
void settings_set_brightness(int v) { prefs.putInt(SETTINGS_KEY_BRI, v); }

uint8_t settings_get_mode(uint8_t def) { return (uint8_t)prefs.getUChar(SETTINGS_KEY_MODE, def); }
void settings_set_mode(uint8_t mode) { prefs.putUChar(SETTINGS_KEY_MODE, mode); }

int settings_get_eq_bass(int def) { return prefs.getInt(SETTINGS_KEY_EQB, def); }
int settings_get_eq_mid(int def) { return prefs.getInt(SETTINGS_KEY_EQM, def); }
int settings_get_eq_treble(int def) { return prefs.getInt(SETTINGS_KEY_EQT, def); }
void settings_set_eq(int bass, int mid, int treble) {
  prefs.putInt(SETTINGS_KEY_EQB, bass);
  prefs.putInt(SETTINGS_KEY_EQM, mid);
  prefs.putInt(SETTINGS_KEY_EQT, treble);
}

int settings_get_screen_off(int defSeconds) {
  return prefs.getInt(SETTINGS_KEY_SCR, defSeconds);
}
void settings_set_screen_off(int seconds) {
  prefs.putInt(SETTINGS_KEY_SCR, seconds);
}

bool settings_get_bt_tx(bool def) {
  return prefs.getUChar(SETTINGS_KEY_BT_TX, def ? 1 : 0) != 0;
}
void settings_set_bt_tx(bool enabled) {
  prefs.putUChar(SETTINGS_KEY_BT_TX, enabled ? 1 : 0);
}

bool settings_get_tx_device(uint8_t bdaOut[6], char *nameOut, size_t nameSize) {
  if (!bdaOut) return false;
  size_t len = prefs.getBytesLength(SETTINGS_KEY_TX_BDA);
  if (len != 6) return false;
  if (prefs.getBytes(SETTINGS_KEY_TX_BDA, bdaOut, 6) != 6) return false;
  bool nonZero = false;
  for (int i = 0; i < 6; i++) if (bdaOut[i] != 0) nonZero = true;
  if (!nonZero) return false;
  if (nameOut && nameSize > 0) {
    String s = prefs.getString(SETTINGS_KEY_TX_NAME, "");
    strncpy(nameOut, s.c_str(), nameSize - 1);
    nameOut[nameSize - 1] = 0;
  }
  return true;
}

void settings_set_tx_device(const uint8_t bda[6], const char *name) {
  if (!bda) return;
  prefs.putBytes(SETTINGS_KEY_TX_BDA, bda, 6);
  prefs.putString(SETTINGS_KEY_TX_NAME, name ? name : "");
}

void settings_clear_tx_device() {
  prefs.remove(SETTINGS_KEY_TX_BDA);
  prefs.remove(SETTINGS_KEY_TX_NAME);
}
