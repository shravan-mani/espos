// Pin map and calibration constants for the ESP32-2432S028 (CYD) clone.
//
// Sourced from the board's own diagnostic-sketch results plus the standard
// published CYD pinout. The clone was confirmed to match the standard pinout
// during stage 1/2 bring-up - if a later stage misbehaves (wrong axis, dead
// pin, etc.), re-check the physical board/silkscreen before assuming the code
// is wrong.
#pragma once

// --- TFT display (ILI9341, on ESP32 HSPI-default pins) ---
// Actual driver/color/rotation config lives in platformio.ini build_flags
// (TFT_eSPI is configured that way, not via User_Setup.h).
#define PIN_TFT_MOSI 13
#define PIN_TFT_MISO 12
#define PIN_TFT_SCLK 14
#define PIN_TFT_CS   15
#define PIN_TFT_DC   2
#define PIN_TFT_RST  -1 // no reset pin wired
#define PIN_TFT_BL   21 // backlight, PWM-capable

// --- Touch controller (XPT2046, bit-banged - distinct pins from both hardware
// SPI buses, see plan notes: cannot be a 3rd concurrent hardware SPI bus) ---
#define PIN_TOUCH_CLK  25
#define PIN_TOUCH_CS   33
#define PIN_TOUCH_DIN  32 // MOSI into touch controller
#define PIN_TOUCH_DOUT 39 // MISO from touch controller
#define PIN_TOUCH_IRQ  36

// Touch calibration FALLBACK only. Once the user runs the on-screen
// calibration flow (src/ui/touch_calibrate.cpp) a 6-coefficient affine fit is
// stored in NVS and takes over; these constants just seed touch_cal_default()
// for the first boot / after touch_cal_clear(). X/Y min/max are from the
// board's diagnostic sketch; SWAP was reported 0 there but on-hardware drag
// testing of this driver showed the plates transposed, so the fallback uses 1.
#define TOUCH_CAL_SWAP 1
#define TOUCH_CAL_X_MIN 273
#define TOUCH_CAL_X_MAX 3527
#define TOUCH_CAL_Y_MIN 382
#define TOUCH_CAL_Y_MAX 3721
#define TOUCH_CAL_ROT 1

// Post-map axis mirroring. The map() from the calibration min/max above fixes
// scale/offset; whether either axis also needs flipping for this orientation
// is what stage 4's on-screen drag test confirms on hardware. Start 0/0 and
// flip whichever axis tracks backwards.
#define TOUCH_INVERT_X 0
#define TOUCH_INVERT_Y 0

// PENIRQ (active-LOW) is used as the fast "is anything touching" gate. GPIO36
// is input-only with no internal pull-up; if this clone leaves IRQ floating
// (pointer stuck pressed), set this to 0 to sample unconditionally instead.
#define TOUCH_USE_IRQ 1

// Bit-bang SPI half-clock delay, microseconds. The XPT2046 tops out near
// 2MHz; ~2us/half-period (~250kHz) is conservative and reliable for polling.
#define TOUCH_CLK_DELAY_US 2

// --- MicroSD card (VSPI default pins, separate bus from touch) ---
#define PIN_SD_MOSI 23
#define PIN_SD_MISO 19
#define PIN_SD_SCK  18
#define PIN_SD_CS   5

// SPI clock for the card. Dropped from the arduino-esp32 4 MHz default to 1 MHz:
// this firmware only ever streams notes and book text off the card, so the
// throughput is invisible, and a slower clock is dramatically more tolerant of
// marginal wiring / a sagging 3V3 rail / a no-name card. If this CYD clone still
// throws "sdCommand(): no token received" / "sdSelectCard(): Select Failed"
// under sustained I/O, the card has dropped off the bus - almost always a
// marginal microSD card or weak USB power. Remedies in order: (1) a better
// microSD card, (2) 10k pull-ups on SD MISO/MOSI/CS to 3V3 + bulk capacitance
// (100-470uF) at the socket, (3) a better cable/port, (4) try SD_SPI_HZ back at
// 4000000 or 20000000 - a few card+board combos are actually steadier higher.
// sd_init() retries the mount, a periodic health check (SD_HEALTH_MS) re-probes
// and auto-remounts, and the book reader remounts + retries on a dropout, so a
// one-off glitch no longer needs a power cycle.
#define SD_SPI_HZ 1000000

