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

// Access to tft for direct use if needed
class LGFX;
LGFX& display_get_tft();
