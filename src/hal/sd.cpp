#include "hal/sd.h"
#include "config.h"
#include <Arduino.h>
#include <SD.h>
#include <SPI.h>
#include <string.h>

static bool s_ok = false;

// A warm ESP32 reset (flash, reset button, esp_restart) never drops the card's
// VCC - it stays soldered to the 3V3 rail with no load switch - so a card left
// mid-transaction (or with CS still asserted) by the previous firmware boots up
// wedged and ignores CMD0 ("GO_IDLE_STATE failed" / "f_mount failed: (3)"). The
// escape is the SD spec's power-up handshake: >=74 SCK cycles with CS + MOSI
// held high, which forces the card back to native/idle so the next CMD0 lands.
// mount_once() sends those before every SD.begin(); mount_retry() adds a growing
// gap between attempts so a slow card also gets time to settle.
static const int kMountTries = 6;
static const uint32_t kMountGapMs = 120;

static void sd_wake_pulses() {
  pinMode(PIN_SD_CS, OUTPUT);
  pinMode(PIN_SD_MOSI, OUTPUT);
  pinMode(PIN_SD_SCK, OUTPUT);
  digitalWrite(PIN_SD_CS, HIGH);   // deselected...
  digitalWrite(PIN_SD_MOSI, HIGH); // ...with DI high, per the spec
  for (int i = 0; i < 160; i++) {  // 160 clocks, comfortably over the 74 min
    digitalWrite(PIN_SD_SCK, HIGH);
    delayMicroseconds(3);
    digitalWrite(PIN_SD_SCK, LOW);
    delayMicroseconds(3);
  }
  digitalWrite(PIN_SD_CS, HIGH);
  delay(2);
}

// The global `SPI` is VSPI on the ESP32 and its default pins already match the
// card's, but some CYD clones only mount reliably if the bus is brought up
// explicitly first. Separate controller from the TFT (HSPI) and the bit-banged
// touch, so no arbitration. SD_SPI_HZ / tuning notes live in config.h.
static bool mount_once() {
  sd_wake_pulses(); // ~1 ms; unwedges a card the previous firmware left mid-op
  SPI.begin(PIN_SD_SCK, PIN_SD_MISO, PIN_SD_MOSI, PIN_SD_CS);
  return SD.begin(PIN_SD_CS, SPI, SD_SPI_HZ);
}

static bool mount_retry(const char *who) {
  for (int i = 1; i <= kMountTries; i++) {
    if (mount_once()) {
      if (i > 1) Serial.printf("sd: %s mounted on attempt %d/%d\n", who, i, kMountTries);
      return true;
    }
    SD.end();
    delay(kMountGapMs * i); // 120, 240, 360... ms - give a slow/wedged card room
  }
  Serial.printf("sd: %s failed after %d attempts\n", who, kMountTries);
  return false;
}

bool sd_init() {
  s_ok = mount_retry("init");
  if (s_ok) {
    Serial.printf("sd: mounted, cardType=%d, size=%lluMB, used=%lluMB\n",
                  (int)SD.cardType(), SD.cardSize() / (1024ULL * 1024ULL),
                  SD.usedBytes() / (1024ULL * 1024ULL));
  } else {
    Serial.println("sd: no card / mount failed");
  }
  return s_ok;
}

bool sd_remount() {
  SD.end();
  delay(20);
  s_ok = mount_retry("remount");
  Serial.printf("sd: remount %s\n", s_ok ? "ok" : "FAILED");
  return s_ok;
}

// --- busy window + health check -------------------------------------

static uint32_t s_busy_until = 0;
static uint8_t s_bad_probes = 0;

void sd_busy_touch(uint32_t ms) {
  uint32_t u = millis() + ms;
  if ((int32_t)(u - s_busy_until) > 0) s_busy_until = u;
}
static bool sd_busy() { return (int32_t)(s_busy_until - millis()) > 0; }

// A real read hits the card - SD.cardType()/cardSize() only return values
// cached at begin() and won't notice a wedged card. Opening root + one dir
// entry forces FATFS to actually read a sector.
static bool sd_probe() {
  File root = SD.open("/");
  if (!root) return false;
  bool is_dir = root.isDirectory();
  if (is_dir) {
    File first = root.openNextFile();
    if (first) first.close();
  }
  root.close();
  return is_dir;
}

bool sd_health_check() {
  if (sd_busy()) return false;
  bool before = s_ok;

  if (s_ok) {
    if (sd_probe()) {
      s_bad_probes = 0;
    } else if (++s_bad_probes >= 2) {
      Serial.println("sd: health probe failed twice - card dropped, remounting");
      s_bad_probes = 0;
      s_ok = false;
      sd_remount(); // sets s_ok; logs its own result
    }
  } else if (mount_once()) {
    s_ok = true;
    s_bad_probes = 0;
    Serial.println("sd: card back - remounted by health check");
  }

  return s_ok != before;
}

bool sd_ok() { return s_ok; }
uint64_t sd_card_bytes() { return s_ok ? SD.cardSize() : 0; }
uint64_t sd_used_bytes() { return s_ok ? SD.usedBytes() : 0; }

static void list_dir(const char *path, int depth, int &files) {
  File d = SD.open(path);
  if (!d || !d.isDirectory()) {
    if (d) d.close();
    return;
  }
  for (File f = d.openNextFile(); f; f = d.openNextFile()) {
    const char *bn = strrchr(f.name(), '/');
    bn = bn ? bn + 1 : f.name();
    bool dir = f.isDirectory();
    Serial.printf("  %*s%s%s%s\n", depth * 2, "", bn, dir ? "/" : "",
                  dir ? "" : "");
    if (!dir) {
      files++;
    } else if (depth < 1 && bn[0] != '.') {
      char child[160];
      snprintf(child, sizeof(child), "%s%s%s", path,
               strcmp(path, "/") == 0 ? "" : "/", bn);
      list_dir(child, depth + 1, files);
    }
    f.close();
  }
  d.close();
}

void sd_debug_dump() {
  if (!s_ok) {
    Serial.println("sd_debug_dump: no card");
    return;
  }
  Serial.printf("sd_debug_dump: total=%lluMB used=%lluMB - card contents:\n",
                SD.totalBytes() / (1024ULL * 1024ULL),
                SD.usedBytes() / (1024ULL * 1024ULL));
  int files = 0;
  list_dir("/", 0, files);
  Serial.printf("sd_debug_dump: %d files visible (root + 1 level)\n", files);
}
