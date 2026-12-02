#include "apps/settings_screens.h"
#include "apps/apps.h"
#include "hal/backlight.h"
#include "hal/sd.h"
#include "ui/header.h"
#include "ui/nav.h"
#include "ui/theme.h"
#include "config.h"

#include <Arduino.h>
#include <SD.h>
#include <lvgl.h>
#include <stdlib.h>
#include <string.h>

// Brightness / About / Storage. Each is a full-screen layer over the Settings
// list with the standard header + back chevron; only one is ever up at a time
// (you reach them from a Settings row, which they cover), so they share one
// root. Every body is either a nav stop itself (About / Storage: arrows scroll
// it) or contains one (Brightness: the slider), and ESC lifts to the header.

namespace {

lv_obj_t *s_root = nullptr;
lv_obj_t *s_hdr = nullptr;

// Brightness widgets (valid only while that screen is up).
lv_obj_t *s_slider = nullptr;
lv_obj_t *s_bright_lbl = nullptr;

void more_close_async(void *) {
  if (!s_root) return;
  nav_pop();
  lv_obj_del(s_root);
  s_root = s_hdr = nullptr;
  s_slider = s_bright_lbl = nullptr;
}
void more_leave() { lv_async_call(more_close_async, nullptr); }

void bright_leave() {
  backlight_save();
  lv_async_call(more_close_async, nullptr);
}

// Standard root + header. Returns the body area (below the header, full size).
lv_obj_t *screen_shell(const char *title, void (*back)()) {
  s_root = lv_obj_create(lv_scr_act());
  lv_obj_remove_style_all(s_root);
  lv_obj_add_style(s_root, theme_style_screen_bg(), 0);
  lv_obj_set_size(s_root, SCREEN_W, SCREEN_H);
  lv_obj_set_pos(s_root, 0, 0);
  lv_obj_add_flag(s_root, LV_OBJ_FLAG_CLICKABLE); // swallow taps to the layer below
  lv_obj_clear_flag(s_root, LV_OBJ_FLAG_SCROLLABLE);

  s_hdr = header_create(s_root, title, back);

  lv_obj_t *body = lv_obj_create(s_root);
  lv_obj_remove_style_all(body);
  lv_obj_set_pos(body, 0, HEADER_H);
  lv_obj_set_size(body, SCREEN_W, SCREEN_H - HEADER_H);
  lv_obj_set_style_bg_opa(body, LV_OPA_TRANSP, 0);
  lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_all(body, 12, 0);
  lv_obj_set_style_pad_row(body, 8, 0);
  return body;
}

// Arrows scroll a taller-than-screen body; ESC still falls through to nav's own
// handler on the same widget and lifts focus to the header.
void body_scroll_key_cb(lv_event_t *e) {
  uint32_t *kp = (uint32_t *)lv_event_get_param(e);
  if (!kp) return;
  lv_obj_t *body = (lv_obj_t *)lv_event_get_user_data(e);
  if (*kp == LV_KEY_DOWN) {
    lv_obj_scroll_by(body, 0, -40, LV_ANIM_ON);
    lv_event_stop_processing(e);
  } else if (*kp == LV_KEY_UP) {
    lv_obj_scroll_by(body, 0, 40, LV_ANIM_ON);
    lv_event_stop_processing(e);
  }
}

// --- Brightness --------------------------------------------------------

void bright_sync(int pct) {
  backlight_set_percent((uint8_t)(pct < 0 ? 0 : pct > 100 ? 100 : pct));
  if (s_slider) lv_slider_set_value(s_slider, backlight_percent(), LV_ANIM_OFF);
  if (s_bright_lbl) lv_label_set_text_fmt(s_bright_lbl, "%u%%", backlight_percent());
}

// nav_slider_add step callback: LEFT/RIGHT step brightness by 5%. The arrow
// swallowing + UP/DOWN -> PREV/NEXT rewrite live in nav_slider_add.
void bright_step_cb(int dir, void *) {
  bright_sync(backlight_percent() + dir * 5);
}
void bright_val_cb(lv_event_t *) {
  if (s_slider) bright_sync(lv_slider_get_value(s_slider)); // touch drag
}

// --- About: key/value rows -------------------------------------------

void kv_row(lv_obj_t *parent, const char *k, const char *v) {
  lv_obj_t *r = lv_obj_create(parent);
  lv_obj_remove_style_all(r);
  lv_obj_set_size(r, lv_pct(100), LV_SIZE_CONTENT);
  lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
  lv_obj_set_style_pad_ver(r, 3, 0);
  lv_obj_set_style_pad_column(r, 8, 0);

  lv_obj_t *lk = lv_label_create(r);
  lv_label_set_text(lk, k);
  lv_obj_set_width(lk, 116);
  lv_obj_set_style_text_color(lk, g_palette.accent2, 0);
  lv_obj_set_style_text_opa(lk, LV_OPA_60, 0);

  lv_obj_t *lv_v = lv_label_create(r);
  lv_label_set_text(lv_v, v);
  lv_obj_set_flex_grow(lv_v, 1);
  lv_label_set_long_mode(lv_v, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_color(lv_v, g_palette.accent2, 0);
}

#define ESPOS_STR2(x) #x
#define ESPOS_STR(x) ESPOS_STR2(x)

// --- Storage: one bounded card walk --------------------------------

struct Counts {
  uint32_t notes, books, media, other, total;
  bool partial; // a cap was hit before the whole card was walked
};

// Breadth-first, one directory handle open at a time (same discipline as
// filelist.cpp). Bounded so a huge / pathological card can't hang the UI;
// `partial` then means the totals are a floor.
void count_walk(Counts &c) {
  memset(&c, 0, sizeof c);
  const int kQ = 40;         // directories queued
  const int kPathMax = 128;
  int budget = 12000;        // entries examined

  char (*q)[kPathMax] = (char (*)[kPathMax])malloc((size_t)kQ * kPathMax);
  if (!q) { c.partial = true; return; }
  int head = 0, tail = 0;
  strcpy(q[tail++], "/");

  sd_busy_touch(5000); // keep the health probe off the bus during the walk

  while (head < tail && budget > 0) {
    int ci = head++;
    File d = SD.open(q[ci]);
    if (!d || !d.isDirectory()) { if (d) d.close(); continue; }
    for (File f = d.openNextFile(); f && budget-- > 0; f = d.openNextFile()) {
      const char *nm = f.name();
      const char *bn = strrchr(nm, '/');
      bn = bn ? bn + 1 : nm;
      if (*bn == '.') { f.close(); continue; }
      if (f.isDirectory()) {
        if (tail < kQ) {
          if (strcmp(q[ci], "/") == 0) snprintf(q[tail], kPathMax, "/%s", bn);
          else snprintf(q[tail], kPathMax, "%s/%s", q[ci], bn);
          tail++;
        } else {
          c.partial = true;
        }
      } else {
        c.total++;
        switch (app_for_file(bn)) {
          case APP_NOTES: c.notes++; break;
          case APP_BOOKS: c.books++; break;
          case APP_MEDIA: c.media++; break;
          default: c.other++; break;
        }
      }
      f.close();
    }
    d.close();
  }
  if (head < tail || budget <= 0) c.partial = true;
  free(q);
}

void fmt_bytes(uint64_t bytes, char *out, size_t n) {
  if (bytes >= (1024ULL * 1024 * 1024))
    snprintf(out, n, "%.1f GB", bytes / (1024.0 * 1024.0 * 1024.0));
  else
    snprintf(out, n, "%.0f MB", bytes / (1024.0 * 1024.0));
}

} // namespace

// --- public entry points (declared in settings_screens.h) ------------

void brightness_open() {
  if (s_root) return;
  lv_obj_t *body = screen_shell("BRIGHTNESS", bright_leave);
  lv_obj_set_flex_align(body, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(body, 18, 0);

  s_bright_lbl = lv_label_create(body);
  lv_obj_set_style_text_font(s_bright_lbl, &lv_font_montserrat_24, 0);
  lv_obj_set_style_text_color(s_bright_lbl, g_palette.accent2, 0);

  s_slider = lv_slider_create(body);
  lv_slider_set_range(s_slider, BACKLIGHT_MIN_PCT, 100);
  lv_obj_set_width(s_slider, SCREEN_W - 60);
  lv_obj_set_height(s_slider, 14);
  lv_obj_set_style_bg_color(s_slider, g_palette.accent1, LV_PART_INDICATOR);
  lv_obj_set_style_bg_color(s_slider, g_palette.accent1, LV_PART_KNOB);
  lv_obj_add_event_cb(s_slider, bright_val_cb, LV_EVENT_VALUE_CHANGED, nullptr);
  nav_focus_ring(s_slider, 2);

  nav_push(bright_leave);
  nav_set_grid_cols(0);
  nav_slider_add(s_slider, bright_step_cb, nullptr);
  lv_slider_set_value(s_slider, backlight_percent(), LV_ANIM_OFF);
  lv_label_set_text_fmt(s_bright_lbl, "%u%%", backlight_percent());
  lv_group_focus_obj(s_slider);
  nav_attach_header(s_hdr);
  Serial.println("settings: brightness opened");
}

void about_open() {
  if (s_root) return;
  lv_obj_t *body = screen_shell("ABOUT", more_leave);
  lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_pad_row(body, 0, 0);

  char b[64];

  kv_row(body, "Firmware", "espos");
  kv_row(body, "Build", __DATE__);

  snprintf(b, sizeof b, "%s r%d", ESP.getChipModel(), ESP.getChipRevision());
  kv_row(body, "Chip", b);
  snprintf(b, sizeof b, "%u core @ %lu MHz", ESP.getChipCores(),
           (unsigned long)getCpuFrequencyMhz());
  kv_row(body, "CPU", b);

  snprintf(b, sizeof b, "%.1f MB", ESP.getFlashChipSize() / (1024.0 * 1024.0));
  kv_row(body, "Flash", b);
  uint32_t psram = ESP.getPsramSize();
  if (psram) snprintf(b, sizeof b, "%.1f MB", psram / (1024.0 * 1024.0));
  else strcpy(b, "none");
  kv_row(body, "PSRAM", b);

  snprintf(b, sizeof b, "%u KB free / %u KB min", ESP.getFreeHeap() / 1024,
           ESP.getMinFreeHeap() / 1024);
  kv_row(body, "Heap", b);
  snprintf(b, sizeof b, "%u / %u KB", ESP.getSketchSize() / 1024,
           (ESP.getSketchSize() + ESP.getFreeSketchSpace()) / 1024);
  kv_row(body, "Firmware size", b);

  kv_row(body, "SDK", ESP.getSdkVersion());
  kv_row(body, "LVGL",
         ESPOS_STR(LVGL_VERSION_MAJOR) "." ESPOS_STR(LVGL_VERSION_MINOR) "." ESPOS_STR(LVGL_VERSION_PATCH));

  // Queried from the running display driver, not the config constants - About
  // should report what the board actually is, not what the pin map says.
  snprintf(b, sizeof b, "%d x %d", (int)lv_disp_get_hor_res(NULL),
           (int)lv_disp_get_ver_res(NULL));
  kv_row(body, "Display", b);

  uint64_t mac = ESP.getEfuseMac();
  snprintf(b, sizeof b, "%02X:%02X:%02X:%02X:%02X:%02X", (uint8_t)mac,
           (uint8_t)(mac >> 8), (uint8_t)(mac >> 16), (uint8_t)(mac >> 24),
           (uint8_t)(mac >> 32), (uint8_t)(mac >> 40));
  kv_row(body, "MAC", b);

  nav_push(more_leave);
  nav_set_grid_cols(0);
  lv_obj_add_event_cb(body, body_scroll_key_cb,
                      (lv_event_code_t)(LV_EVENT_KEY | LV_EVENT_PREPROCESS), body);
  nav_add(body);
  lv_group_focus_obj(body);
  nav_attach_header(s_hdr);
  Serial.println("settings: about opened");
}

void storage_open() {
  if (s_root) return;
  lv_obj_t *body = screen_shell("STORAGE", more_leave);
  lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);

  if (!sd_ok() || sd_card_bytes() == 0) {
    lv_obj_set_flex_align(body, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *none = lv_label_create(body);
    lv_label_set_text(none, "No SD card");
    lv_obj_set_style_text_font(none, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(none, g_palette.accent2, 0);
  } else {
    uint64_t total = sd_card_bytes();
    uint64_t used = sd_used_bytes();
    if (used > total) used = total;

    char us[24], ts[24], line[64];
    fmt_bytes(used, us, sizeof us);
    fmt_bytes(total, ts, sizeof ts);
    snprintf(line, sizeof line, "%s / %s  (%d%%)", us, ts,
             (int)((used * 100ULL) / total));

    lv_obj_t *cap = lv_label_create(body);
    lv_label_set_text(cap, line);
    lv_obj_set_style_text_color(cap, g_palette.accent2, 0);

    lv_obj_t *bar = lv_bar_create(body);
    lv_obj_set_size(bar, lv_pct(100), 14);
    lv_bar_set_range(bar, 0, 1000);
    lv_bar_set_value(bar, (int32_t)((used * 1000ULL) / total), LV_ANIM_OFF);
    lv_obj_set_style_bg_color(bar, lv_color_lighten(g_palette.bg, 30), LV_PART_MAIN);
    lv_obj_set_style_bg_color(bar, g_palette.accent1, LV_PART_INDICATOR);

    lv_obj_t *spacer = lv_obj_create(body);
    lv_obj_remove_style_all(spacer);
    lv_obj_set_size(spacer, 1, 6);

    Counts c;
    count_walk(c); // blocks briefly, like the filelist walk
    Serial.printf("settings: storage scan notes=%u books=%u media=%u other=%u total=%u%s\n",
                  c.notes, c.books, c.media, c.other, c.total, c.partial ? " (partial)" : "");

    char v[24];
    snprintf(v, sizeof v, "%u", c.notes); kv_row(body, "Notes", v);
    snprintf(v, sizeof v, "%u", c.books); kv_row(body, "Books", v);
    snprintf(v, sizeof v, "%u", c.media); kv_row(body, "Media", v);
    snprintf(v, sizeof v, "%u", c.other); kv_row(body, "Other files", v);
    snprintf(v, sizeof v, "%u", c.total); kv_row(body, "Total", v);
    if (c.partial) kv_row(body, "", "partial scan - card too large");
  }

  nav_push(more_leave);
  nav_set_grid_cols(0);
  lv_obj_add_event_cb(body, body_scroll_key_cb,
                      (lv_event_code_t)(LV_EVENT_KEY | LV_EVENT_PREPROCESS), body);
  nav_add(body);
  lv_group_focus_obj(body);
  nav_attach_header(s_hdr);
  Serial.println("settings: storage opened");
}
