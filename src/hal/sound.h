// Piezo / speaker on PIN_SPEAKER (GPIO26), driven by an LEDC channel as a
// square-wave tone generator. Playback is non-blocking: a short lv_timer walks
// the note list, so calling this from an LVGL event callback is fine.
#pragma once

#include <stdint.h>

void sound_init();                     // LEDC setup (optional - sound_jingle self-inits)
void sound_jingle();                   // the little "boop-beep-bloop" test tune
void sound_tone(uint32_t hz, uint32_t ms); // one beep
