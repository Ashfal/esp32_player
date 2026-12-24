#include "ui.h"
#include "display.h"
#include "audio_player.h"
#include "bt_audio.h"
#include "bt_tx.h"
#include "settings_store.h"
#include "storage.h"
#include "level_meter.h"
#include <esp_sleep.h>
#include <driver/rtc_io.h>
#include <vector>
#include <algorithm>

// Forward declarations from main
extern void app_set_mode(AppMode mode);
extern AppMode app_get_mode();

// ---------- iPod Classic palette ----------
#define IPOD_BG        0x000000
#define IPOD_BAR       0x393939
#define IPOD_BAR_DIM   0x7A7A7A
#define IPOD_TEXT      0xF4F4F4
#define IPOD_DIM       0xA0A0A0
#define IPOD_BLUE      0x1555D8   // selected row background
#define IPOD_LINE      0x2C2C2C
#define IPOD_ART       0x545454
#define IPOD_RED       0xFF3B30

static lv_group_t *g_group = nullptr;

enum ScreenId {
  SCREEN_MAIN = 0,
  SCREEN_MUSIC,
  SCREEN_BROWSE,
  SCREEN_PLAYER,
  SCREEN_PLAYLIST,
  SCREEN_BT,
  SCREEN_BT_TX,
  SCREEN_SETTINGS,
  SCREEN_VALUE,
  SCREEN_EQ,
  SCREEN_POWER
};

static lv_obj_t *scr_main = nullptr;
static lv_obj_t *scr_music = nullptr;
static lv_obj_t *scr_browse = nullptr;
static lv_obj_t *scr_player = nullptr;
static lv_obj_t *scr_playlist = nullptr;
static lv_obj_t *scr_bt = nullptr;
static lv_obj_t *scr_bt_tx = nullptr;
static lv_obj_t *scr_settings = nullptr;
static lv_obj_t *scr_value = nullptr;
static lv_obj_t *scr_eq = nullptr;
static lv_obj_t *scr_power = nullptr;

static int g_batt = 100;
static int g_volume = AUDIO_DEFAULT_VOLUME;
static int g_brightnessLevel = 4; // 1..5
static int g_screenTimeout = 30; // seconds, 0 = never
static int g_eq_bass = 0, g_eq_mid = 0, g_eq_treb = 0;
static int g_valueTarget = 0; // 0 = brightness, 1 = volume, 2 = screen off

static const uint8_t kBrightnessLevels[5] = {40, 90, 140, 200, 255};

static int brightness_level_from_raw(int raw) {
  int best = 1;
  int bestDist = 9999;
  for (int i = 0; i < 5; i++) {
    int d = abs(raw - (int)kBrightnessLevels[i]);
    if (d < bestDist) { bestDist = d; best = i + 1; }
  }
  return best;
}

static uint8_t brightness_raw(int level) {
  if (level < 1) level = 1;
  if (level > 5) level = 5;
  return kBrightnessLevels[level - 1];
}

static char g_browsePath[MAX_PATH_LEN] = "/";
static std::vector<DirEntry> g_browseEntries;
static const int ROWS_PER_PAGE = 12;   // keep LVGL object count bounded
static int g_browsePage = 0;
static int g_playlistPage = 0;
static ScreenId g_screen = SCREEN_MAIN;
static uint32_t g_lastScreenChangeMs = 0;

// Widget pointers (valid only while their screen is alive)
static lv_obj_t *lbl_batt = nullptr;
static lv_obj_t *lbl_track = nullptr;
static lv_obj_t *lbl_album = nullptr;
static lv_obj_t *lbl_state = nullptr;
static lv_obj_t *lbl_time = nullptr;
static lv_obj_t *lbl_play_icon = nullptr;
static lv_obj_t *bar_progress = nullptr;
static lv_obj_t *vu_meter = nullptr;

static lv_obj_t *lbl_bt_status = nullptr;
static lv_obj_t *lbl_bt_device = nullptr;
static lv_obj_t *vu_bt = nullptr;

static lv_obj_t *lbl_tx_output = nullptr;
static lv_obj_t *lbl_tx_status = nullptr;
static lv_obj_t *lbl_tx_target = nullptr;
static std::vector<BtTxDevice> g_txDevices;
static uint32_t g_txDevVersion = 0;
static int g_txFocusIdx = 0;

static lv_obj_t *value_slider = nullptr;
static lv_obj_t *lbl_value = nullptr;

static lv_obj_t *slider_bass = nullptr;
static lv_obj_t *slider_mid = nullptr;
static lv_obj_t *slider_treb = nullptr;
static lv_obj_t *lbl_bass_val = nullptr;
static lv_obj_t *lbl_mid_val = nullptr;
static lv_obj_t *lbl_treb_val = nullptr;

static void show_main();
static void show_music();
static void show_browse();
static void show_player();
static void show_playlist();
static void show_bt();
static void show_bt_tx();
static void show_settings();
static void show_value(int target);
static void show_eq();
static void show_power();
static void go_back();

// ---------- Styles ----------
static lv_style_t st_screen, st_bar, st_bar_text, st_row, st_row_focus;
static lv_style_t st_row_label, st_dim, st_sep, st_scrub, st_scrub_ind;
static lv_style_t st_btn, st_btn_focus, st_slider_knob, st_msgbox;
static bool styles_ready = false;

static void init_styles() {
  if (styles_ready) return;

  lv_style_init(&st_screen);
  lv_style_set_bg_color(&st_screen, lv_color_hex(IPOD_BG));
  lv_style_set_bg_opa(&st_screen, LV_OPA_COVER);
  lv_style_set_text_color(&st_screen, lv_color_hex(IPOD_TEXT));
  lv_style_set_pad_all(&st_screen, 0);
  lv_style_set_border_width(&st_screen, 0);

  lv_style_init(&st_bar);
  lv_style_set_bg_color(&st_bar, lv_color_hex(IPOD_BAR));
  lv_style_set_bg_opa(&st_bar, LV_OPA_COVER);
  lv_style_set_radius(&st_bar, 0);
  lv_style_set_pad_all(&st_bar, 0);
  lv_style_set_border_width(&st_bar, 0);

  lv_style_init(&st_bar_text);
  lv_style_set_text_color(&st_bar_text, lv_color_hex(0xFFFFFF));
  lv_style_set_text_font(&st_bar_text, &lv_font_montserrat_16);

  lv_style_init(&st_row);
  lv_style_set_bg_color(&st_row, lv_color_hex(IPOD_BG));
  lv_style_set_bg_opa(&st_row, LV_OPA_COVER);
  lv_style_set_radius(&st_row, 0);
  lv_style_set_border_width(&st_row, 0);
  lv_style_set_pad_all(&st_row, 0);
  lv_style_set_pad_left(&st_row, 10);
  lv_style_set_pad_right(&st_row, 10);
  lv_style_set_text_color(&st_row, lv_color_hex(IPOD_TEXT));

  lv_style_init(&st_row_focus);
  lv_style_set_bg_color(&st_row_focus, lv_color_hex(IPOD_BLUE));
  lv_style_set_text_color(&st_row_focus, lv_color_hex(0xFFFFFF));

  lv_style_init(&st_row_label);
  lv_style_set_text_color(&st_row_label, lv_color_hex(IPOD_TEXT));
  lv_style_set_text_font(&st_row_label, &lv_font_montserrat_14);

  lv_style_init(&st_dim);
  lv_style_set_text_color(&st_dim, lv_color_hex(IPOD_DIM));
  lv_style_set_text_font(&st_dim, &lv_font_montserrat_14);

  lv_style_init(&st_sep);
  lv_style_set_bg_color(&st_sep, lv_color_hex(IPOD_LINE));
  lv_style_set_bg_opa(&st_sep, LV_OPA_COVER);
  lv_style_set_radius(&st_sep, 0);
  lv_style_set_border_width(&st_sep, 0);

  lv_style_init(&st_scrub);
  lv_style_set_bg_color(&st_scrub, lv_color_hex(0x4A4A4A));
  lv_style_set_radius(&st_scrub, 3);
  lv_style_init(&st_scrub_ind);
  lv_style_set_bg_color(&st_scrub_ind, lv_color_hex(0xFFFFFF));
  lv_style_set_radius(&st_scrub_ind, 3);

  lv_style_init(&st_btn);
  lv_style_set_bg_color(&st_btn, lv_color_hex(0x1C1C1C));
  lv_style_set_bg_opa(&st_btn, LV_OPA_COVER);
  lv_style_set_radius(&st_btn, 4);
  lv_style_set_border_width(&st_btn, 1);
  lv_style_set_border_color(&st_btn, lv_color_hex(0x555555));
  lv_style_set_text_color(&st_btn, lv_color_hex(IPOD_TEXT));
  lv_style_set_pad_all(&st_btn, 4);

  lv_style_init(&st_btn_focus);
  lv_style_set_bg_color(&st_btn_focus, lv_color_hex(IPOD_BLUE));
  lv_style_set_border_color(&st_btn_focus, lv_color_hex(0xFFFFFF));
  lv_style_set_text_color(&st_btn_focus, lv_color_hex(0xFFFFFF));

  lv_style_init(&st_slider_knob);
  lv_style_set_bg_color(&st_slider_knob, lv_color_hex(0xFFFFFF));
  lv_style_set_radius(&st_slider_knob, 4);
  lv_style_set_pad_all(&st_slider_knob, 4);

  lv_style_init(&st_msgbox);
  lv_style_set_bg_color(&st_msgbox, lv_color_hex(0x101010));
  lv_style_set_text_color(&st_msgbox, lv_color_hex(IPOD_TEXT));
  lv_style_set_border_color(&st_msgbox, lv_color_hex(IPOD_BLUE));
  lv_style_set_border_width(&st_msgbox, 2);

  styles_ready = true;
}

