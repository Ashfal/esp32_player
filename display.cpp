#include "display.h"
#include "LGFX_Config.h"
#include <esp_heap_caps.h>
#include <esp32-hal-ledc.h>
#include <driver/rtc_io.h>

static LGFX tft;
static lv_disp_draw_buf_t draw_buf;
static lv_color_t *buf1 = nullptr;
static lv_color_t *buf2 = nullptr;
static uint8_t g_brightness = 200;
static uint8_t g_savedBrightness = 200;

static int g_screenTimeoutSec = 30;   // 0 = never
static uint32_t g_lastActivityMs = 0;
static bool g_screenOff = false;

LGFX& display_get_tft() { return tft; }

static void lvgl_flush_cb(lv_disp_drv_t *disp, const lv_area_t *area, lv_color_t *color_p) {
  uint32_t w = (area->x2 - area->x1 + 1);
  uint32_t h = (area->y2 - area->y1 + 1);

  tft.startWrite();
  tft.setAddrWindow(area->x1, area->y1, w, h);
  tft.writePixels((lgfx::rgb565_t *)&color_p->full, w * h);
  tft.endWrite();

  lv_disp_flush_ready(disp);
}

void display_init() {
  // After a deep-sleep wake, release the RTC hold used to keep TFT_BL LOW so
  // LovyanGFX can reattach its PWM channel to the backlight pin.
  rtc_gpio_hold_dis((gpio_num_t)TFT_BL_PIN);
  rtc_gpio_deinit((gpio_num_t)TFT_BL_PIN);

  tft.init();
  tft.setRotation(2); // rotate 180 derajat sesuai kemasan
  g_lastActivityMs = millis();
  tft.setBrightness(g_brightness);
  tft.fillScreen(TFT_BLACK);

  lv_init();

  size_t buf_pixels = SCREEN_WIDTH * LVGL_BUF_LINES;
  // Allocate in PSRAM if available
  buf1 = (lv_color_t *)heap_caps_malloc(buf_pixels * sizeof(lv_color_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  buf2 = (lv_color_t *)heap_caps_malloc(buf_pixels * sizeof(lv_color_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!buf1) buf1 = (lv_color_t *)heap_caps_malloc(buf_pixels * sizeof(lv_color_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!buf2) buf2 = (lv_color_t *)heap_caps_malloc(buf_pixels * sizeof(lv_color_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!buf1) {
    Serial.println("[Display] LVGL buffer alloc failed!");
    return;
  }

  if (buf2) {
    lv_disp_draw_buf_init(&draw_buf, buf1, buf2, buf_pixels);
  } else {
    lv_disp_draw_buf_init(&draw_buf, buf1, NULL, buf_pixels);
  }

  static lv_disp_drv_t disp_drv;
  lv_disp_drv_init(&disp_drv);
  disp_drv.hor_res = SCREEN_WIDTH;
  disp_drv.ver_res = SCREEN_HEIGHT;
  disp_drv.flush_cb = lvgl_flush_cb;
  disp_drv.draw_buf = &draw_buf;
  lv_disp_drv_register(&disp_drv);

  Serial.println("[Display] LVGL initialized.");
}

void display_loop() {
  lv_timer_handler();
}

void display_set_brightness(uint8_t value) {
  g_brightness = value;
  if (!g_screenOff) tft.setBrightness(g_brightness);
  else g_savedBrightness = g_brightness;
}

void display_set_screen_timeout(int seconds) {
  if (seconds < 0) seconds = 0;
  g_screenTimeoutSec = seconds;
  g_lastActivityMs = millis();
  // If user disables auto-off while screen is off, wake immediately.
  if (g_screenOff && seconds <= 0) {
    g_screenOff = false;
    tft.setBrightness(g_brightness);
  }
}

int display_get_screen_timeout() { return g_screenTimeoutSec; }

void display_note_activity() {
  // Reset idle timer only. Do NOT wake here; waking is explicit so the
  // wake-up button press can be swallowed by the input handler.
  g_lastActivityMs = millis();
}

void display_update_power() {
  if (g_screenOff || g_screenTimeoutSec <= 0) return;
  if ((uint32_t)(millis() - g_lastActivityMs) >= (uint32_t)g_screenTimeoutSec * 1000UL) {
    g_screenOff = true;
    g_savedBrightness = g_brightness;
    tft.setBrightness(0);   // backlight off only; audio continues
  }
}

bool display_is_screen_off() { return g_screenOff; }

void display_backlight_off() {
  g_screenOff = true;
  tft.setBrightness(0);
}

void display_prepare_deep_sleep() {
  g_screenOff = true;
  tft.setBrightness(0);

  // LEDC/PWM cannot be trusted while the digital domain is powered down.
  // Detach it and drive the pad directly from the always-on RTC controller.
  ledcDetach(TFT_BL_PIN);
  rtc_gpio_init((gpio_num_t)TFT_BL_PIN);
  rtc_gpio_set_direction((gpio_num_t)TFT_BL_PIN, RTC_GPIO_MODE_OUTPUT_ONLY);
  rtc_gpio_set_direction_in_sleep((gpio_num_t)TFT_BL_PIN, RTC_GPIO_MODE_OUTPUT_ONLY);
  rtc_gpio_set_level((gpio_num_t)TFT_BL_PIN, 0);
  rtc_gpio_hold_en((gpio_num_t)TFT_BL_PIN);
}

bool display_wake_if_asleep() {
  if (!g_screenOff) return false;
  g_screenOff = false;
  g_lastActivityMs = millis();
  tft.setBrightness(g_brightness);
  return true;  // caller should swallow the triggering input
}

uint8_t display_get_brightness() {
  return g_brightness;
}

float display_read_battery_voltage() {
  // GPIO35 is input-only, ADC1_CH7
  uint32_t mv = analogReadMilliVolts(PIN_BATTERY);
  // If analogReadMilliVolts not calibrated well, fallback to raw
  float v_adc = (mv > 0) ? (mv / 1000.0f) : (analogRead(PIN_BATTERY) * (BAT_ADC_REF / BAT_ADC_MAX));
  // voltage divider
  float v_bat = v_adc * ((BAT_R1 + BAT_R2) / BAT_R2);
  return v_bat;
}

int display_read_battery_percent() {
  float v = display_read_battery_voltage();
  float pct = (v - BAT_MIN_V) / (BAT_MAX_V - BAT_MIN_V) * 100.0f;
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  return (int)(pct + 0.5f);
}
