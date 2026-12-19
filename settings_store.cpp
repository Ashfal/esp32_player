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