// ---------- Widget helpers ----------
static lv_obj_t* ipod_screen(const char *title) {
  lv_obj_t *scr = lv_obj_create(NULL);
  lv_obj_add_style(scr, &st_screen, 0);
  lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_t *bar = lv_obj_create(scr);
  lv_obj_set_size(bar, SCREEN_WIDTH, 30);
  lv_obj_set_pos(bar, 0, 0);
  lv_obj_add_style(bar, &st_bar, 0);
  lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_t *t = lv_label_create(bar);
  lv_label_set_text(t, title);
  lv_obj_add_style(t, &st_bar_text, 0);
  lv_obj_align(t, LV_ALIGN_CENTER, 0, 0);

  lbl_batt = lv_label_create(bar);
  lv_label_set_text_fmt(lbl_batt, "%d%%", g_batt);
  lv_obj_set_style_text_font(lbl_batt, &lv_font_montserrat_14, 0);
  lv_obj_set_style_text_color(lbl_batt, lv_color_hex(0xFFFFFF), 0);
  lv_obj_align(lbl_batt, LV_ALIGN_RIGHT_MID, -8, 0);
  if (g_batt <= 20) lv_obj_set_style_text_color(lbl_batt, lv_color_hex(IPOD_RED), 0);

  return scr;
}

static lv_obj_t* make_list(lv_obj_t *parent, lv_coord_t y, lv_coord_t h) {
  lv_obj_t *list = lv_obj_create(parent);
  lv_obj_set_size(list, SCREEN_WIDTH, h);
  lv_obj_set_pos(list, 0, y);
  lv_obj_add_style(list, &st_screen, 0);
  lv_obj_set_layout(list, LV_LAYOUT_FLEX);
  lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scroll_dir(list, LV_DIR_VER);
  lv_obj_set_style_width(list, 4, LV_PART_SCROLLBAR);
  lv_obj_set_style_bg_color(list, lv_color_hex(IPOD_BLUE), LV_PART_SCROLLBAR);
  lv_obj_set_style_bg_opa(list, LV_OPA_COVER, LV_PART_SCROLLBAR);
  return list;
}

static lv_obj_t* add_row(lv_obj_t *list, const char *text, lv_event_cb_t cb,
                         void *ud, const char *value, bool chevron,
                         bool separator) {
  lv_obj_t *btn = lv_btn_create(list);
  lv_obj_set_width(btn, SCREEN_WIDTH);
  lv_obj_set_height(btn, 34);
  lv_obj_add_style(btn, &st_row, 0);
  lv_obj_add_style(btn, &st_row_focus, LV_STATE_FOCUSED);
  if (cb) lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, ud);

  lv_obj_t *lbl = lv_label_create(btn);
  lv_label_set_text(lbl, text);
  // DOT avoids one running animation per row (important for long lists).
  lv_label_set_long_mode(lbl, LV_LABEL_LONG_DOT);
  lv_obj_set_width(lbl, chevron || value ? 160 : 210);
  lv_obj_align(lbl, LV_ALIGN_LEFT_MID, 0, 0);
  lv_obj_add_style(lbl, &st_row_label, 0);

  if (value) {
    lv_obj_t *v = lv_label_create(btn);
    lv_label_set_text(v, value);
    lv_obj_align(v, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_style(v, &st_dim, 0);
  } else if (chevron) {
    lv_obj_t *c = lv_label_create(btn);
    lv_label_set_text(c, LV_SYMBOL_RIGHT);
    lv_obj_align(c, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_add_style(c, &st_dim, 0);
  }

  if (separator) {
    lv_obj_t *line = lv_obj_create(list);
    lv_obj_set_size(line, SCREEN_WIDTH, 1);
    lv_obj_add_style(line, &st_sep, 0);
    lv_obj_clear_flag(line, LV_OBJ_FLAG_SCROLLABLE);
  }

  if (g_group) lv_group_add_obj(g_group, btn);
  return btn;
}

static lv_obj_t* make_button(lv_obj_t *parent, const char *text,
                             lv_coord_t x, lv_coord_t y,
                             lv_coord_t w, lv_coord_t h,
                             lv_event_cb_t cb, void *ud = nullptr) {
  lv_obj_t *btn = lv_btn_create(parent);
  lv_obj_set_size(btn, w, h);
  lv_obj_set_pos(btn, x, y);
  lv_obj_add_style(btn, &st_btn, 0);
  lv_obj_add_style(btn, &st_btn_focus, LV_STATE_FOCUSED);
  lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, ud);
  lv_obj_t *l = lv_label_create(btn);
  lv_label_set_text(l, text);
  lv_obj_center(l);
  if (g_group) lv_group_add_obj(g_group, btn);
  return btn;
}

static lv_obj_t* make_label(lv_obj_t *parent, const char *text,
                            lv_coord_t x, lv_coord_t y, bool dim = false) {
  lv_obj_t *l = lv_label_create(parent);
  lv_label_set_text(l, text);
  lv_obj_set_pos(l, x, y);
  lv_obj_add_style(l, dim ? &st_dim : &st_row_label, 0);
  return l;
}

static void clear_group() { if (g_group) lv_group_remove_all_objs(g_group); }
static void focus_obj(lv_obj_t *obj) { if (g_group && obj) lv_group_focus_obj(obj); }
static void set_active_screen(lv_obj_t *scr, ScreenId id) {
  g_screen = id;
  g_lastScreenChangeMs = millis();
  lv_scr_load(scr);
}

