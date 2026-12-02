# espos

A touch-and-keyboard PDA shell for the ESP32-2432S028 "Cheap Yellow Display": a tile launcher with notes, an EPUB/PDF reader, paint, a file browser, a calculator and settings, all in LVGL 8.3 on a classic ESP32 with 4 MB flash and **no PSRAM**.

**[Flash from the browser →](https://shravan-mani.github.io/espos/)** (Web Serial; Chrome or Edge on desktop)

## Apps

| | |
|---|---|
| **Launcher** | Paginated 3×2 tile grid; 2D key navigation, swipe and edge-wrap page turns |
| **Notes** | SD-backed text editor; atomic `.tmp` + rename saves, debounced autosave |
| **Books** | EPUB 2/3 and text-layer PDF; reflowed pagination, three typefaces, per-book reading position |
| **Paint** | 16-colour canvas, `.pnt` documents on SD |
| **Files** | SD browser with breadcrumbs, name/mtime sort, open-with by extension |
| **Calculator** | Four-function, fully keypad-operable |
| **Settings** | Live palette editor, backlight PWM, touch calibration, storage usage, system info |

## Design notes

- **Memory.** No PSRAM, so LVGL gets a 48 KB pool and a partial 320×32 draw buffer, unused widgets are compiled out, and there is no TLS anywhere. Nothing app-specific allocates at boot; the largest transient is the reader's ~43 KB inflate workspace, allocated per call and freed.
- **One input model.** Every screen is an `lv_group_t` on a navigation stack, driven at the same time by the XPT2046 pointer and a keypad indev (M5Stack CardKB over I²C, or the serial console during development). LVGL groups are linear, so 2D grid navigation is mapped explicitly.
- **Bus allocation.** The panel holds HSPI and the SD card holds VSPI, so touch is bit-banged on its own pins instead of sharing a bus.
- **SD robustness.** CYD SD slots drop off the bus under sustained load. espos clocks SD at 1 MHz, inflates from RAM copies rather than seek-heavy streaming, and runs a periodic health check that remounts on failure.
- **Lazy EPUB pipeline.** ZIP central-directory walk → vendored miniz `tinfl` → streaming XHTML-to-text → pagination, one chapter at a time on demand with idle prefetch of the next. Extracted text and page indices are cached on the card per render setting, so reopening a book is instant. (The ESP32 ROM inflate was tried first; its streaming path is unreliable on the classic ESP32.)
- **Virtualized lists.** File lists recycle a pool of ~7 row widgets over packed metadata, so a 600-entry directory costs the same LVGL objects as a 6-entry one.

## Hardware

| | |
|---|---|
| MCU | ESP32-D0WD-V3, 240 MHz dual-core, 4 MB flash, no PSRAM |
| Display | 2.8" ILI9341, 320×240, HSPI @ 40 MHz |
| Touch | XPT2046, software SPI |
| Storage | microSD, VSPI @ 1 MHz, FAT32 |
| Input (optional) | M5Stack CardKB on the I²C header (SDA 27, SCL 22, `0x5F`) |

Developed on the 2-USB board revision. Pins live in [`include/config.h`](include/config.h). Panels that ship with an ST7789 need different driver and colour-order flags in [`platformio.ini`](platformio.ini).

## Build

```bash
pio run -t upload && pio device monitor
```

TFT_eSPI is configured entirely through `build_flags`, so there's no `User_Setup.h` to edit. Single 3 MB app partition (`huge_app.csv`), no OTA. Touch calibration runs on first boot and is stored in NVS. Sample card contents are in [`sdcard/`](sdcard/).

```
include/      pin map, LVGL config
src/hal/      display, touch, keypad/CardKB, SD, backlight, sound
src/ui/       theme, launcher, nav stack, shared virtualized file list
src/apps/     notes, reader, paint, files, calculator, settings
src/format/   zip, inflate, epub, pdf, html→text
src/reader/   book cache, reflow, reader settings
```

## Status

Open work is tracked in [PLACEHOLDERS.md](PLACEHOLDERS.md): Wi-Fi join and NTP sync, a media app, and screen transitions. The full design log, covering the RAM budget, input model and staged bring-up, is in [CLAUDE.md](CLAUDE.md).

## License

[MIT](LICENSE). Vendored miniz (MIT) and the Quicksand and Bitter fonts (SIL OFL 1.1) keep their own licenses, included alongside them.
