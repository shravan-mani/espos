#include "hal/keypad.h"
#include <Arduino.h>

static lv_indev_t *s_indev = nullptr;

// Small ring buffer of pending key codes. Injected from loop() (task context),
// drained in keypad_read_cb (LVGL timer context) - single producer, single
// consumer, so plain indices are fine.
static const uint8_t kBufN = 16;
static uint32_t s_buf[kBufN];
static uint8_t s_head = 0, s_tail = 0;

static uint32_t s_cur = 0;          // last key handed to LVGL
static bool s_release_pending = false;

static bool s_text_mode = false;
void keypad_set_text_mode(bool on) { s_text_mode = on; }
bool keypad_text_mode() { return s_text_mode; }

void keypad_inject(uint32_t key) {
  uint8_t next = (uint8_t)((s_head + 1) % kBufN);
  if (next == s_tail) return; // queue full - drop
  s_buf[s_head] = key;
  s_head = next;
}

void keypad_flush() {
  s_tail = s_head; // discard the queue; any pending RELEASED still goes out
}

// One queued key becomes a PRESSED read followed by a RELEASED read, so LVGL
// sees a clean keystroke (focus moves on NEXT/PREV press; CLICKED fires on
// ENTER release).
static void keypad_read_cb(lv_indev_drv_t *drv, lv_indev_data_t *data) {
  (void)drv;

  if (s_release_pending) {
    s_release_pending = false;
    data->key = s_cur;
    data->state = LV_INDEV_STATE_RELEASED;
    return;
  }

  if (s_tail != s_head) {
    s_cur = s_buf[s_tail];
    s_tail = (uint8_t)((s_tail + 1) % kBufN);
    data->key = s_cur;
    data->state = LV_INDEV_STATE_PRESSED;
    s_release_pending = true;
    data->continue_reading = true; // resolve the RELEASED in the same pass
    return;
  }

  data->key = s_cur;
  data->state = LV_INDEV_STATE_RELEASED;
}

void keypad_init() {
  static lv_indev_drv_t drv;
  lv_indev_drv_init(&drv);
  drv.type = LV_INDEV_TYPE_KEYPAD;
  drv.read_cb = keypad_read_cb;
  s_indev = lv_indev_drv_register(&drv);
  Serial.println("keypad: LVGL keypad indev registered (Serial stub source)");
}

lv_indev_t *keypad_indev() { return s_indev; }