// ---------- VU meter (iPod-style blue/white segments) ----------
static void vu_draw_cb(lv_event_t *e) {
  lv_obj_t *obj = (lv_obj_t*)lv_event_get_target(e);
  if (obj != vu_meter && obj != vu_bt) return;
  lv_draw_ctx_t *draw_ctx = lv_event_get_draw_ctx(e);
  lv_area_t coords;
  lv_obj_get_coords(obj, &coords);

  lv_draw_rect_dsc_t bg;
  lv_draw_rect_dsc_init(&bg);
  bg.bg_color = lv_color_hex(0x0A0A0A);
  bg.bg_opa = LV_OPA_COVER;
  bg.radius = 2;
  lv_draw_rect(draw_ctx, &bg, &coords);

  const int n = 20;
  const int pad = 5;
  int w = lv_area_get_width(&coords) - pad * 2;
  int h = lv_area_get_height(&coords) - pad * 2;
  float lvl = constrain(LevelMeter::level(), 0.0f, 1.0f);
  float pk = constrain(LevelMeter::peak(), 0.0f, 1.0f);
  int lit = (int)(lvl * n);
  int peakIdx = (int)(pk * n) - 1;

  int segW = (w - (n - 1) * 2) / n;
  for (int i = 0; i < n; i++) {
    lv_area_t seg;
    seg.x1 = coords.x1 + pad + i * (segW + 2);
    seg.x2 = seg.x1 + segW - 1;
    seg.y1 = coords.y1 + pad;
    seg.y2 = coords.y1 + pad + h - 1;

    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_COVER;
    d.radius = 1;
    if (i < lit) {
      d.bg_color = lv_color_hex(i < 14 ? IPOD_BLUE : 0xFFFFFF);
    } else {
      d.bg_color = lv_color_hex(0x1E1E1E);
    }
    lv_draw_rect(draw_ctx, &d, &seg);

    if (i == peakIdx && i >= lit) {
      d.bg_color = lv_color_hex(0xFFFFFF);
      d.bg_opa = LV_OPA_50;
      lv_draw_rect(draw_ctx, &d, &seg);
    }
  }
}

static lv_obj_t* make_vu(lv_obj_t *parent, lv_coord_t x, lv_coord_t y,
                         lv_coord_t w, lv_coord_t h) {
  lv_obj_t *vu = lv_obj_create(parent);
  lv_obj_set_size(vu, w, h);
  lv_obj_set_pos(vu, x, y);
  lv_obj_add_style(vu, &st_btn, 0);
  lv_obj_clear_flag(vu, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(vu, vu_draw_cb, LV_EVENT_DRAW_MAIN, nullptr);
  return vu;
}

static String fmtTime(uint32_t sec) {
  char buf[16];
  snprintf(buf, sizeof(buf), "%02lu:%02lu",
           (unsigned long)(sec / 60), (unsigned long)(sec % 60));
  return String(buf);
}

// ================= MAIN MENU =================
static void main_music_cb(lv_event_t *e) { if (lv_event_get_code(e) == LV_EVENT_CLICKED) show_music(); }
static void main_player_cb(lv_event_t *e) { if (lv_event_get_code(e) == LV_EVENT_CLICKED) show_player(); }
static void main_bt_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
  app_set_mode(MODE_BLUETOOTH);
  show_bt();
}
static void main_settings_cb(lv_event_t *e) { if (lv_event_get_code(e) == LV_EVENT_CLICKED) show_settings(); }

static void build_main_screen() {
  scr_main = ipod_screen("iPod");
  clear_group();
  lv_obj_t *list = make_list(scr_main, 30, 210);
  lv_obj_t *r1 = add_row(list, "Music", main_music_cb, nullptr, nullptr, true, true);
  add_row(list, "Now Playing", main_player_cb, nullptr, nullptr, true, true);
  add_row(list, "Bluetooth", main_bt_cb, nullptr, nullptr, true, true);
  add_row(list, "Settings", main_settings_cb, nullptr, nullptr, true, false);
  focus_obj(r1);
}

// ================= MUSIC MENU =================
static void music_folders_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
  strncpy(g_browsePath, "/", MAX_PATH_LEN - 1);
  g_browsePath[MAX_PATH_LEN - 1] = 0;
  g_browsePage = 0;
  show_browse();
}
static void music_songs_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
  g_playlistPage = 0;
  show_playlist();
}
static void music_shuffle_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
  int count = audio_player_playlist_count();
  if (count > 0) {
    app_set_mode(MODE_PLAYER);
    audio_player_play_index(random(0, count));
    show_player();
  }
}
static void music_back_cb(lv_event_t *e) { if (lv_event_get_code(e) == LV_EVENT_CLICKED) show_main(); }

static void build_music_screen() {
  scr_music = ipod_screen("Music");
  clear_group();
  lv_obj_t *list = make_list(scr_music, 30, 210);
  lv_obj_t *r1 = add_row(list, "Folders", music_folders_cb, nullptr, nullptr, true, true);
  add_row(list, "All Songs", music_songs_cb, nullptr, nullptr, true, true);
  add_row(list, "Shuffle Songs", music_shuffle_cb, nullptr, nullptr, false, true);
  add_row(list, "Back", music_back_cb, nullptr, nullptr, false, false);
  focus_obj(r1);
}

// ================= FOLDER BROWSER =================
static void browse_up() {
  if (strcmp(g_browsePath, "/") == 0) { show_music(); return; }
  String parent = storage_parent_path(g_browsePath);
  if (parent == String(g_browsePath)) { show_music(); return; }
  strncpy(g_browsePath, parent.c_str(), MAX_PATH_LEN - 1);
  g_browsePath[MAX_PATH_LEN - 1] = 0;
  show_browse();
}

static void browse_back_cb(lv_event_t *e) { if (lv_event_get_code(e) == LV_EVENT_CLICKED) browse_up(); }
static void browse_item_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
  int idx = (int)(intptr_t)lv_event_get_user_data(e);
  if (idx < 0 || idx >= (int)g_browseEntries.size()) return;
  const DirEntry &entry = g_browseEntries[idx];
  if (entry.isDir) {
    strncpy(g_browsePath, entry.path, MAX_PATH_LEN - 1);
    g_browsePath[MAX_PATH_LEN - 1] = 0;
    g_browsePage = 0;
    show_browse();
  } else {
    app_set_mode(MODE_PLAYER);
    audio_player_play_file(entry.path);
    show_player();
  }
}

static void browse_prev_page_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
  if (g_browsePage > 0) { g_browsePage--; show_browse(); }
}
static void browse_next_page_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
  int pages = ((int)g_browseEntries.size() + ROWS_PER_PAGE - 1) / ROWS_PER_PAGE;
  if (g_browsePage + 1 < pages) { g_browsePage++; show_browse(); }
}

static void build_browse_screen() {
  const char *base = storage_basename(g_browsePath);
  String title = strcmp(g_browsePath, "/") == 0 ? String("Folders") : String(base);
  if (title.length() > 20) title = title.substring(0, 20);
  scr_browse = ipod_screen(title.c_str());
  clear_group();

  lv_obj_t *list = make_list(scr_browse, 30, 210);
  lv_obj_t *r0 = add_row(list, "<< Back", browse_back_cb, nullptr, nullptr, false, true);

  g_browseEntries.clear();
  storage_list_dir(g_browsePath, g_browseEntries);

  int count = (int)g_browseEntries.size();
  int pages = (count + ROWS_PER_PAGE - 1) / ROWS_PER_PAGE;
  if (g_browsePage >= pages) g_browsePage = pages ? pages - 1 : 0;

  if (g_browsePage > 0) {
    add_row(list, "<< Prev page", browse_prev_page_cb, nullptr, nullptr, false, true);
  }

  int start = g_browsePage * ROWS_PER_PAGE;
  int end = std::min(start + ROWS_PER_PAGE, count);
  for (int i = start; i < end; i++) {
    add_row(list, g_browseEntries[i].name, browse_item_cb,
            (void*)(intptr_t)i, nullptr, g_browseEntries[i].isDir, true);
  }
  if (g_browsePage + 1 < pages) {
    add_row(list, "Next page >>", browse_next_page_cb, nullptr, nullptr, true, true);
  }
  if (count == 0) {
    make_label(list, "No audio files here", 10, 4, true);
  }
  focus_obj(r0);
}

// ================= NOW PLAYING =================
static void player_prev_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
  app_set_mode(MODE_PLAYER);
  audio_player_prev();
  ui_update_player_status();
}
static void player_play_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
  app_set_mode(MODE_PLAYER);
  audio_player_toggle_play();
  ui_update_player_status();
}
static void player_next_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
  app_set_mode(MODE_PLAYER);
  audio_player_next();
  ui_update_player_status();
}
static void player_songs_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
  g_playlistPage = 0;
  show_playlist();
}
static void player_menu_cb(lv_event_t *e) { if (lv_event_get_code(e) == LV_EVENT_CLICKED) show_main(); }

