#include "reader/reader_settings.h"
#include "config.h"

#include <Arduino.h>
#include <Preferences.h>

// Generated font families (src/fonts/reader_{rounded,serif}_{14,16,20,24}.c,
// built from Quicksand / Bitter with lv_font_conv - see tools/fonts/README.md).
// They're compiled in unconditionally; no build flag needed.
extern "C" {
extern const lv_font_t reader_rounded_14, reader_rounded_16, reader_rounded_20,
    reader_rounded_24;
extern const lv_font_t reader_serif_14, reader_serif_16, reader_serif_20,
    reader_serif_24;
}

namespace {

uint8_t s_size = 1; // default ~16 px
uint8_t s_face = 0;
uint8_t s_bg = 2; // Paper

const lv_font_t *const kMont[RDR_SIZES] = {
    &lv_font_montserrat_14,
    &lv_font_montserrat_16,
    &lv_font_montserrat_20,
    &lv_font_montserrat_24,
};

const lv_coord_t kLineSpace[RDR_SIZES] = {4, 5, 7, 9};

// bg, fg, dim
const ReaderBg kBg[RDR_BGS] = {
    {LV_COLOR_MAKE(0x00, 0x00, 0x00), LV_COLOR_MAKE(0xD6, 0xD6, 0xD6),
     LV_COLOR_MAKE(0x80, 0x80, 0x80)},
    {LV_COLOR_MAKE(0xFF, 0xFF, 0xFF), LV_COLOR_MAKE(0x14, 0x14, 0x14),
     LV_COLOR_MAKE(0x80, 0x80, 0x80)},
    {LV_COLOR_MAKE(0xE8, 0xDC, 0xC4), LV_COLOR_MAKE(0x3A, 0x2E, 0x1E),
     LV_COLOR_MAKE(0x8A, 0x76, 0x54)},
};

} // namespace

void reader_settings_load() {
  Preferences p;
  if (p.begin(NVS_NAMESPACE, true)) {
    s_size = p.getUChar(NVS_KEY_RDR_SIZE, 1);
    s_face = p.getUChar(NVS_KEY_RDR_FACE, 0);
    s_bg = p.getUChar(NVS_KEY_RDR_BG, 2);
    p.end();
  }
  if (s_size >= RDR_SIZES) s_size = 1;
  if (s_face >= RDR_FACES) s_face = 0;
  if (s_bg >= RDR_BGS) s_bg = 2;
}

void reader_settings_save() {
  Preferences p;
  if (p.begin(NVS_NAMESPACE, false)) {
    p.putUChar(NVS_KEY_RDR_SIZE, s_size);
    p.putUChar(NVS_KEY_RDR_FACE, s_face);
    p.putUChar(NVS_KEY_RDR_BG, s_bg);
    p.end();
  }
}

uint8_t rdr_size() { return s_size; }
uint8_t rdr_face() { return s_face; }
uint8_t rdr_bg() { return s_bg; }
void rdr_set_size(uint8_t v) { s_size = v < RDR_SIZES ? v : RDR_SIZES - 1; }
void rdr_set_face(uint8_t v) { s_face = v < RDR_FACES ? v : 0; }
void rdr_set_bg(uint8_t v) { s_bg = v < RDR_BGS ? v : 0; }

const lv_font_t *rdr_font() {
  int s = s_size < RDR_SIZES ? s_size : 1;
  static const lv_font_t *const kRounded[RDR_SIZES] = {
      &reader_rounded_14, &reader_rounded_16, &reader_rounded_20,
      &reader_rounded_24};
  static const lv_font_t *const kSerif[RDR_SIZES] = {
      &reader_serif_14, &reader_serif_16, &reader_serif_20, &reader_serif_24};
  if (s_face == 1) return kRounded[s];
  if (s_face == 2) return kSerif[s];
  return kMont[s];
}

lv_coord_t rdr_line_space() {
  return kLineSpace[s_size < RDR_SIZES ? s_size : 1];
}

ReaderBg rdr_bg_colors() { return kBg[s_bg < RDR_BGS ? s_bg : 0]; }
ReaderBg rdr_bg_colors_of(uint8_t bg) { return kBg[bg < RDR_BGS ? bg : 0]; }

const char *rdr_face_name(uint8_t i) {
  static const char *n[RDR_FACES] = {"Standard", "Rounded", "Serif"};
  return n[i < RDR_FACES ? i : 0];
}
const char *rdr_bg_name(uint8_t i) {
  static const char *n[RDR_BGS] = {"Black", "White", "Paper"};
  return n[i < RDR_BGS ? i : 0];
}
