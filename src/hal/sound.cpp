#include "hal/sound.h"
#include "config.h"
#include <Arduino.h>
#include <lvgl.h>

namespace {

const uint8_t kCh = 4;      // its own LEDC timer group, clear of backlight's ch7
const uint8_t kResBits = 10;
bool s_ready = false;

struct Note {
  uint16_t hz; // 0 = rest
  uint16_t ms;
};

// C5 E5 G5 C6 - rest - G5 C6 : a rising arpeggio that resolves. ~1.1 s total.
const Note kJingle[] = {
    {523, 110}, {659, 110}, {784, 110}, {1047, 190},
    {0, 50},    {784, 110}, {1047, 320},
};

const Note *s_seq = nullptr;
int s_len = 0;
int s_pos = 0;
lv_timer_t *s_timer = nullptr;

void ensure_ready() {
  if (s_ready) return;
  ledcSetup(kCh, 2000, kResBits);
  ledcAttachPin(PIN_SPEAKER, kCh);
  ledcWrite(kCh, 0);
  s_ready = true;
}

void silence() {
  ledcWriteTone(kCh, 0);
  ledcWrite(kCh, 0);
}

void stop_seq() {
  silence();
  if (s_timer) {
    lv_timer_del(s_timer);
    s_timer = nullptr;
  }
  s_seq = nullptr;
}

void step_cb(lv_timer_t *t) {
  if (!s_seq || s_pos >= s_len) {
    stop_seq();
    return;
  }
  const Note &n = s_seq[s_pos++];
  if (n.hz) ledcWriteTone(kCh, n.hz);
  else ledcWriteTone(kCh, 0);
  lv_timer_set_period(t, n.ms ? n.ms : 1);
}

void play(const Note *seq, int len) {
  ensure_ready();
  stop_seq();
  s_seq = seq;
  s_len = len;
  s_pos = 0;
  s_timer = lv_timer_create(step_cb, 1, nullptr); // fires ~immediately, then re-periods
}

} // namespace

void sound_init() { ensure_ready(); }

void sound_jingle() {
  play(kJingle, (int)(sizeof(kJingle) / sizeof(kJingle[0])));
  Serial.println("sound: jingle");
}

void sound_tone(uint32_t hz, uint32_t ms) {
  static Note one[1];
  one[0] = {(uint16_t)hz, (uint16_t)ms};
  play(one, 1);
}
