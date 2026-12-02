#include "hal/touch.h"
#include "config.h"
#include <Arduino.h>
#include <stdlib.h>

// XPT2046 control byte: bit7 start=1, bits6-4 channel, bit3 MODE (0 = 12-bit),
// bit2 SER/DFR (0 = differential), bits1-0 PD (00 = keep PENIRQ enabled
// between conversions). 0xD0 selects the X plate, 0x90 the Y plate - the
// same convention the board's diagnostic sketch used, so its captured
// TOUCH_CAL_SWAP=0 stays valid here.
static const uint8_t CMD_X = 0xD0;
static const uint8_t CMD_Y = 0x90;

static lv_indev_t *s_indev = nullptr;
static int16_t s_last_x = 0, s_last_y = 0;
static TouchCal s_cal;

static inline void clk_high() {
  digitalWrite(PIN_TOUCH_CLK, HIGH);
  delayMicroseconds(TOUCH_CLK_DELAY_US);
}
static inline void clk_low() {
  digitalWrite(PIN_TOUCH_CLK, LOW);
  delayMicroseconds(TOUCH_CLK_DELAY_US);
}

// One bit-banged XPT2046 conversion: shift an 8-bit command out on DIN
// MSB-first, then clock the 12-bit result in on DOUT MSB-first. Caller owns CS.
static uint16_t xpt_read(uint8_t cmd) {
  clk_low();
  for (int i = 7; i >= 0; i--) {
    digitalWrite(PIN_TOUCH_DIN, (cmd >> i) & 0x01);
    clk_high();
    clk_low();
  }
  // DOUT's MSB is valid right after the command's 8th falling edge.
  uint16_t val = 0;
  for (int i = 11; i >= 0; i--) {
    clk_high();
    val |= (uint16_t)digitalRead(PIN_TOUCH_DOUT) << i;
    clk_low();
  }
  return val;
}

static int cmp_u16(const void *a, const void *b) {
  return (int)*(const uint16_t *)a - (int)*(const uint16_t *)b;
}

// Sample one axis N times, drop the extremes, average what's left - the
// XPT2046 is noisy and a lone bad read otherwise jumps the pointer.
static uint16_t read_axis(uint8_t cmd) {
  const int N = 7;
  uint16_t s[N];
  for (int i = 0; i < N; i++) s[i] = xpt_read(cmd);
  qsort(s, N, sizeof(uint16_t), cmp_u16);
  return (s[2] + s[3] + s[4]) / 3;
}

static bool pen_down() {
#if TOUCH_USE_IRQ
  return digitalRead(PIN_TOUCH_IRQ) == LOW; // PENIRQ is active-LOW
#else
  return true; // clone left IRQ floating - fall back to always sampling
#endif
}

bool touch_sample(TouchSample *out) {
  TouchSample t = {};

  digitalWrite(PIN_TOUCH_CS, LOW);
  bool down = pen_down();
  if (down) {
    t.raw_x = read_axis(CMD_X);
    t.raw_y = read_axis(CMD_Y);
  }
  digitalWrite(PIN_TOUCH_CS, HIGH);

  // Reject rail readings (both axes pegged = noise / no real contact).
  if (down && (t.raw_x < 8 || t.raw_x > 4088) && (t.raw_y < 8 || t.raw_y > 4088)) {
    down = false;
  }

  if (down) {
    touch_cal_apply(s_cal, t.raw_x, t.raw_y, &t.x, &t.y);
    t.pressed = true;
  }

  *out = t;
  return t.pressed;
}

bool touch_read_raw(int16_t *raw_x, int16_t *raw_y) {
  TouchSample t;
  bool pressed = touch_sample(&t); // populates raw_x/raw_y regardless of cal
  *raw_x = t.raw_x;
  *raw_y = t.raw_y;
  return pressed;
}

const TouchCal *touch_get_cal() { return &s_cal; }

void touch_set_cal(const TouchCal &c, bool persist) {
  s_cal = c;
  if (persist) touch_cal_save(c);
}

static void touch_read_cb(lv_indev_drv_t *drv, lv_indev_data_t *data) {
  (void)drv;
  TouchSample t;
  if (touch_sample(&t)) {
    s_last_x = t.x;
    s_last_y = t.y;
    data->state = LV_INDEV_STATE_PRESSED;
  } else {
    data->state = LV_INDEV_STATE_RELEASED;
  }
  // Report the last known point on release too - LVGL needs a stable
  // coordinate to resolve which widget the release happened over.
  data->point.x = s_last_x;
  data->point.y = s_last_y;
}

void touch_init() {
  pinMode(PIN_TOUCH_CLK, OUTPUT);
  pinMode(PIN_TOUCH_CS, OUTPUT);
  pinMode(PIN_TOUCH_DIN, OUTPUT);
  pinMode(PIN_TOUCH_DOUT, INPUT);
#if TOUCH_USE_IRQ
  pinMode(PIN_TOUCH_IRQ, INPUT);
#endif
  digitalWrite(PIN_TOUCH_CS, HIGH);
  digitalWrite(PIN_TOUCH_CLK, LOW);

  // One throwaway conversion to settle the ADC after power-up.
  digitalWrite(PIN_TOUCH_CS, LOW);
  xpt_read(CMD_X);
  digitalWrite(PIN_TOUCH_CS, HIGH);

  if (touch_cal_load(&s_cal)) {
    Serial.println("touch: loaded calibration from NVS");
  } else {
    s_cal = touch_cal_default();
    Serial.println("touch: no stored calibration - using config.h fallback");
  }

  static lv_indev_drv_t indev_drv;
  lv_indev_drv_init(&indev_drv);
  indev_drv.type = LV_INDEV_TYPE_POINTER;
  indev_drv.read_cb = touch_read_cb;
  s_indev = lv_indev_drv_register(&indev_drv);

  Serial.println("touch: XPT2046 bit-banged pointer indev registered");
}

lv_indev_t *touch_indev() { return s_indev; }
