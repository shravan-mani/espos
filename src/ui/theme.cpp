#include "theme.h"
#include "config.h"
#include <Preferences.h>

// v1 default: black / red / white, in that order. Kept as a named constant so
// theme_default_palette() (the editor's "reset") and the live g_palette share
// one source.
static const Palette kDefaultPalette = {
    lv_color_hex(0x000000), // bg: black
    lv_color_hex(0xE53935), // accent1 / primary: red
    lv_color_hex(0xFFFFFF), // accent2 / secondary: white
};

Palette g_palette = kDefaultPalette;

// On-card/NVS form: three packed 0x00RRGGBB words.
struct StoredTheme {
  uint32_t bg, primary, secondary;
};

static lv_style_t style_screen_bg;
static lv_style_t style_tile;
static lv_style_t style_tile_focused;
static lv_style_t style_status_bar;
static lv_style_t style_subtitle;
static bool styles_created = false;

// Tiles/status bar read as distinct cards even against a pure-black
// background - lifted off g_palette.bg rather than a second hardcoded color,
// so it still tracks a future bg edit.
static lv_color_t card_bg_color() {
  return lv_color_lighten(g_palette.bg, 24);
}

static void apply_styles() {
  lv_style_set_bg_color(&style_screen_bg, g_palette.bg);
  lv_style_set_bg_opa(&style_screen_bg, LV_OPA_COVER);

  lv_style_set_bg_color(&style_tile, card_bg_color());
  lv_style_set_bg_opa(&style_tile, LV_OPA_COVER);
  lv_style_set_border_color(&style_tile, g_palette.accent2);
  lv_style_set_border_width(&style_tile, 2);
  lv_style_set_border_opa(&style_tile, LV_OPA_50);
  lv_style_set_radius(&style_tile, 10);
  lv_style_set_pad_all(&style_tile, 8);
  lv_style_set_text_color(&style_tile, g_palette.accent2);

  // Focused tile: same card, but the border becomes accent1 and thickens -
  // this doubles as the keypad-navigation focus ring once stage 5 lands.
  lv_style_set_bg_color(&style_tile_focused, card_bg_color());
  lv_style_set_bg_opa(&style_tile_focused, LV_OPA_COVER);
  lv_style_set_border_color(&style_tile_focused, g_palette.accent1);
  lv_style_set_border_width(&style_tile_focused, 3);
  lv_style_set_border_opa(&style_tile_focused, LV_OPA_COVER);
  lv_style_set_radius(&style_tile_focused, 10);
  lv_style_set_pad_all(&style_tile_focused, 8);
  lv_style_set_text_color(&style_tile_focused, g_palette.accent2);

  lv_style_set_bg_color(&style_status_bar, card_bg_color());
  lv_style_set_bg_opa(&style_status_bar, LV_OPA_COVER);
  lv_style_set_border_side(&style_status_bar, LV_BORDER_SIDE_BOTTOM);
  lv_style_set_border_color(&style_status_bar, g_palette.accent1);
  lv_style_set_border_width(&style_status_bar, 2);
  lv_style_set_border_opa(&style_status_bar, LV_OPA_COVER);
  lv_style_set_text_color(&style_status_bar, g_palette.accent2);
  lv_style_set_pad_all(&style_status_bar, 4);

  lv_style_set_text_color(&style_subtitle, g_palette.accent2);
  lv_style_set_text_opa(&style_subtitle, LV_OPA_60);
}

void theme_init() {
  if (!styles_created) {
    lv_style_init(&style_screen_bg);
    lv_style_init(&style_tile);
    lv_style_init(&style_tile_focused);
    lv_style_init(&style_status_bar);
    lv_style_init(&style_subtitle);
    styles_created = true;
  }
  apply_styles();
}

void theme_set_palette(const Palette &p) {
  g_palette = p;
  apply_styles();
  // Tells LVGL every object using these style objects needs a re-render -
  // this is what makes a future live palette edit apply instantly with no
  // per-screen rebuild.
  lv_obj_report_style_change(&style_screen_bg);
  lv_obj_report_style_change(&style_tile);
  lv_obj_report_style_change(&style_tile_focused);
  lv_obj_report_style_change(&style_status_bar);
  lv_obj_report_style_change(&style_subtitle);
}

Palette theme_default_palette() { return kDefaultPalette; }

void theme_load() {
  Preferences p;
  if (!p.begin(NVS_NAMESPACE, true)) return;
  StoredTheme st;
  size_t got = p.getBytes(NVS_KEY_THEME, &st, sizeof(st));
  p.end();
  if (got != sizeof(st)) return; // nothing stored / stale size - keep default
  g_palette.bg = lv_color_hex(st.bg & 0xFFFFFF);
  g_palette.accent1 = lv_color_hex(st.primary & 0xFFFFFF);
  g_palette.accent2 = lv_color_hex(st.secondary & 0xFFFFFF);
}

void theme_save() {
  Preferences p;
  if (!p.begin(NVS_NAMESPACE, false)) return;
  StoredTheme st = {
      lv_color_to32(g_palette.bg) & 0xFFFFFF,
      lv_color_to32(g_palette.accent1) & 0xFFFFFF,
      lv_color_to32(g_palette.accent2) & 0xFFFFFF,
  };
  p.putBytes(NVS_KEY_THEME, &st, sizeof(st));
  p.end();
}

lv_style_t *theme_style_screen_bg() { return &style_screen_bg; }
lv_style_t *theme_style_tile() { return &style_tile; }
lv_style_t *theme_style_tile_focused() { return &style_tile_focused; }
lv_style_t *theme_style_status_bar() { return &style_status_bar; }
lv_style_t *theme_style_subtitle() { return &style_subtitle; }
