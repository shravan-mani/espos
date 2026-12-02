// Abstract keypad input for the shared navigation model.
//
// Step 5 feeds this from Serial (main's loop() calls keypad_inject on WASD /
// Enter / Esc / arrow escape codes). Step 12 replaces the source with the
// real M5Stack CardKB I2C poll driver - and nothing downstream changes,
// because everything navigates against this indev + the nav.h group, not the
// source.
//
// Keys pass through verbatim (LV_KEY_UP/DOWN/LEFT/RIGHT/ENTER/ESC). The
// row/column meaning of the arrows is applied by nav.cpp's grid handler, not
// here, so a future app that wants raw arrows (a slider, say) can still get
// them.
#pragma once

#include <lvgl.h>
#include <stdint.h>

void keypad_init();
lv_indev_t *keypad_indev();
void keypad_inject(uint32_t key);

// Drop every key still queued. A half-delivered PRESSED whose RELEASED is still
// pending is left to complete - that only finishes a keystroke LVGL already
// acted on. nav.cpp calls this on each level push/pop so a key buffered before
// a screen change (e.g. the 2nd half of a CR+LF Enter, or a fast double-tap)
// can't bleed onto a widget the new screen auto-focuses.
void keypad_flush();

// Serial-stub input interpretation. Nav mode (default): the stub maps
// WASD/arrows/Enter/Q to navigation keys. Text mode: printable bytes pass
// through verbatim as characters (for the notes editor), arrows still work,
// and a lone ESC means "leave". The real CardKB (step 12) ignores this flag -
// it always sends characters plus real arrow/enter/backspace codes.
void keypad_set_text_mode(bool on);
bool keypad_text_mode();
