#include "apps/settings.h"
#include "apps/settings_screens.h"
#include "apps/theme_editor.h"
#include "ui/header.h"
#include "ui/modal.h"
#include "ui/nav.h"
#include "ui/theme.h"
#include "ui/touch_calibrate.h"
#include "hal/sd.h"
#include "hal/sound.h"
#include "config.h"
#include <Arduino.h>
#include <lvgl.h>

// Settings menu shell. A static row table (no SD scan / sort / refresh -
// deliberately not a FileListCfg, so the RAM-audited filelist stays SD-only),
// rendered as an lv_list, every row a keypad nav stop + touch target. Each row
// just calls a function: some open a sub-screen (Theme / Brightness / Storage /
// About), some act in place (Calibrate / Refresh SD / Speaker test), Restart
// raises a confirm modal.

namespace {

void act_theme() { theme_editor_open(); }
void act_brightness() { brightness_open(); }
void act_storage() { storage_open(); }
void act_about() { about_open(); }
void act_sound() { sound_jingle(); }

void cal_done(bool ok) { Serial.printf("settings: recalibrate %s\n", ok ? "saved" : "cancelled"); }
void act_calibrate() { touch_calibrate_start(cal_done); }

void act_sd_refresh() {
  sd_remount();
  header_refresh_sd();
}

// --- Restart confirm modal (shared ui/modal) -----------------------

lv_obj_t *s_modal = nullptr; // the scrim, while up

void modal_close_async(void *) {
  if (!s_modal) return;
  modal_close(s_modal);
  s_modal = nullptr;
}
void modal_dismiss() { lv_async_call(modal_close_async, nullptr); }

void modal_do_restart() {
  Serial.println("settings: restarting");
  lv_refr_now(nullptr);
  delay(80); // let the frame + serial flush
  ESP.restart();
}

void act_restart() {
  if (s_modal) return;
  // launcher -> settings -> modal = 3 deep, fine.
  lv_obj_t *panel = modal_open("Restart device?", "Restart", /*ok_danger=*/true,
                               modal_do_restart, modal_dismiss);
  s_modal = lv_obj_get_parent(panel);
}

// --- menu table ---------------------------------------------------

struct SettingsItem {
  const char *icon;
  const char *label;
  void (*action)();
};

// Add a capability = one entry here.
const SettingsItem kItems[] = {
    {LV_SYMBOL_IMAGE, "Theme", act_theme},
    {LV_SYMBOL_EYE_OPEN, "Brightness", act_brightness},
    {LV_SYMBOL_AUDIO, "Speaker test", act_sound},
    {LV_SYMBOL_GPS, "Calibrate touchscreen", act_calibrate},
    {LV_SYMBOL_SD_CARD, "Refresh SD card", act_sd_refresh},
    {LV_SYMBOL_DRIVE, "Storage", act_storage},
    {LV_SYMBOL_LIST, "About", act_about},
    {LV_SYMBOL_POWER, "Restart", act_restart},
};
const int kItemCount = (int)(sizeof(kItems) / sizeof(kItems[0]));

lv_obj_t *s_root = nullptr;
lv_obj_t *s_hdr = nullptr;

void settings_leave();
void settings_close_async(void *);

void row_cb(lv_event_t *e) {
  void (*fn)() = reinterpret_cast<void (*)()>(lv_event_get_user_data(e));
  if (fn) fn(); // opens over this screen (or acts in place); Settings stays mounted
}

} // namespace

void settings_open() {
  if (s_root) return;

  s_root = lv_obj_create(lv_scr_act());
  lv_obj_remove_style_all(s_root);
  lv_obj_add_style(s_root, theme_style_screen_bg(), 0);
  lv_obj_set_size(s_root, SCREEN_W, SCREEN_H);
  lv_obj_set_pos(s_root, 0, 0);
  lv_obj_add_flag(s_root, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(s_root, LV_OBJ_FLAG_SCROLLABLE);

  s_hdr = header_create(s_root, "SETTINGS", settings_leave);

  lv_obj_t *list = lv_list_create(s_root);
  lv_obj_set_pos(list, 0, HEADER_H);
  lv_obj_set_size(list, SCREEN_W, SCREEN_H - HEADER_H);
  lv_obj_set_style_bg_color(list, g_palette.bg, 0);
  lv_obj_set_style_border_width(list, 0, 0);
  lv_obj_set_style_radius(list, 0, 0);
  lv_obj_set_style_pad_all(list, 4, 0);

  nav_push(settings_leave);
  nav_set_grid_cols(0); // linear

  lv_obj_t *first = nullptr;
  for (int i = 0; i < kItemCount; i++) {
    lv_obj_t *b = lv_list_add_btn(list, kItems[i].icon, kItems[i].label);
    lv_obj_set_style_bg_color(b, lv_color_lighten(g_palette.bg, 24), 0);
    lv_obj_set_style_text_color(b, g_palette.accent2, 0);
    nav_focus_ring(b, -2); // tuck the ring just inside the tight list row
    lv_obj_add_event_cb(b, row_cb, LV_EVENT_CLICKED,
                        reinterpret_cast<void *>(kItems[i].action));
    nav_add(b);
    if (!first) first = b;
  }

  if (first) lv_group_focus_obj(first);
  nav_attach_header(s_hdr);

  Serial.println("settings: opened");
}

namespace {

void settings_close_async(void *) {
  if (!s_root) return;
  nav_pop();
  lv_obj_del(s_root);
  s_root = s_hdr = nullptr;
  Serial.println("settings: closed");
}

void settings_leave() { lv_async_call(settings_close_async, nullptr); }

} // namespace
