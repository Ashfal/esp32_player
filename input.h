#pragma once
#include <Arduino.h>
#include "config.h"

enum ButtonId : uint8_t {
  BTN_ID_UP = 0,
  BTN_ID_DOWN,
  BTN_ID_LEFT,
  BTN_ID_RIGHT,
  BTN_ID_CENTER,
  BTN_ID_COUNT
};

enum ButtonAction : uint8_t {
  BTN_PRESS = 0,
  BTN_LONG_PRESS,
  BTN_RELEASE
};

struct ButtonEvent {
  ButtonId id;
  ButtonAction action;
};

// suppressWakePress: when the device woke from deep sleep via LEFT (GPIO33),
// ignore that button until it is physically released so it does not act as a
// normal "back" press after boot.
void input_init(bool suppressWakePress = false);
void input_update();
bool input_poll_event(ButtonEvent &ev);
bool input_is_pressed(ButtonId id);
