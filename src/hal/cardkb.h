// Step 12: real M5Stack CardKB (I2C, addr 0x5F on the CN1 header) as the keypad
// source. Replaces nothing downstream - it just injects into the same
// keypad_inject() queue the Serial stub used, so nav.cpp / the LVGL keypad
// indev are unchanged.
//
// The CardKB reports one byte per physical key press (0x00 = nothing pending),
// which is already the "discrete press" model the notes editor relies on for
// one-row-per-key cursor motion - no long-press repeat is synthesised.
#pragma once

#include <stdbool.h>

// Wire.begin on the CN1 pins + probe 0x5F. Safe to call with no keyboard
// attached - cardkb_present() just stays false and cardkb_poll() keeps
// re-probing so a later hot-plug works without a reboot.
void cardkb_init();

// Call from loop(). Throttled internally; reads at most one key per call and
// injects the translated code. Returns true only on the poll where the
// connected/absent state flipped, so the caller can refresh the header icon
// (header_refresh_kb()).
bool cardkb_poll();

bool cardkb_present();
