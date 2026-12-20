#pragma once
#include <Arduino.h>
#include <lvgl.h>
#include "config.h"

void display_init();
void display_loop();
void display_set_brightness(uint8_t value); // 0-255
uint8_t display_get_brightness();
int display_read_battery_percent();
float display_read_battery_voltage();

// Screen auto-off (0 = never). Wake consumes the triggering input.
void display_set_screen_timeout(int seconds);
int  display_get_screen_timeout();
void display_note_activity();
void display_update_power();
bool display_is_screen_off();
bool display_wake_if_asleep();
void display_backlight_off();  // force backlight off (used before deep sleep)
// Force TFT_BL LOW and hold that level through deep sleep (PWM detached).
void display_prepare_deep_sleep();

// Access to tft for direct use if needed
class LGFX;
LGFX& display_get_tft();
