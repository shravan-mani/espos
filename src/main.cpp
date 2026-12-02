// Stage 6: SD card. Mounted on VSPI at boot; the Notes / File-manager / Books
// apps now list real files off the card through the shared file-list screen
// (src/ui/filelist). Dual-input model from stage 5 (touch pointer + Serial
// keypad stub, one nav group stack) still drives everything.
//
// Serial keys (navigation only): W/A/S/D or arrow keys = move focus,
// Enter = activate, Q = back/esc.
#include <Arduino.h>
#include <lvgl.h>
#include "config.h"
#include "hal/display.h"
#include "hal/touch.h"
#include "hal/touch_cal.h"
#include "hal/keypad.h"
#include "hal/cardkb.h"
#include "hal/sd.h"
#include "hal/backlight.h"
#include "hal/sound.h"
#include "ui/theme.h"
#include "ui/nav.h"
#include "ui/header.h"
#include "ui/launcher.h"
#include "ui/touch_calibrate.h"

static void on_cal_done(bool ok) {
  Serial.printf("calibration %s\n", ok ? "accepted + saved" : "cancelled");
}

// Background SD watchdog: re-probe the card every SD_HEALTH_MS. On a confirmed
// drop it remounts and dims the status icon; while a card is absent it keeps
// retrying the mount so a re-inserted card recovers without a reboot.
static void sd_health_cb(lv_timer_t *) {
  if (sd_health_check()) header_refresh_sd();
}

// Map a Serial byte stream to keypad injections. Handles bare WASD/Enter/Q
// plus VT100 arrow escape sequences (ESC [ A/B/C/D) from a real terminal.
// While the keypad is in text mode (notes editor) printable bytes pass through
// as characters instead - arrows and a lone ESC still navigate.
static void pump_serial() {
  static uint8_t esc = 0;       // 0 idle, 1 saw ESC, 2 saw ESC-[
  static uint32_t esc_ms = 0;   // when we saw the lone ESC
  static char eol = 0;          // last CR/LF byte, for CR+LF pair folding

  // A solitary Esc keypress is just 0x1b with nothing after it, so it can't be
  // told apart from the start of an arrow sequence (ESC [ A) until either the
  // next byte arrives or a gap proves there isn't one. Once the input is idle
  // and the gap is clear, flush it as LV_KEY_ESC - otherwise pressing Esc in a
  // plain terminal appears to do nothing (nav mode) or lags a keystroke.
  if (esc == 1 && !Serial.available() && millis() - esc_ms > 50) {
    esc = 0;
    keypad_inject(LV_KEY_ESC);
  }

  while (Serial.available()) {
    int c = Serial.read();
    const bool tm = keypad_text_mode();

    if (esc == 1) {
      if (c == '[') { esc = 2; continue; }
      esc = 0;
      keypad_inject(LV_KEY_ESC); // lone ESC: switch between app content and its header
      continue;
    }
    if (esc == 2) {
      switch (c) {
        case 'A': keypad_inject(LV_KEY_UP); break;
        case 'B': keypad_inject(LV_KEY_DOWN); break;
        case 'C': keypad_inject(LV_KEY_RIGHT); break;
        case 'D': keypad_inject(LV_KEY_LEFT); break;
      }
      esc = 0;
      continue;
    }

    if (c == 0x1b) { esc = 1; esc_ms = millis(); continue; }

    // A terminal set to CR+LF line endings sends two bytes for one Enter. Fold
    // a \r\n (or \n\r) pair into a single keystroke, else that one Enter fires
    // twice and the second press falls through onto whatever the first just
    // brought up - the auto-focused first row of a Notes/Books list, or the
    // book row under a closing reader. Two *separate* Enters are still two.
    if (c == '\r' || c == '\n') {
      const bool second_half =
          (c == '\n' && eol == '\r') || (c == '\r' && eol == '\n');
      eol = (char)c;
      if (second_half) { eol = 0; continue; }
      keypad_inject(tm ? '\n' : LV_KEY_ENTER); // LV_KEY_ENTER == '\n'
      continue;
    }
    eol = 0;

    if (tm) {
      if (c == 0x08 || c == 0x7f) keypad_inject(LV_KEY_BACKSPACE);
      else if (c >= 0x20 && c < 0x7f) keypad_inject((uint32_t)c);
      continue;
    }

    switch (c) {
      case 'w': case 'W': keypad_inject(LV_KEY_UP); break;
      case 's': case 'S': keypad_inject(LV_KEY_DOWN); break;
      case 'a': case 'A': keypad_inject(LV_KEY_LEFT); break;
      case 'd': case 'D': keypad_inject(LV_KEY_RIGHT); break;
      case 'q': case 'Q': keypad_inject(LV_KEY_ESC); break;
    }
  }
}

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println();
  Serial.println("espos stage 6: SD card");
  Serial.printf("Free heap before display_init: %u bytes\n", ESP.getFreeHeap());

  display_init();
  backlight_init(); // take PIN_TFT_BL over with LEDC PWM + restore saved level
  sound_init();
  theme_load(); // pull the persisted palette from NVS before styles are built
  theme_init();
  touch_init();
  keypad_init();
  cardkb_init(); // real M5Stack CardKB on CN1 - feeds the same keypad queue
  sd_init();
  sd_debug_dump(); // boot-time listing of what's actually on the card
  Serial.printf("Free heap after LVGL + SD: %u bytes\n", ESP.getFreeHeap());

  nav_init(keypad_indev());
  launcher_build();

  lv_timer_create(sd_health_cb, SD_HEALTH_MS, nullptr);

  TouchCal stored;
  if (!touch_cal_load(&stored)) {
    Serial.println("no stored touch calibration - starting calibration flow");
    touch_calibrate_start(on_cal_done);
  }

  Serial.printf("Free heap after launcher + touch + keypad: %u bytes\n",
                ESP.getFreeHeap());
}

void loop() {
  pump_serial();  // Serial nav stub, kept for debugging alongside the CardKB
  if (cardkb_poll()) header_refresh_kb(); // real keyboard -> keypad queue; icon on connect/drop
  lv_timer_handler();
  delay(5);
}
