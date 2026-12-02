// LVGL + TFT_eSPI glue. Owns the TFT_eSPI instance, the LVGL display driver,
// and (since LV_TICK_CUSTOM uses millis() directly, see lv_conf.h) does NOT
// need a manual tick call - just lv_timer_handler() on a loop.
#pragma once

#include <TFT_eSPI.h>

// The single TFT_eSPI instance, shared read-only with other modules that
// need it directly (currently none - touch and SD use their own buses).
extern TFT_eSPI tft;

// Brings up the backlight, TFT_eSPI, LVGL core, and the LVGL display driver.
// Call once from setup(), before creating any LVGL objects.
void display_init();
