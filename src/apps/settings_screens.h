// The read-only / single-control Settings sub-screens, opened from rows in the
// Settings menu (src/apps/settings.cpp). All three use the same chrome as the
// rest of the app: header + back chevron, one nav-walkable body, ESC lifts to
// the header. Only one is ever on screen at a time (each covers the Settings
// list), so they share one root internally.
//
//   brightness_open() - a single hue-style slider driving the LEDC backlight
//                       live; the level persists on the way out.
//   about_open()      - device / firmware spec sheet (chip, flash, heap, SDK,
//                       LVGL, build date). Read-only; arrows scroll it.
//   storage_open()    - SD used/total bar + a one-pass count of files per app.
#pragma once

void brightness_open();
void about_open();
void storage_open();