static void build_player_screen() {
  scr_player = ipod_screen("Now Playing");
  clear_group();

  // Album art placeholder
  lv_obj_t *art = lv_obj_create(scr_player);
  lv_obj_set_size(art, 72, 72);
  lv_obj_set_pos(art, 12, 40);
  lv_obj_set_style_bg_color(art, lv_color_hex(IPOD_ART), 0);
  lv_obj_set_style_radius(art, 4, 0);
  lv_obj_set_style_border_width(art, 1, 0);
  lv_obj_set_style_border_color(art, lv_color_hex(0x777777), 0);
  lv_obj_clear_flag(art, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_t *artIcon = lv_label_create(art);
  lv_label_set_text(artIcon, LV_SYMBOL_AUDIO);
  lv_obj_set_style_text_color(artIcon, lv_color_hex(0xDDDDDD), 0);
  lv_obj_center(artIcon);

  lbl_track = lv_label_create(scr_player);
  lv_label_set_text(lbl_track, audio_player_current_name());
  lv_label_set_long_mode(lbl_track, LV_LABEL_LONG_SCROLL_CIRCULAR);
  lv_obj_set_width(lbl_track, 146);
  lv_obj_set_pos(lbl_track, 92, 44);
  lv_obj_add_style(lbl_track, &st_row_label, 0);

  lbl_album = lv_label_create(scr_player);
  const char *path = audio_player_current_path();
  String folder = path[0] ? storage_basename(storage_parent_path(path).c_str()) : String("");
  lv_label_set_text(lbl_album, folder.length() ? folder.c_str() : "SD Card");
  lv_label_set_long_mode(lbl_album, LV_LABEL_LONG_DOT);
  lv_obj_set_width(lbl_album, 146);
  lv_obj_set_pos(lbl_album, 92, 66);
  lv_obj_add_style(lbl_album, &st_dim, 0);

  lbl_state = lv_label_create(scr_player);
  lv_label_set_text(lbl_state, "STOPPED");
  lv_obj_set_pos(lbl_state, 92, 88);
  lv_obj_add_style(lbl_state, &st_dim, 0);

  // VU meter
  make_label(scr_player, "VU", 12, 118, true);
  vu_meter = make_vu(scr_player, 36, 116, 192, 16);

  // Scrubber
  bar_progress = lv_bar_create(scr_player);
  lv_obj_set_size(bar_progress, 216, 6);
  lv_obj_set_pos(bar_progress, 12, 140);
  lv_bar_set_range(bar_progress, 0, 1000);
  lv_bar_set_value(bar_progress, 0, LV_ANIM_OFF);
  lv_obj_add_style(bar_progress, &st_scrub, LV_PART_MAIN);
  lv_obj_add_style(bar_progress, &st_scrub_ind, LV_PART_INDICATOR);

  lbl_time = lv_label_create(scr_player);
  lv_label_set_text(lbl_time, "00:00");
  lv_obj_set_pos(lbl_time, 12, 152);
  lv_obj_add_style(lbl_time, &st_dim, 0);

  // Transport buttons
  lv_obj_t *bPrev = make_button(scr_player, LV_SYMBOL_PREV, 12, 176, 60, 34, player_prev_cb);
  lv_obj_t *bPlay = make_button(scr_player, LV_SYMBOL_PLAY, 84, 176, 72, 34, player_play_cb);
  lbl_play_icon = lv_label_create(bPlay);
  lv_label_set_text(lbl_play_icon, LV_SYMBOL_PLAY);
  lv_obj_center(lbl_play_icon);
  lv_obj_add_style(lbl_play_icon, &st_row_label, 0);
  // Replace the text created by make_button with our tracked label
  lv_obj_del(lv_obj_get_child(bPlay, 0));
  lv_obj_t *bNext = make_button(scr_player, LV_SYMBOL_NEXT, 168, 176, 60, 34, player_next_cb);
  (void)bPrev; (void)bNext;

  make_button(scr_player, "Songs", 12, 216, 104, 18, player_songs_cb);
  make_button(scr_player, "Menu", 124, 216, 104, 18, player_menu_cb);

  focus_obj(bPlay);
  ui_update_player_status();
}

// ================= PLAYLIST =================
static void playlist_back_cb(lv_event_t *e) { if (lv_event_get_code(e) == LV_EVENT_CLICKED) show_player(); }
static void playlist_item_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
  int idx = (int)(intptr_t)lv_event_get_user_data(e);
  app_set_mode(MODE_PLAYER);
  audio_player_play_index(idx);
  show_player();
}

static void playlist_prev_page_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
  if (g_playlistPage > 0) { g_playlistPage--; show_playlist(); }
}
static void playlist_next_page_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
  int count = audio_player_playlist_count();
  int pages = (count + ROWS_PER_PAGE - 1) / ROWS_PER_PAGE;
  if (g_playlistPage + 1 < pages) { g_playlistPage++; show_playlist(); }
}

static void build_playlist_screen() {
  scr_playlist = ipod_screen("Songs");
  clear_group();
  lv_obj_t *list = make_list(scr_playlist, 30, 210);
  lv_obj_t *r0 = add_row(list, "<< Now Playing", playlist_back_cb, nullptr, nullptr, false, true);

  audio_player_lock();
  int count = (int)audio_player_playlist().size();
  std::vector<String> names;
  names.reserve(count);
  for (int i = 0; i < count; i++) names.push_back(String(audio_player_playlist()[i].name));
  audio_player_unlock();

  int pages = (count + ROWS_PER_PAGE - 1) / ROWS_PER_PAGE;
  if (g_playlistPage >= pages) g_playlistPage = pages ? pages - 1 : 0;
  if (g_playlistPage > 0) {
    add_row(list, "<< Prev page", playlist_prev_page_cb, nullptr, nullptr, false, true);
  }

  if (count == 0) {
    make_label(list, "No songs on SD card", 10, 6, true);
  } else {
    char buf[MAX_NAME_LEN + 8];
    int start = g_playlistPage * ROWS_PER_PAGE;
    int end = std::min(start + ROWS_PER_PAGE, count);
    for (int i = start; i < end; i++) {
      snprintf(buf, sizeof(buf), "%02d  %s", i + 1, names[i].c_str());
      add_row(list, buf, playlist_item_cb, (void*)(intptr_t)i, nullptr, false, true);
    }
  }
  if (g_playlistPage + 1 < pages) {
    add_row(list, "Next page >>", playlist_next_page_cb, nullptr, nullptr, true, true);
  }
  focus_obj(r0);
}

// ================= BLUETOOTH =================
static void bt_back_cb(lv_event_t *e) { if (lv_event_get_code(e) == LV_EVENT_CLICKED) show_main(); }
static void bt_restart_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
  bt_audio_stop();
  delay(100);
  bt_audio_start();
}

static void build_bt_screen() {
  scr_bt = ipod_screen("Bluetooth");
  clear_group();
  lv_obj_t *list = make_list(scr_bt, 30, 146);

  // Keep pointers to the value labels so they can be refreshed periodically.
  lv_obj_t *deviceRow = add_row(list, "Device", nullptr, nullptr,
                                bt_audio_device_name(), false, true);
  if (deviceRow && lv_obj_get_child_cnt(deviceRow) > 1)
    lbl_bt_device = lv_obj_get_child(deviceRow, 1);

  lv_obj_t *statusRow = add_row(list, "Status", nullptr, nullptr,
                                bt_audio_status(), false, true);
  if (statusRow && lv_obj_get_child_cnt(statusRow) > 1)
    lbl_bt_status = lv_obj_get_child(statusRow, 1);

  lv_obj_t *r = add_row(list, "Restart Audio", bt_restart_cb, nullptr, nullptr, false, true);
  add_row(list, "Back", bt_back_cb, nullptr, nullptr, false, false);

  make_label(scr_bt, "VU", 12, 186, true);
  vu_bt = make_vu(scr_bt, 36, 184, 192, 18);
  make_label(scr_bt, "Pair from phone: ESP32-Player", 12, 210, true);

  focus_obj(r);
}

