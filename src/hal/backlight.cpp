#include "hal/backlight.h"
#include "config.h"
#include <Arduino.h>
#include <Preferences.h>

namespace {

// Channel 7 is well clear of anything else on this board - the TFT bus is
// SPI-DMA, touch is bit-banged, SD is VSPI, none of them use LEDC.
const uint8_t kChannel = 7;
const uint32_t kFreqHz = 5000;   // above audible / visible flicker
const uint8_t kResBits = 8;      // 0..255 duty
const uint8_t kDefaultPct = 80;

uint8_t s_pct = kDefaultPct;

uint8_t clamp_pct(int p) {
  if (p < BACKLIGHT_MIN_PCT) return BACKLIGHT_MIN_PCT;
  if (p > 100) return 100;
  return (uint8_t)p;
}

void apply(uint8_t pct) {
  uint32_t duty = (uint32_t)pct * ((1u << kResBits) - 1) / 100u;
  ledcWrite(kChannel, duty);
}

} // namespace

void backlight_init() {
  Preferences p;
  if (p.begin(NVS_NAMESPACE, true)) {
    s_pct = clamp_pct(p.getUChar(NVS_KEY_BRIGHT, kDefaultPct));
    p.end();
  }
  ledcSetup(kChannel, kFreqHz, kResBits);
  ledcAttachPin(PIN_TFT_BL, kChannel);
  apply(s_pct);
  Serial.printf("backlight: %u%%\n", s_pct);
}

void backlight_set_percent(uint8_t pct) {
  s_pct = clamp_pct(pct);
  apply(s_pct);
}

uint8_t backlight_percent() { return s_pct; }

void backlight_save() {
  Preferences p;
  if (p.begin(NVS_NAMESPACE, false)) {
    p.putUChar(NVS_KEY_BRIGHT, s_pct);
    p.end();
  }
}
