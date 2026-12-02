// Reader view settings: text size, font face, page colour. Persisted to NVS
// (keys in config.h) and shared by reader.cpp (the page view) and its menu.
//
// Size steps map to bundled Montserrat sizes, so the size control works with
// zero extra font assets. Faces 1/2 (Rounded/Serif) need generated lv_font
// files - see tools/fonts/README.md; until they're built those faces fall
// back to Montserrat (the setting still persists and re-paginates).
#pragma once

#include <lvgl.h>
#include <stdint.h>

enum { RDR_SIZES = 4, RDR_FACES = 3, RDR_BGS = 3 };

struct ReaderBg {
  lv_color_t bg;
  lv_color_t fg;
  lv_color_t dim; // header text / page counter on this background
};

void reader_settings_load();
void reader_settings_save();

uint8_t rdr_size();
uint8_t rdr_face();
uint8_t rdr_bg();
void rdr_set_size(uint8_t v); // clamped 0..RDR_SIZES-1
void rdr_set_face(uint8_t v);
void rdr_set_bg(uint8_t v);

const lv_font_t *rdr_font();      // for the current face + size
lv_coord_t rdr_line_space();      // scales with size
ReaderBg rdr_bg_colors();         // for the current bg choice
ReaderBg rdr_bg_colors_of(uint8_t bg);

const char *rdr_face_name(uint8_t i); // "Standard" / "Rounded" / "Serif"
const char *rdr_bg_name(uint8_t i);   // "Black" / "White" / "Paper"
