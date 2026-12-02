// XPT2046 resistive touch, driven over bit-banged SPI (its pins match neither
// hardware SPI bus - TFT owns HSPI, SD owns VSPI - so this cannot be a real
// shared bus; see config.h / the plan's pin analysis). Exposes one LVGL
// pointer indev, a raw sampler, and the active calibration.
#pragma once

#include <lvgl.h>
#include <stdint.h>
#include "hal/touch_cal.h"

struct TouchSample {
  int16_t raw_x, raw_y; // trimmed-average 12-bit XPT2046 readings (0..4095)
  int16_t x, y;         // raw mapped through the active calibration
  bool pressed;
};

// Configures the bit-banged pins, loads the stored calibration (or the
// config.h fallback), and registers the LVGL pointer indev. Call once after
// display_init().
void touch_init();

// The registered pointer input device - for lv_indev_set_group() etc. when
// the shared lv_group_t lands in stage 5.
lv_indev_t *touch_indev();

// One debounced read: raw + calibrated + pressed. Safe any time after
// touch_init().
bool touch_sample(TouchSample *out);

// Raw plate reading only, no calibration - for the calibration flow itself.
// Returns false when nothing is touching.
bool touch_read_raw(int16_t *raw_x, int16_t *raw_y);

// Active calibration used by touch_sample() / the LVGL indev.
const TouchCal *touch_get_cal();

// Swap in a new calibration immediately; if persist, also write it to NVS.
void touch_set_cal(const TouchCal &c, bool persist);
