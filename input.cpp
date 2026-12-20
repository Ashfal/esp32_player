#include "input.h"

struct BtnState {
  uint8_t pin;
  bool stablePressed;
  bool lastReading;
  unsigned long lastDebounceMs;
  unsigned long pressedAtMs;
  bool longSent;
};

static BtnState btns[BTN_ID_COUNT];
static const unsigned long DEBOUNCE_MS = 30;
static const unsigned long LONG_PRESS_MS = 800;

static const uint8_t BTN_PINS[BTN_ID_COUNT] = {
  BTN_UP_PIN,
  BTN_DOWN_PIN,
  BTN_LEFT_PIN,
  BTN_RIGHT_PIN,
  BTN_CENTER_PIN
};

// Simple event queue
static const int QSIZE = 16;
static ButtonEvent q[QSIZE];
static int qHead = 0;
static int qTail = 0;

// True while the LEFT press that woke the device from deep sleep is still
// being held. All LEFT events for that press are swallowed.
static bool g_suppressWakePress = false;

static bool qPush(const ButtonEvent &ev) {
  int next = (qHead + 1) % QSIZE;
  if (next == qTail) return false;
  q[qHead] = ev;
  qHead = next;
  return true;
}

bool input_poll_event(ButtonEvent &ev) {
  if (qTail == qHead) return false;
  ev = q[qTail];
  qTail = (qTail + 1) % QSIZE;
  return true;
}

void input_init(bool suppressWakePress) {
  g_suppressWakePress = false;
  for (int i = 0; i < BTN_ID_COUNT; i++) {
    btns[i].pin = BTN_PINS[i];
    pinMode(btns[i].pin, INPUT_PULLUP);
    bool pressed = (digitalRead(btns[i].pin) == LOW);
    btns[i].stablePressed = pressed;
    btns[i].lastReading = pressed;
    btns[i].lastDebounceMs = 0;
    btns[i].pressedAtMs = 0;
    btns[i].longSent = false;
    if (i == BTN_ID_LEFT && suppressWakePress && pressed) {
      // The wake-up press is still down: do not emit PRESS or LONG_PRESS.
      g_suppressWakePress = true;
      btns[i].longSent = true;
    }
  }
  Serial.printf("[Input] Buttons initialized.%s\n",
                g_suppressWakePress ? " Wake press suppressed." : "");
}

void input_update() {
  unsigned long now = millis();
  for (int i = 0; i < BTN_ID_COUNT; i++) {
    bool reading = (digitalRead(btns[i].pin) == LOW); // active low
    if (reading != btns[i].lastReading) {
      btns[i].lastDebounceMs = now;
      btns[i].lastReading = reading;
    }

    if ((now - btns[i].lastDebounceMs) >= DEBOUNCE_MS) {
      if (reading != btns[i].stablePressed) {
        btns[i].stablePressed = reading;
        if (g_suppressWakePress && i == BTN_ID_LEFT) {
          // Swallow both edges of the press that caused the deep-sleep wake.
          // Clear the flag only when the button is actually released.
          if (!reading) g_suppressWakePress = false;
        } else {
          if (reading) {
            // pressed
            btns[i].pressedAtMs = now;
            btns[i].longSent = false;
            qPush({(ButtonId)i, BTN_PRESS});
          } else {
            // released
            qPush({(ButtonId)i, BTN_RELEASE});
          }
        }
      }
    }

    // long press: only while the button is physically still down.
    // Without the `reading` guard, a UI operation that blocks longer than
    // LONG_PRESS_MS creates a false long-press on the next input_update().
    if (reading && btns[i].stablePressed && !btns[i].longSent) {
      if ((now - btns[i].pressedAtMs) >= LONG_PRESS_MS) {
        btns[i].longSent = true;
        qPush({(ButtonId)i, BTN_LONG_PRESS});
      }
    }
  }
}

bool input_is_pressed(ButtonId id) {
  if (id >= BTN_ID_COUNT) return false;
  return btns[id].stablePressed;
}
