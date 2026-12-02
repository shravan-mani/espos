// Reusable full-screen touch calibration flow.
//
// Puts an opaque layer over everything (on lv_layer_top(), so it works from
// any screen), walks the user through five crosshair taps, fits a
// least-squares affine TouchCal, lets them verify it with a follow-the-finger
// dot, then persists it and removes itself.
//
//   done_cb(true)  - a calibration was accepted and saved to NVS
//   done_cb(false) - cancelled (hold anywhere ~3s); previous cal left intact
//
// Stage-4 bring-up calls this when NVS has no calibration; the Settings app's
// "Recalibrate touch" action calls the exact same function later.
#pragma once

void touch_calibrate_start(void (*done_cb)(bool ok));
