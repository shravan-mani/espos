#include "apps/theme_editor.h"
#include "ui/header.h"
#include "ui/nav.h"
#include "ui/theme.h"
#include "config.h"
#include <Arduino.h>
#include <lvgl.h>

namespace {

// Colour slots, in nav order.
enum { BG = 0, PRIMARY = 1, SECONDARY = 2, NCOL = 3 };
const char *kName[NCOL] = {"Background", "Primary", "Secondary"};

// Degrees of hue per keypad LEFT/RIGHT press. 45 presses cover the wheel -
// snappy without being coarse. Touch drag is still continuous.
const int kHueStep = 8;

lv_obj_t *s_root = nullptr;
lv_obj_t *s_hdr = nullptr;
lv_obj_t *s_slider[NCOL] = {nullptr, nullptr, nullptr};
lv_obj_t *s_swatch[NCOL] = {nullptr, nullptr, nullptr};

// Authoritative per-slot state: the chosen colour (what gets saved / applied)
// and the slider's hue position. A Black/White pick sets s_col without moving
// s_hue, so nudging the slider afterwards returns to a hue.
lv_color_t s_col[NCOL];
int s_hue[NCOL] = {0, 0, 0};

void editor_leave();
void editor_close_async(void *);

// --- apply / persist ------------------------------------------------

void apply_live() {
  Palette p = {s_col[BG], s_col[PRIMARY], s_col[SECONDARY]};
  theme_set_palette(p); // restyles the Settings/launcher screens underneath
}

void refresh_swatch(int i) {
  if (s_swatch[i]) lv_obj_set_style_bg_color(s_swatch[i], s_col[i], 0);
}

// Set slot i to a hue (full saturation/value), syncing slider + swatch + live
// palette. Used by the keypad handler and Reset.
void set_hue(int i, int h) {
  h = ((h % 360) + 360) % 360;
  s_hue[i] = h;
  s_col[i] = lv_color_hsv_to_rgb((uint16_t)h, 100, 100);
  if (s_slider[i]) lv_slider_set_value(s_slider[i], h, LV_ANIM_OFF);
  refresh_swatch(i);
  apply_live();
}

// Seed a slot from an existing colour (open + Reset). Pulls the hue out for the
// slider; the swatch/state keep the exact colour (covers black/white/greys).
void seed(int i, lv_color_t c) {
  s_col[i] = c;
  lv_color_hsv_t hsv = lv_color_to_hsv(c);
  s_hue[i] = hsv.h;
  if (s_slider[i]) lv_slider_set_value(s_slider[i], s_hue[i], LV_ANIM_OFF);
  refresh_swatch(i);
}

// --- input handlers ----------------------------------------------

// nav_slider_add step callback: LEFT/RIGHT tune the hue by kHueStep. ud packs
// the slot index. (UP/DOWN -> PREV/NEXT and the LEFT/RIGHT swallow are handled
// by nav_slider_add's own PREPROCESS handler.)
void hue_step_cb(int dir, void *ud) {
  int i = (int)(intptr_t)ud;
  set_hue(i, s_hue[i] + dir * kHueStep);
}

// Touch drag: the slider class handler already moved the value + fired this.
void slider_val_cb(lv_event_t *e) {
  int i = (int)(intptr_t)lv_event_get_user_data(e);
  int h = lv_slider_get_value(s_slider[i]);
  s_hue[i] = h;
  s_col[i] = lv_color_hsv_to_rgb((uint16_t)h, 100, 100);
  refresh_swatch(i);
  apply_live();
}

// user_data packs (slot << 1) | white.
void bw_cb(lv_event_t *e) {
  intptr_t v = (intptr_t)lv_event_get_user_data(e);
  int i = (int)(v >> 1);
  bool white = v & 1;
  s_col[i] = white ? lv_color_white() : lv_color_black();
  refresh_swatch(i);
  apply_live();
}

void reset_cb(lv_event_t *) {
  Palette d = theme_default_palette();
  seed(BG, d.bg);
  seed(PRIMARY, d.accent1);
  seed(SECONDARY, d.accent2);
  apply_live();
}

void done_cb(lv_event_t *) { editor_leave(); }

// --- build -------------------------------------------------------

lv_obj_t *flex_row(lv_obj_t *parent, lv_coord_t gap) {
  lv_obj_t *r = lv_obj_create(parent);
  lv_obj_remove_style_all(r);
  lv_obj_set_size(r, lv_pct(100), LV_SIZE_CONTENT);
  lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(r, LV_OBJ_FLAG_OVERFLOW_VISIBLE); // don't clip a focus ring
  lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(r, gap, 0);
  return r;
}

lv_obj_t *snap_btn(lv_obj_t *row, const char *text, int slot, bool white) {
  lv_obj_t *b = lv_btn_create(row);
  lv_obj_set_height(b, 28);
  lv_obj_set_style_pad_hor(b, 8, 0);
  lv_obj_set_style_bg_color(b, lv_color_lighten(g_palette.bg, 30), 0);
  lv_obj_add_event_cb(b, bw_cb, LV_EVENT_CLICKED,
                      (void *)(intptr_t)((slot << 1) | (white ? 1 : 0)));
  lv_obj_t *l = lv_label_create(b);
  lv_label_set_text(l, text);
  lv_obj_center(l);
  nav_add(b);
  nav_focus_ring(b, 2);
  return b;
}

void build_section(lv_obj_t *parent, int i) {
  lv_obj_t *sec = lv_obj_create(parent);
  lv_obj_remove_style_all(sec);
  lv_obj_set_size(sec, lv_pct(100), LV_SIZE_CONTENT);
  lv_obj_clear_flag(sec, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(sec, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
  lv_obj_set_flex_flow(sec, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(sec, 5, 0);

  // Row 1: name + right-aligned live swatch.
  lv_obj_t *r1 = flex_row(sec, 6);
  lv_obj_t *name = lv_label_create(r1);
  lv_label_set_text(name, kName[i]);
  lv_obj_set_style_text_color(name, g_palette.accent2, 0);
  lv_obj_set_flex_grow(name, 1);

  s_swatch[i] = lv_obj_create(r1);
  lv_obj_remove_style_all(s_swatch[i]);
  lv_obj_set_size(s_swatch[i], 34, 22);
  lv_obj_set_style_radius(s_swatch[i], 4, 0);
  lv_obj_set_style_border_width(s_swatch[i], 1, 0);
  lv_obj_set_style_border_color(s_swatch[i], g_palette.accent2, 0);
  lv_obj_set_style_border_opa(s_swatch[i], LV_OPA_60, 0);
  lv_obj_set_style_bg_opa(s_swatch[i], LV_OPA_COVER, 0);
  lv_obj_clear_flag(s_swatch[i], LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
  // Passive read-out: never a nav stop, never a touch target (dual-op rule).

  // Row 2: hue slider (grows) + Black / White snap buttons.
  lv_obj_t *r2 = flex_row(sec, 8);
  lv_obj_t *sl = lv_slider_create(r2);
  s_slider[i] = sl;
  lv_slider_set_range(sl, 0, 359);
  lv_obj_set_flex_grow(sl, 1);
  lv_obj_set_width(sl, 10); // grow decides the real width
  lv_obj_set_height(sl, 12);
  lv_obj_add_event_cb(sl, slider_val_cb, LV_EVENT_VALUE_CHANGED,
                      (void *)(intptr_t)i);
  nav_slider_add(sl, hue_step_cb, (void *)(intptr_t)i);
  nav_focus_ring(sl, 2);

  snap_btn(r2, "Black", i, false);
  snap_btn(r2, "White", i, true);
}

} // namespace

void theme_editor_open() {
  if (s_root) return;

  s_root = lv_obj_create(lv_scr_act());
  lv_obj_remove_style_all(s_root);
  lv_obj_add_style(s_root, theme_style_screen_bg(), 0);
  lv_obj_set_size(s_root, SCREEN_W, SCREEN_H);
  lv_obj_set_pos(s_root, 0, 0);
  lv_obj_add_flag(s_root, LV_OBJ_FLAG_CLICKABLE); // swallow taps to the layer below
  lv_obj_clear_flag(s_root, LV_OBJ_FLAG_SCROLLABLE);

  s_hdr = header_create(s_root, "THEME", editor_leave);

  lv_obj_t *body = lv_obj_create(s_root);
  lv_obj_remove_style_all(body);
  lv_obj_set_pos(body, 0, HEADER_H);
  lv_obj_set_size(body, SCREEN_W, SCREEN_H - HEADER_H);
  lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_all(body, 10, 0);
  lv_obj_set_style_pad_row(body, 12, 0);
  lv_obj_set_style_bg_opa(body, LV_OPA_TRANSP, 0);

  nav_push(editor_leave);
  nav_set_grid_cols(0); // linear: UP/DOWN walk the stops, sliders eat LEFT/RIGHT

  for (int i = 0; i < NCOL; i++) build_section(body, i);

  // Footer: Reset (compiled default) + Done (save + leave).
  lv_obj_t *foot = flex_row(body, 10);
  lv_obj_set_flex_align(foot, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_t *reset = lv_btn_create(foot);
  lv_obj_set_style_bg_color(reset, lv_color_lighten(g_palette.bg, 30), 0);
  lv_obj_add_event_cb(reset, reset_cb, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *rl = lv_label_create(reset);
  lv_label_set_text(rl, "Reset");
  lv_obj_center(rl);
  nav_add(reset);
  nav_focus_ring(reset, 2);

  lv_obj_t *done = lv_btn_create(foot);
  lv_obj_set_style_bg_color(done, g_palette.accent1, 0);
  lv_obj_add_event_cb(done, done_cb, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *dl = lv_label_create(done);
  lv_label_set_text(dl, "Done");
  lv_obj_center(dl);
  nav_add(done);
  nav_focus_ring(done, 2);

  // Seed from the live palette (no apply - nothing changed yet).
  seed(BG, g_palette.bg);
  seed(PRIMARY, g_palette.accent1);
  seed(SECONDARY, g_palette.accent2);

  if (s_slider[BG]) lv_group_focus_obj(s_slider[BG]);
  nav_attach_header(s_hdr); // ESC lifts to the back chevron; ENTER there leaves

  Serial.println("theme: editor opened");
}

namespace {

void editor_close_async(void *) {
  if (!s_root) return;
  theme_save();
  nav_pop();
  lv_obj_del(s_root);
  s_root = s_hdr = nullptr;
  for (int i = 0; i < NCOL; i++) s_slider[i] = s_swatch[i] = nullptr;
  Serial.println("theme: editor closed (palette saved)");
}

void editor_leave() { lv_async_call(editor_close_async, nullptr); }

} // namespace
