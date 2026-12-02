// microSD mount + status. The card is on the VSPI default pins (SCK 18,
// MISO 19, MOSI 23, CS 5 - see config.h), a separate bus from both the TFT
// (HSPI) and the bit-banged touch, so there is no bus arbitration to do.
//
// Directory iteration is done directly against <SD.h> by the callers that
// need it (src/ui/filelist.cpp); this HAL just owns begin() + status.
#pragma once

#include <stdint.h>

bool sd_init();        // mount (with a few retries); false if no card.
bool sd_ok();          // last known mount state
uint64_t sd_card_bytes();
uint64_t sd_used_bytes();

// Tear the card down and mount it again (SD.end + SD.begin, a few attempts).
// Recovery path for when the card drops off the bus mid-operation (brownout /
// marginal card); the book reader calls this before retrying a failed prepare
// step. Returns the new mount state.
bool sd_remount();

// Mark the card as "under load" for the next `ms` milliseconds. Long SD
// sequences (book extraction, a notes save, the file-list walk) call this so
// the periodic health probe below never adds bus traffic while the card is
// already busy. Self-expiring: a missed call just delays the next probe.
void sd_busy_touch(uint32_t ms = 800);

// One liveness probe + auto-recover, meant to be called from a slow LVGL timer
// (see SD_HEALTH_MS). Cheap when healthy. On two consecutive failed probes it
// flips sd_ok() false and remounts; while the card is down it retries a mount
// so a re-inserted card comes back on its own. No-ops while sd_busy(). Returns
// true if the mount state changed this call (refresh the status-bar SD icon).
bool sd_health_check();

// One-shot boot diagnostic: prints the card root + one level of sub-dirs to
// Serial (name / size / [dir]) plus a total file count. Lets you see exactly
// what the firmware sees on the card when a file "doesn't show up".
void sd_debug_dump();