// How often the background SD health check re-probes the card (ms). On a
// confirmed drop it flips the status icon and remounts; while a card is absent
// it retries the mount so a re-inserted card comes back without a reboot.
#define SD_HEALTH_MS 3000

// --- RGB status LED (discrete, active-LOW, NOT addressable/WS2812) ---
#define PIN_LED_R 4
#define PIN_LED_G 16
#define PIN_LED_B 17
#define LED_ACTIVE_LOW true

// --- Light sensor (LDR, analog-only pin) ---
#define PIN_LDR 34

// --- Speaker ---
#define PIN_SPEAKER 26

// --- I2C header (reserved for future M5Stack CardKB keyboard) ---
#define PIN_I2C_SDA 27
#define PIN_I2C_SCL 22
#define CARDKB_I2C_ADDR 0x5F

// --- Display geometry ---
#define SCREEN_W 320
#define SCREEN_H 240
// Diagnostic tool reported rotation 3, but on-hardware stage-2 bring-up
// showed that upside down (180 deg off) - rotation 1 is what's actually
// correct on this physical unit. RGB order/inversion from the diagnostic
// report were both confirmed correct at the same time, so only rotation
// needed correcting.
#define SCREEN_ROTATION 1

// --- NVS (Preferences) ---
// One namespace for all small persisted settings (touch cal, WiFi creds,
// brightness, ...). NVS keys are limited to 15 chars.
#define NVS_NAMESPACE      "espos"
#define NVS_KEY_TOUCHCAL   "touchcal"
#define NVS_KEY_NOTESSORT  "notessort"
#define NVS_KEY_FILESSORT  "filessort"
#define NVS_KEY_BOOKSSORT  "bookssort"
#define NVS_KEY_PAINTSORT  "paintsort"
#define NVS_KEY_THEME      "theme"     // editable palette: bg / primary / secondary
#define NVS_KEY_BRIGHT     "bright"    // backlight level, 5..100 percent (uint8)
// Reader (epub/pdf) view settings - see src/reader/reader_settings.cpp.
#define NVS_KEY_RDR_SIZE   "rdrsize"  // text size step 0..3
#define NVS_KEY_RDR_FACE   "rdrface"  // font face 0=Standard 1=Rounded 2=Serif
#define NVS_KEY_RDR_BG     "rdrbg"    // page colour 0=Black 1=White 2=Paper

// --- Reader cache (on the SD card, hidden dotdir so the file manager skips it) ---
// Two tiers under <root>/<book-id>/, both filled LAZILY - one chapter at a time,
// only when the reader navigates into that chapter (see src/apps/reader.cpp):
//   text/NNN.txt      extracted plain text, one file per chapter (font-independent)
//   idx/<skey>/NNN.u32 page-start byte offsets for one render setting
//   meta.bin (format + chapter count + src size + title)   pos.bin (char offset)
// Chapter index == spine-item / PDF-page index. A font/size change starts a new
// <skey> dir and prunes the old ones; there is no whole-book page-count file.
#define BOOK_CACHE_ROOT    "/.espos/books"
#define BOOK_CACHE_KEEP    4  // most-recently-opened book dirs to retain

// --- Paint app ---
// .pnt = native format: magic "ESPP", 60-byte header (u16 ver=2 / w / h, u8
// bpp=4 / ncol=16, 16*RGB palette), then raw 4-bit palette-index rows (160
// bytes/row). Paintings live anywhere on the card like notes; the PAINT list
// walks the whole card for them. See src/apps/paint.cpp.
