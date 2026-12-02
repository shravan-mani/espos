#include "hal/cardkb.h"
#include "hal/keypad.h"
#include "config.h"

#include <Arduino.h>
#include <Wire.h>
#include <lvgl.h>

static bool     s_present  = false;
static uint32_t s_next_ms  = 0;

// How often to read a key while the CardKB is present. 20 ms (50 Hz) is well
// past typing speed and keeps I2C traffic off the critical path of
// lv_timer_handler(). While it's absent, re-probe once a second.
static const uint32_t kPollMs  = 20;
static const uint32_t kProbeMs = 1000;

static bool probe() {
  Wire.beginTransmission((uint8_t)CARDKB_I2C_ADDR);
  return Wire.endTransmission() == 0;
}

void cardkb_init() {
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL);
  Wire.setClock(100000);
  s_present = probe();
  Serial.printf("cardkb: %s at 0x%02X (SDA=%d SCL=%d)\n",
                s_present ? "found" : "not found - will keep probing",
                CARDKB_I2C_ADDR, PIN_I2C_SDA, PIN_I2C_SCL);
}

bool cardkb_present() { return s_present; }

// One raw CardKB byte -> one LVGL keypad code, injected as a discrete press.
// Deliberately mode-independent (see keypad.h): printable bytes always go
// through as characters, control keys always map to their LV_KEY_*. In nav
// mode the printable ones are simply inert (the launcher/list/btnmatrix only
// act on the arrows + ENTER); in the notes editor's text mode the textarea
// consumes them. ENTER is LV_KEY_ENTER in both - it equals '\n', so it both
// activates a focused widget and inserts a newline in a textarea.
static void translate(uint8_t c) {
  switch (c) {
    case 0xB4: keypad_inject(LV_KEY_LEFT);      return;
    case 0xB5: keypad_inject(LV_KEY_UP);        return;
    case 0xB6: keypad_inject(LV_KEY_DOWN);      return;
    case 0xB7: keypad_inject(LV_KEY_RIGHT);     return;
    case '\r':
    case '\n': keypad_inject(LV_KEY_ENTER);     return;
    case 0x1B: keypad_inject(LV_KEY_ESC);       return;  // lifts focus to header
    case 0x08:
    case 0x7F: keypad_inject(LV_KEY_BACKSPACE); return;
    case '\t': keypad_inject(LV_KEY_NEXT);      return;  // Tab -> next focus stop
    default:
      if (c >= 0x20 && c < 0x7F) keypad_inject((uint32_t)c);
      return;
  }
}

bool cardkb_poll() {
  uint32_t now = millis();
  if ((int32_t)(now - s_next_ms) < 0) return false;

  if (!s_present) {
    s_next_ms = now + kProbeMs;
    if (!probe()) return false;
    s_present = true;
    Serial.println("cardkb: connected");
    return true;                            // absent -> present
  }

  s_next_ms = now + kPollMs;

  if (Wire.requestFrom((uint8_t)CARDKB_I2C_ADDR, (uint8_t)1) != 1) {
    s_present = false;                       // dropped off the bus / unplugged
    Serial.println("cardkb: lost - re-probing");
    return true;                            // present -> absent
  }

  uint8_t c = (uint8_t)Wire.read();
  if (c != 0x00) translate(c);
  return false;
}
