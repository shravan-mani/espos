// Display backlight (PIN_TFT_BL) as an LEDC PWM output.
//
// display_init() drives the pin plain-HIGH so the panel lights at boot;
// backlight_init() then takes it over with an LEDC channel and restores the
// last level saved in NVS. Settings > Brightness calls backlight_set_percent()
// live on every slider move and backlight_save() when the screen is left.
#pragma once

#include <stdint.h>

// Floor so the brightness slider can never black the screen out and strand the
// user with no way back.
static const uint8_t BACKLIGHT_MIN_PCT = 5;

void backlight_init();                    // LEDC setup + restore saved level
void backlight_set_percent(uint8_t pct);  // clamp to [BACKLIGHT_MIN_PCT, 100], apply now
uint8_t backlight_percent();              // current level
void backlight_save();                    // persist the current level to NVS
