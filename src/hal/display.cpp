#include "display.h"
#include <lvgl.h>
#include <Arduino.h>
#include "config.h"

TFT_eSPI tft = TFT_eSPI();

static lv_disp_draw_buf_t draw_buf;

// Two partial draw buffers, SCREEN_W x 14 lines each (~8.75KB static RAM
// apiece, ~17.5KB together). Two buffers let LVGL render the next chunk into
// one while the previous chunk is still being DMA'd out of the other, so
// disp_flush_cb can return without waiting on the transfer. The rendered
// image is pixel-identical for any buffer height - a shorter buffer only
// means more setAddrWindow+DMA flush calls per full-screen redraw (~23 vs
// ~12 at 20 lines), a few us each on the 40MHz bus, imperceptible on the
// text/tile screens this UI is made of. No PSRAM and a tight heap budget
// still rule out a full-frame double buffer (2x150KB) - see the plan's RAM
// budget section.
static const uint32_t kDrawBufLines = 14;
static lv_color_t buf1[SCREEN_W * kDrawBufLines];
static lv_color_t buf2[SCREEN_W * kDrawBufLines];

static void lvgl_log_print(const char *buf) {
  Serial.print(buf);
}

// LVGL flush: stream the rendered chunk to the panel over SPI-DMA and return
// without blocking on completion. The TFT_eSPI write transaction is opened
// once at the end of display_init() and deliberately left open - on this
// board the TFT SPI bus is LVGL's alone (touch is bit-banged, SD is on VSPI,
// see config.h), so there is nobody to yield it back to. pushPixelsDMA() does
// no per-pixel byte-swap, which is why LV_COLOR_16_SWAP is 1 in lv_conf.h:
// LVGL hands over RGB565 already in panel byte order.
static void disp_flush_cb(lv_disp_drv_t *disp, const lv_area_t *area, lv_color_t *color_p) {
  uint32_t w = (area->x2 - area->x1 + 1);
  uint32_t h = (area->y2 - area->y1 + 1);

  tft.dmaWait(); // let the previous flush's transfer finish before moving the address window
  tft.setAddrWindow(area->x1, area->y1, w, h);
  tft.pushPixelsDMA((uint16_t *)color_p, w * h);

  lv_disp_flush_ready(disp);
}

void display_init() {
  pinMode(PIN_TFT_BL, OUTPUT);
  digitalWrite(PIN_TFT_BL, HIGH);

  tft.init();
  tft.setRotation(SCREEN_ROTATION);
  tft.initDMA();               // SPI-DMA engine for the disp_flush_cb path
  tft.fillScreen(TFT_BLACK);

  lv_init();
  lv_log_register_print_cb(lvgl_log_print);

  lv_disp_draw_buf_init(&draw_buf, buf1, buf2, SCREEN_W * kDrawBufLines);

  static lv_disp_drv_t disp_drv;
  lv_disp_drv_init(&disp_drv);
  disp_drv.hor_res = SCREEN_W;
  disp_drv.ver_res = SCREEN_H;
  disp_drv.flush_cb = disp_flush_cb;
  disp_drv.draw_buf = &draw_buf;
  // TFT_eSPI already rotated the panel via setRotation() above - LVGL must
  // not also try to rotate in software.
  disp_drv.sw_rotate = 0;
  lv_disp_drv_register(&disp_drv);

  // Open the TFT write transaction once and never close it: every
  // pushPixelsDMA() in disp_flush_cb streams inside it. Safe here only
  // because nothing else touches this SPI bus (see config.h pin map).
  tft.startWrite();
}
