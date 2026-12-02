// Minimal I2C bus scanner - verifies the CYD can see the M5Stack CardKB at
// 0x5F on the CN1 header. Flash this INSTEAD of the normal firmware:
//
//     pio run -e cardkb_scan -t upload -t monitor
//
// Wiring (CN1 on the ESP32-2432S028): CardKB SDA->GPIO27, SCL->GPIO22,
// GND->GND, VCC->3V3 (try a 5V pin if 3V3 gives nothing - CardKB is a 5V part).
// CardKB has its own pull-ups, so no external resistors are needed.
//
// Expected output:
//     found 0x5F  <-- M5Stack CardKB
//     OK: CardKB is responding at 0x5F

#include <Arduino.h>
#include <Wire.h>

static const int     PIN_SDA      = 27;   // CN1, matches include/config.h
static const int     PIN_SCL      = 22;
static const uint8_t CARDKB_ADDR  = 0x5F;

void setup() {
  Serial.begin(115200);
  delay(400);
  Serial.println();
  Serial.printf("I2C scanner - SDA=%d SCL=%d, looking for CardKB @ 0x%02X\n",
                PIN_SDA, PIN_SCL, CARDKB_ADDR);
  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(100000);
}

void loop() {
  int  found  = 0;
  bool cardkb = false;

  for (uint8_t addr = 1; addr < 127; addr++) {
    Wire.beginTransmission(addr);
    uint8_t err = Wire.endTransmission();
    if (err == 0) {
      Serial.printf("  found 0x%02X%s\n", addr,
                    addr == CARDKB_ADDR ? "  <-- M5Stack CardKB" : "");
      found++;
      if (addr == CARDKB_ADDR) cardkb = true;
    } else if (err == 4) {
      Serial.printf("  bus error at 0x%02X\n", addr);
    }
  }

  if (!found)
    Serial.println("  no devices - check 3V3/GND/SDA/SCL wiring and that CN1 = GPIO27/22");
  else if (cardkb)
    Serial.println("  OK: CardKB is responding at 0x5F");
  else
    Serial.println("  device(s) seen but NOT 0x5F - wrong address or wrong device");

  Serial.println("---");
  delay(2000);
}
