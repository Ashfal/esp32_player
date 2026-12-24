#pragma once
#include <Arduino.h>
#include "config.h"

void settings_init();

int settings_get_volume(int def);
void settings_set_volume(int v);

int settings_get_brightness(int def);
void settings_set_brightness(int v);

uint8_t settings_get_mode(uint8_t def);
void settings_set_mode(uint8_t mode);

int settings_get_eq_bass(int def);
int settings_get_eq_mid(int def);
int settings_get_eq_treble(int def);
void settings_set_eq(int bass, int mid, int treble);

int settings_get_screen_off(int defSeconds);
void settings_set_screen_off(int seconds);

bool settings_get_bt_tx(bool def);
void settings_set_bt_tx(bool enabled);

bool settings_get_tx_device(uint8_t bdaOut[6], char *nameOut, size_t nameSize);
void settings_set_tx_device(const uint8_t bda[6], const char *name);
void settings_clear_tx_device();