// ================= SETTINGS =================
static void settings_bri_cb(lv_event_t *e) { if (lv_event_get_code(e) == LV_EVENT_CLICKED) show_value(0); }
static void settings_vol_cb(lv_event_t *e) { if (lv_event_get_code(e) == LV_EVENT_CLICKED) show_value(1); }
static void settings_scr_cb(lv_event_t *e) { if (lv_event_get_code(e) == LV_EVENT_CLICKED) show_value(2); }
static void settings_eq_cb(lv_event_t *e) { if (lv_event_get_code(e) == LV_EVENT_CLICKED) show_eq(); }
static void settings_bt_tx_cb(lv_event_t *e) {
  if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
    g_txFocusIdx = 0;
    show_bt_tx();
  }
}
static void settings_power_cb(lv_event_t *e) { if (lv_event_get_code(e) == LV_EVENT_CLICKED) show_power(); }
static void settings_back_cb(lv_event_t *e) { if (lv_event_get_code(e) == LV_EVENT_CLICKED) show_main(); }

static String fmtScreenTimeout(int sec) {
  if (sec <= 0) return String("Never");
  if (sec < 60) return String(sec) + "s";
  if (sec % 60 == 0) return String(sec / 60) + "m";
  return String(sec) + "s";
}

static void build_settings_screen() {
  char buf[24];
  scr_settings = ipod_screen("Settings");
  clear_group();
  lv_obj_t *list = make_list(scr_settings, 30, 210);
  snprintf(buf, sizeof(buf), "%d/5", g_brightnessLevel);
  add_row(list, "Brightness", settings_bri_cb, nullptr, buf, true, true);
  snprintf(buf, sizeof(buf), "%d", g_volume);
  add_row(list, "Volume", settings_vol_cb, nullptr, buf, true, true);
  String st = fmtScreenTimeout(g_screenTimeout);
  add_row(list, "Screen Off", settings_scr_cb, nullptr, st.c_str(), true, true);
  add_row(list, "Equalizer", settings_eq_cb, nullptr, nullptr, true, true);
  const char *txLabel = !bt_tx_is_enabled() ? "Off"
                        : bt_tx_is_connected() ? "On" : "Wait";
  add_row(list, "BT Transmitter", settings_bt_tx_cb, nullptr, txLabel, true, true);
  add_row(list, "Turn Off", settings_power_cb, nullptr, nullptr, true, true);
  add_row(list, "Back", settings_back_cb, nullptr, nullptr, false, false);
  focus_obj(lv_obj_get_child(list, 0));
}

// ================= BT TRANSMITTER (A2DP SOURCE) =================
static void bt_tx_toggle_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
  bool next = !bt_tx_is_enabled();
  if (next && app_get_mode() != MODE_PLAYER) {
    // Switching to MODE_PLAYER stops BT sink first, then auto-starts BT TX.
    bt_tx_set_enabled(true);
    app_set_mode(MODE_PLAYER);
  } else {
    bt_tx_set_enabled(next);
  }
  show_bt_tx();
}

static void bt_tx_scan_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
  if (app_get_mode() != MODE_PLAYER) {
    bt_tx_set_enabled(true);
    app_set_mode(MODE_PLAYER);
  }
  bt_tx_scan();
  show_bt_tx();
}

static void bt_tx_forget_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
  bt_tx_forget_device();
  show_bt_tx();
}

static void bt_tx_device_cb(lv_event_t *e) {
  if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
  int idx = (int)(intptr_t)lv_event_get_user_data(e);
  if (idx < 0 || idx >= (int)g_txDevices.size()) return;
  bt_tx_connect_device(g_txDevices[idx].bda, g_txDevices[idx].name);
  show_bt_tx();
}

static void bt_tx_back_cb(lv_event_t *e) {
  if (lv_event_get_code(e) == LV_EVENT_CLICKED) show_settings();
}

static void build_bt_tx_screen() {
  scr_bt_tx = ipod_screen("BT Transmitter");
  clear_group();
  lv_obj_t *list = make_list(scr_bt_tx, 30, 210);
  std::vector<lv_obj_t *> rows;

  bool en = bt_tx_is_enabled();
  lv_obj_t *outRow = add_row(list, "Output", bt_tx_toggle_cb, nullptr,
                             en ? "BT TX" : "Speaker", false, true);
  rows.push_back(outRow);
  if (outRow && lv_obj_get_child_cnt(outRow) > 1)
    lbl_tx_output = lv_obj_get_child(outRow, 1);

  char statusBuf[48];
  bt_tx_get_status(statusBuf, sizeof(statusBuf));
  lv_obj_t *statusRow = add_row(list, "Status", nullptr, nullptr,
                                statusBuf, false, true);
  rows.push_back(statusRow);
  if (statusRow && lv_obj_get_child_cnt(statusRow) > 1)
    lbl_tx_status = lv_obj_get_child(statusRow, 1);

  char targetBuf[MAX_NAME_LEN];
  bt_tx_get_target_name(targetBuf, sizeof(targetBuf));
  lv_obj_t *targetRow = add_row(list, "Paired", nullptr, nullptr,
                                targetBuf, false, true);
  rows.push_back(targetRow);
  if (targetRow && lv_obj_get_child_cnt(targetRow) > 1) {
    lbl_tx_target = lv_obj_get_child(targetRow, 1);
    lv_label_set_long_mode(lbl_tx_target, LV_LABEL_LONG_DOT);
    lv_obj_set_width(lbl_tx_target, 120);
    lv_obj_set_style_text_align(lbl_tx_target, LV_TEXT_ALIGN_RIGHT, 0);
  }

  rows.push_back(add_row(list, bt_tx_is_scanning() ? "Rescan TWS" : "Scan Devices",
                         bt_tx_scan_cb, nullptr, nullptr, false, true));

  if (bt_tx_has_saved_device() || bt_tx_is_connected()) {
    rows.push_back(add_row(list, "Forget Device", bt_tx_forget_cb, nullptr, nullptr, false, true));
  }

  g_txDevVersion = bt_tx_devices_version();
  bt_tx_get_devices(g_txDevices);
  if (bt_tx_is_active()) {
    char rssiBuf[16];
    for (int i = 0; i < (int)g_txDevices.size(); i++) {
      snprintf(rssiBuf, sizeof(rssiBuf), "%ddB", g_txDevices[i].rssi);
      rows.push_back(add_row(list, g_txDevices[i].name, bt_tx_device_cb,
                             (void *)(intptr_t)i, rssiBuf, false, true));
    }
  }

  rows.push_back(add_row(list, "Back", bt_tx_back_cb, nullptr, nullptr, false, false));

  int focusIdx = g_txFocusIdx;
  if (focusIdx < 0) focusIdx = 0;
  if (focusIdx >= (int)rows.size()) focusIdx = (int)rows.size() - 1;
  g_txFocusIdx = focusIdx;
  focus_obj(rows[focusIdx]);
}

// ================= VALUE EDITOR (brightness / volume / screen off) =================
static void value_refresh_label() {
  if (!lbl_value) return;
  if (g_valueTarget == 2) {
    String s = fmtScreenTimeout(g_screenTimeout);
    lv_label_set_text(lbl_value, s.c_str());
  } else if (g_valueTarget == 0) {
    lv_label_set_text_fmt(lbl_value, "Level %d/5", g_brightnessLevel);
  } else {
    lv_label_set_text_fmt(lbl_value, "%d", g_volume);
  }
}

static void value_changed_cb(lv_event_t *e) {
  if (!value_slider) return;
  int v = (int)lv_slider_get_value(value_slider);
  if (g_valueTarget == 0) {
    g_brightnessLevel = constrain(v, 1, 5);
    uint8_t raw = brightness_raw(g_brightnessLevel);
    display_set_brightness(raw);
    settings_set_brightness(raw);  // store raw PWM for display
  } else if (g_valueTarget == 1) {
    g_volume = v;
    audio_player_set_volume(v);
    bt_audio_set_volume(v);
    settings_set_volume(v);
  } else {
    // Screen timeout in 15s steps; 0 = Never.
    v = (v / 15) * 15;
    if (lv_slider_get_value(value_slider) != v) lv_slider_set_value(value_slider, v, LV_ANIM_OFF);
    g_screenTimeout = v;
    display_set_screen_timeout(v);
    settings_set_screen_off(v);
  }
  value_refresh_label();
  (void)e;
}

