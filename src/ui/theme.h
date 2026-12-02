// Central palette + shared styling for espos. Every screen (launcher, and
// every app added later) should style itself from these, not from one-off
// hardcoded colors, so a future Settings app can make the palette editable
// by changing only this module's state.
#pragma once

#include <lvgl.h>

struct Palette {
  lv_color_t bg;      // screen/base background
  lv_color_t accent1; // primary accent - focus/emphasis (default: red)
  lv_color_t accent2; // secondary accent - body text/icons (default: white)
};

// v1 default, per project direction: black / red / white, in that order.
extern Palette g_palette;

// Initializes the shared styles from g_palette. Call once after display_init().
void theme_init();

// Swaps the active palette and restyles every object already using the
// shared styles below (no per-app rebuild needed). The theme editor
// (Settings > Theme, src/apps/theme_editor.cpp) calls this live on every
// slider move; it calls theme_save() to persist.
void theme_set_palette(const Palette &p);

// Load the persisted palette from NVS into g_palette. Call once at boot,
// before theme_init(). With nothing stored, g_palette keeps its compiled
// default (theme_default_palette()).
void theme_load();

// Persist the current g_palette to NVS (key NVS_KEY_THEME).
void theme_save();

// The compiled-in v1 default (black / red / white), for a "reset" action.
Palette theme_default_palette();

// Shared styles, derived from g_palette. Apps should lv_obj_add_style()
// these rather than styling colors ad hoc, so palette edits apply
// everywhere at once.
lv_style_t *theme_style_screen_bg();   // full-screen background
lv_style_t *theme_style_tile();        // unfocused app tile card
lv_style_t *theme_style_tile_focused(); // focused/selected app tile card
lv_style_t *theme_style_status_bar();  // top status bar strip
lv_style_t *theme_style_subtitle();    // dimmed secondary text (tile subtitles)
