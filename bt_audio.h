#pragma once
#include <Arduino.h>
#include "config.h"

void bt_audio_init();
void bt_audio_start();
void bt_audio_stop();
void bt_audio_loop();
bool bt_audio_is_running();
void bt_audio_set_volume(int vol); // 0-21
int  bt_audio_get_volume();
const char* bt_audio_device_name();
const char* bt_audio_status();