static void value_step(int dir) {
  if (!value_slider) return;
  int step = (g_valueTarget == 2) ? 15 : 1;
  int v = (int)lv_slider_get_value(value_slider) + (dir * step);
  int minv = (int)lv_slider_get_min_value(value_slider);
  int maxv = (int)lv_slider_get_max_value(value_slider);
  if (v < minv) v = minv;
  if (v > maxv) v = maxv;
  lv_slider_set_value(value_slider, v, LV_ANIM_OFF);
  lv_event_send(value_slider, LV_EVENT_VALUE_CHANGED, NULL);
}

static void value_minus_cb(lv_event_t *e) {
  if (lv_event_get_code(e) == LV_EVENT_CLICKED) value_step(-1);
}
static void value_plus_cb(lv_event_t *e) {
  if (lv_event_get_code(e) == LV_EVENT_CLICKED) value_step(1);
}
static void value_done_cb(lv_event_t *e) {
  if (lv_event_get_code(e) == LV_EVENT_CLICKED) show_settings();
}

static void build_value_screen() {
  const char *title = g_valueTarget == 0 ? "Brightness"
                      : g_valueTarget == 1 ? "Volume" : "Screen Off";
  scr_value = ipod_screen(title);
  clear_group();

  value_slider = lv_slider_create(scr_value);
  lv_obj_set_size(value_slider, 200, 10);
  lv_obj_set_pos(value_slider, 20, 60);
  int minv = 0, maxv = 0, cur = 0;
  if (g_valueTarget == 0) { minv = 1; maxv = 5; cur = g_brightnessLevel; }
  else if (g_valueTarget == 1) { minv = 0; maxv = AUDIO_MAX_VOLUME; cur = g_volume; }
  else { minv = 0; maxv = 300; cur = g_screenTimeout; } // 0..5 min, step 15s
  lv_slider_set_range(value_slider, minv, maxv);
  lv_slider_set_value(value_slider, cur, LV_ANIM_OFF);
  lv_obj_add_style(value_slider, &st_scrub, LV_PART_MAIN);
  lv_obj_add_style(value_slider, &st_scrub_ind, LV_PART_INDICATOR);
  lv_obj_add_style(value_slider, &st_slider_knob, LV_PART_KNOB);
  lv_obj_add_event_cb(value_slider, value_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);

  lbl_value = lv_label_create(scr_value);
  lv_obj_set_style_text_font(lbl_value, &lv_font_montserrat_16, 0);
  lv_obj_align(lbl_value, LV_ALIGN_TOP_MID, 0, 84);
  value_refresh_label();

  lv_obj_t *minus = make_button(scr_value, LV_SYMBOL_LEFT, 24, 120, 88, 40, value_minus_cb);
  lv_obj_t *plus = make_button(scr_value, LV_SYMBOL_RIGHT, 128, 120, 88, 40, value_plus_cb);
  lv_obj_t *done = make_button(scr_value, "Done", 70, 180, 100, 34, value_done_cb);

  if (g_valueTarget == 2) {
    make_label(scr_value, "0 = Never (step 15s)", 44, 100, true);
  } else if (g_valueTarget == 0) {
    make_label(scr_value, "5 levels", 92, 100, true);
  }

  focus_obj(value_slider);
  (void)minus; (void)plus; (void)done;
}

// ================= EQUALIZER =================
static void eq_back_cb(lv_event_t *e) { if (lv_event_get_code(e) == LV_EVENT_CLICKED) show_settings(); }
static void apply_eq() {
  audio_player_set_eq(g_eq_bass, g_eq_mid, g_eq_treb);
  settings_set_eq(g_eq_bass, g_eq_mid, g_eq_treb);
}
static void bass_changed_cb(lv_event_t *e) {
  g_eq_bass = (int)lv_slider_get_value(slider_bass);
  if (lbl_bass_val) lv_label_set_text_fmt(lbl_bass_val, "%+d dB", g_eq_bass);
  apply_eq(); (void)e;
}
static void mid_changed_cb(lv_event_t *e) {
  g_eq_mid = (int)lv_slider_get_value(slider_mid);
  if (lbl_mid_val) lv_label_set_text_fmt(lbl_mid_val, "%+d dB", g_eq_mid);
  apply_eq(); (void)e;
}
static void treb_changed_cb(lv_event_t *e) {
  g_eq_treb = (int)lv_slider_get_value(slider_treb);
  if (lbl_treb_val) lv_label_set_text_fmt(lbl_treb_val, "%+d dB", g_eq_treb);
  apply_eq(); (void)e;
}

static lv_obj_t* make_eq_slider(lv_obj_t *parent, const char *label, int value,
                                lv_coord_t y, lv_event_cb_t cb,
                                lv_obj_t **valLabel) {
  make_label(parent, label, 12, y);
  lv_obj_t *sl = lv_slider_create(parent);
  lv_obj_set_size(sl, 130, 8);
  lv_obj_set_pos(sl, 12, y + 20);
  lv_slider_set_range(sl, -12, 12);
  lv_slider_set_value(sl, value, LV_ANIM_OFF);
  lv_obj_add_style(sl, &st_scrub, LV_PART_MAIN);
  lv_obj_add_style(sl, &st_scrub_ind, LV_PART_INDICATOR);
  lv_obj_add_style(sl, &st_slider_knob, LV_PART_KNOB);
  lv_obj_add_event_cb(sl, cb, LV_EVENT_VALUE_CHANGED, NULL);
  *valLabel = lv_label_create(parent);
  lv_label_set_text_fmt(*valLabel, "%+d dB", value);
  lv_obj_set_pos(*valLabel, 152, y + 14);
  lv_obj_add_style(*valLabel, &st_dim, 0);
  if (g_group) lv_group_add_obj(g_group, sl);
  return sl;
}

static void build_eq_screen() {
  scr_eq = ipod_screen("Equalizer");
  clear_group();
  slider_bass = make_eq_slider(scr_eq, "Bass", g_eq_bass, 40, bass_changed_cb, &lbl_bass_val);
  slider_mid  = make_eq_slider(scr_eq, "Mid",  g_eq_mid,  84, mid_changed_cb,  &lbl_mid_val);
  slider_treb = make_eq_slider(scr_eq, "Treble", g_eq_treb, 128, treb_changed_cb, &lbl_treb_val);

  vu_meter = make_vu(scr_eq, 20, 174, 200, 18);
  lv_obj_t *back = make_button(scr_eq, "Back", 80, 204, 80, 28, eq_back_cb);
  focus_obj(slider_bass);
  (void)back;
}

// ================= TURN OFF / DEEP SLEEP =================
static void power_off_now() {
  Serial.println("[Power] Stopping audio and entering deep sleep...");

  // Release both possible audio owners before the peripherals are powered down.
  bt_tx_stop();
  audio_player_stop();
  audio_player_set_enabled(false);
  bt_audio_stop();
  delay(50);

  // Force TFT_BL LOW and hold it through deep sleep (PWM is detached).
  display_prepare_deep_sleep();

  // LEFT = GPIO33 is an RTC GPIO, active LOW (INPUT_PULLUP). ext0 is
  // level-triggered, so keep the pull-up enabled during deep sleep.
  esp_sleep_enable_ext0_wakeup((gpio_num_t)BTN_LEFT_PIN, 0);
  // Keep the active-LOW button pulled up while the RTC domain is in sleep.
  rtc_gpio_pullup_en((gpio_num_t)BTN_LEFT_PIN);
  rtc_gpio_pulldown_dis((gpio_num_t)BTN_LEFT_PIN);

  // Do not sleep while the wake button is held, otherwise ext0 would wake
  // the chip again immediately.
  for (int i = 0; i < 200 && digitalRead(BTN_LEFT_PIN) == LOW; i++) delay(10);

  Serial.println("[Power] Deep sleep. Press LEFT (GPIO33) to wake.");
  Serial.flush();
  esp_deep_sleep_start(); // does not return; wake causes a full reboot
}

static void power_confirm_cb(lv_event_t *e) {
  if (lv_event_get_code(e) == LV_EVENT_CLICKED) power_off_now();
}

