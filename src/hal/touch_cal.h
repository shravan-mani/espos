// Touch calibration model + solver + persistence. Deliberately UI-free so it
// can be driven by the stage-4 bring-up flow now and the Settings app's
// "Recalibrate touch" action later without change.
//
// Model: an affine map from raw XPT2046 plate readings to screen pixels
//   screen_x = ax*raw_x + bx*raw_y + cx
//   screen_y = ay*raw_x + by*raw_y + cy
// One 6-coefficient fit absorbs axis swap, per-axis mirroring, scale, offset
// and small skew - i.e. everything the old TOUCH_CAL_SWAP / TOUCH_INVERT_* /
// min-max knobs did, plus cases they couldn't express.
#pragma once

#include <stdint.h>

struct TouchCal {
  uint16_t magic; // kTouchCalMagic when valid
  float ax, bx, cx;
  float ay, by, cy;
};

static const uint16_t kTouchCalMagic = 0xCA71;

// Fallback map built from the compile-time TOUCH_CAL_* constants in config.h.
// Used when NVS holds no calibration yet, so behaviour matches the pre-
// calibration-flow build until the user runs a calibration.
TouchCal touch_cal_default();

// Least-squares affine fit from n>=3 correspondences (raw_x[i],raw_y[i]) ->
// (scr_x[i],scr_y[i]). Returns false if the points are degenerate (collinear
// / all-identical) so the caller can ask the user to redo it.
bool touch_cal_solve(const int32_t *raw_x, const int32_t *raw_y,
                     const int32_t *scr_x, const int32_t *scr_y, int n,
                     TouchCal *out);

// Largest single-point error (pixels) of `c` against the given points - the
// calibration flow uses this to reject a sloppy fit before saving.
float touch_cal_max_residual(const TouchCal &c, const int32_t *raw_x,
                             const int32_t *raw_y, const int32_t *scr_x,
                             const int32_t *scr_y, int n);

// Apply `c` to one raw reading, clamped to the screen.
void touch_cal_apply(const TouchCal &c, int16_t raw_x, int16_t raw_y,
                     int16_t *scr_x, int16_t *scr_y);

// NVS (Preferences) load/save. touch_cal_load returns false if absent or the
// stored blob fails the magic check.
bool touch_cal_load(TouchCal *out);
void touch_cal_save(const TouchCal &c);
void touch_cal_clear();
