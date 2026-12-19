#pragma once
#include <Arduino.h>
#include <lvgl.h>
#include "config.h"
#include "input.h"

void ui_init();
void ui_set_mode(AppMode mode);
void ui_show_message(const char *title, const char *msg);

void ui_set_battery_percent(int pct);
void ui_set_volume(int vol);
void ui_set_brightness(int bri);
void ui_set_screen_timeout(int sec);
void ui_set_eq(int bass, int mid, int treble);

void ui_update_player_status();
void ui_handle_button(const ButtonEvent &ev);

// Called from main to hook actions
// (actions are implemented inside ui.cpp calling into audio/bt/settings modules)