static void power_cancel_cb(lv_event_t *e) {
  if (lv_event_get_code(e) == LV_EVENT_CLICKED) show_settings();
}

static void build_power_screen() {
  scr_power = ipod_screen("Turn Off");
  clear_group();

  make_label(scr_power, "Turn off device?", 24, 55);
  make_label(scr_power, "Wake: press LEFT", 24, 84, true);
  make_label(scr_power, "(GPIO33)", 24, 106, true);

  // Focus Cancel by default so an accidental CENTER does not power off.
  lv_obj_t *cancel = make_button(scr_power, "Cancel", 20, 150, 92, 40, power_cancel_cb);
  lv_obj_t *off = make_button(scr_power, "Turn Off", 128, 150, 92, 40, power_confirm_cb);
  focus_obj(cancel);
  (void)off;
}

// ================= SCREEN SWITCHING =================
static void reset_widget_ptrs() {
  lbl_batt = nullptr;
  lbl_track = lbl_album = lbl_state = lbl_time = nullptr;
  lbl_play_icon = nullptr;
  bar_progress = nullptr;
  vu_meter = nullptr;
  lbl_bt_status = lbl_bt_device = nullptr;
  vu_bt = nullptr;
  lbl_tx_output = lbl_tx_status = lbl_tx_target = nullptr;
  value_slider = nullptr;
  lbl_value = nullptr;
  slider_bass = slider_mid = slider_treb = nullptr;
  lbl_bass_val = lbl_mid_val = lbl_treb_val = nullptr;
}

static void cleanup_other_screens(lv_obj_t *keep) {
  if (scr_main     && scr_main     != keep) { lv_obj_del(scr_main);     scr_main = nullptr; }
  if (scr_music    && scr_music    != keep) { lv_obj_del(scr_music);    scr_music = nullptr; }
  if (scr_browse   && scr_browse   != keep) { lv_obj_del(scr_browse);   scr_browse = nullptr; }
  if (scr_player   && scr_player   != keep) { lv_obj_del(scr_player);   scr_player = nullptr; }
  if (scr_playlist && scr_playlist != keep) { lv_obj_del(scr_playlist); scr_playlist = nullptr; }
  if (scr_bt       && scr_bt       != keep) { lv_obj_del(scr_bt);       scr_bt = nullptr; }
  if (scr_bt_tx    && scr_bt_tx    != keep) { lv_obj_del(scr_bt_tx);    scr_bt_tx = nullptr; }
  if (scr_settings && scr_settings != keep) { lv_obj_del(scr_settings); scr_settings = nullptr; }
  if (scr_value    && scr_value    != keep) { lv_obj_del(scr_value);    scr_value = nullptr; }
  if (scr_eq       && scr_eq       != keep) { lv_obj_del(scr_eq);       scr_eq = nullptr; }
  if (scr_power    && scr_power    != keep) { lv_obj_del(scr_power);    scr_power = nullptr; }
}

#define DEFINE_SHOW_FN(name, var, id, builder)                                   \
static void name() {                                                            \
  lv_obj_t *old = var;                                                          \
  reset_widget_ptrs();                                                          \
  builder();                                                                    \
  set_active_screen(var, id);                                                   \
  if (old && old != var) lv_obj_del(old);   /* old is still valid here */        \
  cleanup_other_screens(var);                                                   \
}

DEFINE_SHOW_FN(show_main,     scr_main,     SCREEN_MAIN,     build_main_screen)
DEFINE_SHOW_FN(show_music,    scr_music,    SCREEN_MUSIC,    build_music_screen)
DEFINE_SHOW_FN(show_browse,   scr_browse,   SCREEN_BROWSE,   build_browse_screen)
DEFINE_SHOW_FN(show_player,   scr_player,   SCREEN_PLAYER,   build_player_screen)
DEFINE_SHOW_FN(show_playlist, scr_playlist, SCREEN_PLAYLIST, build_playlist_screen)
DEFINE_SHOW_FN(show_bt,       scr_bt,       SCREEN_BT,       build_bt_screen)
DEFINE_SHOW_FN(show_bt_tx,    scr_bt_tx,    SCREEN_BT_TX,    build_bt_tx_screen)
DEFINE_SHOW_FN(show_settings, scr_settings, SCREEN_SETTINGS, build_settings_screen)

static void show_value(int target) {
  g_valueTarget = target;
  lv_obj_t *old = scr_value;
  reset_widget_ptrs();
  build_value_screen();
  set_active_screen(scr_value, SCREEN_VALUE);
  if (old && old != scr_value) lv_obj_del(old);
  cleanup_other_screens(scr_value);
}

static void show_eq() {
  lv_obj_t *old = scr_eq;
  reset_widget_ptrs();
  build_eq_screen();
  set_active_screen(scr_eq, SCREEN_EQ);
  if (old && old != scr_eq) lv_obj_del(old);
  cleanup_other_screens(scr_eq);
}

static void show_power() {
  lv_obj_t *old = scr_power;
  reset_widget_ptrs();
  build_power_screen();
  set_active_screen(scr_power, SCREEN_POWER);
  if (old && old != scr_power) lv_obj_del(old);
  cleanup_other_screens(scr_power);
}

static void go_back() {
  switch (g_screen) {
    case SCREEN_BROWSE:   browse_up();      break;
    case SCREEN_MUSIC:    show_main();      break;
    case SCREEN_PLAYER:   show_main();      break;
    case SCREEN_PLAYLIST: show_player();    break;
    case SCREEN_BT:       show_main();      break;
    case SCREEN_BT_TX:    show_settings();  break;
    case SCREEN_SETTINGS: show_main();      break;
    case SCREEN_VALUE:    show_settings();  break;
    case SCREEN_EQ:       show_settings();  break;
    case SCREEN_POWER:    show_settings();  break;
    default:              show_main();      break;
  }
}

// ================= PUBLIC API =================
void ui_init() {
  init_styles();
  g_group = lv_group_create();
  lv_group_set_default(g_group);
  show_main();
}

void ui_set_mode(AppMode mode) {
  if (g_screen == SCREEN_PLAYER) ui_update_player_status();
  (void)mode;
}

void ui_show_message(const char *title, const char *msg) {
  lv_obj_t *mbox = lv_msgbox_create(NULL, title, msg, NULL, true);
  lv_obj_add_style(mbox, &st_msgbox, 0);
  lv_obj_center(mbox);
}

void ui_set_battery_percent(int pct) {
  g_batt = pct;
  if (lbl_batt && lv_obj_is_valid(lbl_batt)) {
    lv_label_set_text_fmt(lbl_batt, "%d%%", g_batt);
    lv_obj_set_style_text_color(lbl_batt,
      lv_color_hex(g_batt <= 20 ? IPOD_RED : 0xFFFFFF), 0);
  }
}

void ui_set_volume(int vol) {
  g_volume = vol;
  if (value_slider && lv_obj_is_valid(value_slider) && g_valueTarget == 1)
    lv_slider_set_value(value_slider, vol, LV_ANIM_OFF);
  if (lbl_value && lv_obj_is_valid(lbl_value) && g_valueTarget == 1)
    lv_label_set_text_fmt(lbl_value, "%d", vol);
}

void ui_set_brightness(int bri) {
  g_brightnessLevel = brightness_level_from_raw(bri);
  if (value_slider && lv_obj_is_valid(value_slider) && g_valueTarget == 0)
    lv_slider_set_value(value_slider, g_brightnessLevel, LV_ANIM_OFF);
  if (g_valueTarget == 0) value_refresh_label();
}

void ui_set_screen_timeout(int sec) {
  g_screenTimeout = sec;
  if (value_slider && lv_obj_is_valid(value_slider) && g_valueTarget == 2)
    lv_slider_set_value(value_slider, sec, LV_ANIM_OFF);
  if (g_valueTarget == 2) value_refresh_label();
}

void ui_set_eq(int bass, int mid, int treble) {
  g_eq_bass = bass; g_eq_mid = mid; g_eq_treb = treble;
  if (slider_bass && lv_obj_is_valid(slider_bass)) lv_slider_set_value(slider_bass, bass, LV_ANIM_OFF);
  if (slider_mid && lv_obj_is_valid(slider_mid)) lv_slider_set_value(slider_mid, mid, LV_ANIM_OFF);
  if (slider_treb && lv_obj_is_valid(slider_treb)) lv_slider_set_value(slider_treb, treble, LV_ANIM_OFF);
  if (lbl_bass_val && lv_obj_is_valid(lbl_bass_val)) lv_label_set_text_fmt(lbl_bass_val, "%+d dB", bass);
  if (lbl_mid_val && lv_obj_is_valid(lbl_mid_val)) lv_label_set_text_fmt(lbl_mid_val, "%+d dB", mid);
  if (lbl_treb_val && lv_obj_is_valid(lbl_treb_val)) lv_label_set_text_fmt(lbl_treb_val, "%+d dB", treble);
}

void ui_update_player_status() {
  bt_tx_poll();

  if (g_screen == SCREEN_PLAYER) {
    if (lbl_track && lv_obj_is_valid(lbl_track))
      lv_label_set_text(lbl_track, audio_player_current_name());

    if (lbl_album && lv_obj_is_valid(lbl_album)) {
      const char *path = audio_player_current_path();
      String folder = path[0] ? storage_basename(storage_parent_path(path).c_str()) : String("");
      lv_label_set_text(lbl_album, folder.length() ? folder.c_str() : "SD Card");
    }

    PlayState st = audio_player_state();
    if (lbl_state && lv_obj_is_valid(lbl_state)) {
      const char *base = st == PLAY_PLAYING ? "PLAYING" : st == PLAY_PAUSED ? "PAUSED" : "STOPPED";
      if (bt_tx_is_connected()) {
        lv_label_set_text_fmt(lbl_state, "%s [BT]", base);
      } else if (bt_tx_is_enabled()) {
        lv_label_set_text_fmt(lbl_state, "%s [BT..]", base);
      } else {
        lv_label_set_text(lbl_state, base);
      }
    }
    if (lbl_play_icon && lv_obj_is_valid(lbl_play_icon))
      lv_label_set_text(lbl_play_icon, st == PLAY_PLAYING ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);

    if (lbl_time && lv_obj_is_valid(lbl_time)) {
      uint32_t el = audio_player_elapsed_sec();
      uint32_t dur = audio_player_duration_sec();
      lv_label_set_text(lbl_time, dur > 0 ? (fmtTime(el) + " / " + fmtTime(dur)).c_str()
                                          : fmtTime(el).c_str());
    }
    if (bar_progress && lv_obj_is_valid(bar_progress))
      lv_bar_set_value(bar_progress, (int)(audio_player_progress() * 1000), LV_ANIM_OFF);
    if (vu_meter && lv_obj_is_valid(vu_meter)) lv_obj_invalidate(vu_meter);
  }

  if (g_screen == SCREEN_BT) {
    if (lbl_bt_status && lv_obj_is_valid(lbl_bt_status))
      lv_label_set_text(lbl_bt_status, bt_audio_status());
    if (lbl_bt_device && lv_obj_is_valid(lbl_bt_device))
      lv_label_set_text(lbl_bt_device, bt_audio_device_name());
    if (vu_bt && lv_obj_is_valid(vu_bt)) lv_obj_invalidate(vu_bt);
  }

  if (g_screen == SCREEN_BT_TX) {
    if (bt_tx_devices_version() != g_txDevVersion) {
      lv_obj_t *foc = g_group ? lv_group_get_focused(g_group) : nullptr;
      if (foc && lv_obj_get_parent(foc)) {
        lv_obj_t *parent = lv_obj_get_parent(foc);
        int idx = 0;
        uint32_t cnt = lv_obj_get_child_cnt(parent);
        for (uint32_t i = 0; i < cnt; i++) {
          lv_obj_t *ch = lv_obj_get_child(parent, i);
          if (ch == foc) { g_txFocusIdx = idx; break; }
          if (lv_obj_check_type(ch, &lv_btn_class)) idx++;
        }
      }
      show_bt_tx();
      return;
    }
    if (lbl_tx_output && lv_obj_is_valid(lbl_tx_output))
      lv_label_set_text(lbl_tx_output, bt_tx_is_enabled() ? "BT TX" : "Speaker");
    if (lbl_tx_status && lv_obj_is_valid(lbl_tx_status)) {
      char buf[48];
      bt_tx_get_status(buf, sizeof(buf));
      lv_label_set_text(lbl_tx_status, buf);
    }
    if (lbl_tx_target && lv_obj_is_valid(lbl_tx_target)) {
      char buf[MAX_NAME_LEN];
      bt_tx_get_target_name(buf, sizeof(buf));
      lv_label_set_text(lbl_tx_target, buf);
    }
  }

  if (g_screen == SCREEN_EQ && vu_meter && lv_obj_is_valid(vu_meter))
    lv_obj_invalidate(vu_meter);
}

// ---------- Click wheel button handling ----------
static bool is_slider(lv_obj_t *obj) {
  return obj && lv_obj_check_type(obj, &lv_slider_class);
}

static void adjust_slider(lv_obj_t *slider, int delta) {
  if (!slider) return;
  int v = (int)lv_slider_get_value(slider) + delta;
  int minv = (int)lv_slider_get_min_value(slider);
  int maxv = (int)lv_slider_get_max_value(slider);
  if (v < minv) v = minv;
  if (v > maxv) v = maxv;
  lv_slider_set_value(slider, v, LV_ANIM_OFF);
  lv_event_send(slider, LV_EVENT_VALUE_CHANGED, NULL);
}

static void click_focused() {
  lv_obj_t *obj = g_group ? lv_group_get_focused(g_group) : nullptr;
  if (!obj) return;
  if (is_slider(obj)) { lv_group_set_editing(g_group, !lv_group_get_editing(g_group)); return; }
  lv_event_send(obj, LV_EVENT_CLICKED, NULL);
}

void ui_handle_button(const ButtonEvent &ev) {
  if (ev.action != BTN_PRESS && ev.action != BTN_LONG_PRESS) return;
  lv_obj_t *focused = g_group ? lv_group_get_focused(g_group) : nullptr;
  bool editing = g_group ? lv_group_get_editing(g_group) : false;

  // Ignore long-press events generated while a slow screen build blocked
  // input_update() (e.g. opening a folder with many files).
  if (ev.action == BTN_LONG_PRESS &&
      (uint32_t)(millis() - g_lastScreenChangeMs) < 600) return;

  // Centre long-press: main menu. Left long-press: back.
  if (ev.id == BTN_ID_CENTER && ev.action == BTN_LONG_PRESS) { show_main(); return; }
  if (ev.id == BTN_ID_LEFT && ev.action == BTN_LONG_PRESS) { go_back(); return; }

  if (editing && is_slider(focused)) {
    if (ev.id == BTN_ID_LEFT)  { adjust_slider(focused, -1); return; }
    if (ev.id == BTN_ID_RIGHT) { adjust_slider(focused, +1); return; }
    if (ev.id == BTN_ID_UP) {
      lv_group_set_editing(g_group, false);
      lv_group_focus_prev(g_group);
      return;
    }
    if (ev.id == BTN_ID_DOWN) {
      lv_group_set_editing(g_group, false);
      lv_group_focus_next(g_group);
      return;
    }
    if (ev.id == BTN_ID_CENTER) { lv_group_set_editing(g_group, false); return; }
  }

  switch (ev.id) {
    case BTN_ID_UP:   if (g_group) lv_group_focus_prev(g_group); break;
    case BTN_ID_DOWN: if (g_group) lv_group_focus_next(g_group); break;
    case BTN_ID_CENTER:
      if (focused && is_slider(focused)) lv_group_set_editing(g_group, true);
      else click_focused();
      break;
    case BTN_ID_LEFT:
      if (focused && is_slider(focused)) adjust_slider(focused, -1);
      else go_back();
      break;
    case BTN_ID_RIGHT:
      if (focused && is_slider(focused)) adjust_slider(focused, +1);
      else if (g_screen == SCREEN_PLAYER) {
        app_set_mode(MODE_PLAYER);
        audio_player_next();
        ui_update_player_status();
      } else {
        click_focused();
      }
      break;
    default: break;
  }
}
