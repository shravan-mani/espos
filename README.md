# espos

**A retro-launcher "PDA OS" for the ESP32 Cheap Yellow Display (CYD).**

espos turns a ~$15 ESP32-2432S028 touchscreen board into a little pocket computer: a
tile-based home screen in the spirit of retro handheld launchers (MinUI / Retro-Go /
GarlicOS), with a suite of apps inspired by the PocketMage PDA, all running on a
board with 4 MB flash and **no PSRAM**.

Built with PlatformIO, LVGL 8.3 and TFT_eSPI.

## Apps

| App | What it does |
|---|---|
| **Notes** | Lists every text file on the SD card (`.txt`, `.md`, `.csv`, …). Full-screen editor with cursor, rename, autosave, delete, and a `+` button for new notes. |
| **Books** | E-book reader for **EPUB** and (best-effort) **PDF**. Reflowing pages, tap or arrow-key page turns, text size, Standard / Rounded / Serif fonts, Black / White / Paper backgrounds, per-book reading position, lazy chapter loading with an on-card cache. |
| **Paint** | Full-screen canvas with a 16-colour picker, eraser, clear and rename; paintings are saved as `.pnt` files on the SD card. |
| **Files** | Full SD-card browser with folders, breadcrumbs, Name / Recent sort, and open-with by file type. |
| **Calculator** | Four-function calculator on an `lv_btnmatrix` keypad. |
| **Settings** | Theme editor (live palette with hue sliders), brightness (backlight PWM), speaker test, touchscreen calibration, SD refresh, storage usage, About (chip / heap / build info), restart. |
| **Media** | *Planned* — file associations for audio / video / images are already in place. |

Everything is navigable **both by touch and by keyboard** (one shared LVGL focus-group
model), so an [M5Stack CardKB](https://docs.m5stack.com/en/unit/cardkb) on the I2C header
works as a drop-in keyboard. During development the Serial monitor works as a keyboard
too: `W/A/S/D` or arrow keys to move, `Enter` to select, `Q`/`Esc` to go back.

## Hardware

- **Board:** ESP32-2432S028 "CYD" — developed on the 2-USB (micro-USB + USB-C) variant
- **Chip:** ESP32-D0WD-V3, 240 MHz dual-core, 4 MB flash, no PSRAM
- **Display:** 2.8" 320×240 ILI9341 (driven as `ILI9341_2_DRIVER`, BGR, inversion on, rotation 3)
- **Touch:** XPT2046 resistive (bit-banged SPI)
- **Storage:** microSD (FAT32)
- **Optional:** M5Stack CardKB on the I2C header (SDA 27, SCL 22, address `0x5F`)

<details>
<summary>Pin map</summary>

| Function | Pins |
|---|---|
| TFT (HSPI) | MOSI 13, MISO 12, SCLK 14, CS 15, DC 2, BL 21 |
| Touch XPT2046 (software SPI) | CLK 25, CS 33, DIN 32, DOUT 39, IRQ 36 |
| SD card (VSPI) | MOSI 23, MISO 19, SCK 18, CS 5 |
| RGB LED (active-low) | R 4, G 16, B 17 |
| Light sensor (LDR) | 34 |
| Speaker | 26 |
| I2C (CardKB) | SDA 27, SCL 22 |

All pins live in [`include/config.h`](include/config.h); the TFT_eSPI setup is done entirely
through `build_flags` in [`platformio.ini`](platformio.ini) — no editing of `User_Setup.h`.
</details>

> Other CYD variants (e.g. the single-USB `2432S028R`, or ST7789 panels) may need different
> display driver / color-order / inversion flags in `platformio.ini`.

## Flash from your browser

The quickest way to try espos: open **[shravan-mani.github.io/espos](https://shravan-mani.github.io/espos/)** in Chrome or Edge on a desktop, plug in the CYD, and click **Flash espos**. No tools to install.

## Building and flashing

1. Install [VS Code](https://code.visualstudio.com/) and the [PlatformIO extension](https://platformio.org/install/ide?install=vscode) (or the `pio` CLI).
2. Clone this repo and open the folder.
3. Plug in the CYD and run:

```bash
pio run -e esp32dev -t upload      # build + flash
pio device monitor                 # serial log at 115200 baud
```

Dependencies (LVGL, TFT_eSPI) are fetched automatically. The firmware uses the
`huge_app.csv` partition scheme (single ~3 MB app partition, no OTA).

On first boot you'll be walked through **touchscreen calibration**; it's saved to NVS and
can be redone from *Settings ▸ Calibrate touchscreen*.

## SD card

Format a microSD card as FAT32 and copy the contents of [`sdcard/`](sdcard/) onto it for some
sample notes. Files can live anywhere on the card — each app filters by file type. The book
reader keeps its cache under `/.espos/`.

## Project layout

```
include/        config.h (pins, constants), lv_conf.h (LVGL tuned for no-PSRAM)
src/main.cpp    boot, LVGL loop, serial keypad bridge
src/hal/        display, touch + calibration, keypad, CardKB, SD, backlight, sound
src/ui/         theme, launcher, navigation/focus stack, header, modal, shared file list
src/apps/       notes, books/reader, paint, files, calculator, settings, theme editor
src/format/     zip, inflate, epub, pdf, html→text
src/reader/     book cache, pagination/reflow, reader settings
src/fonts/      pre-generated LVGL reader fonts
lib/miniz/      vendored inflate (MIT)
tools/          CardKB I2C scanner, font generation notes
sdcard/         sample files to copy onto the SD card
```

## Docs and status

- [CLAUDE.md](CLAUDE.md) — the full design and architecture notes (RAM budget, input model,
  staged build log). It doubles as context for Claude Code.
- [PLACEHOLDERS.md](PLACEHOLDERS.md) — known placeholders and the polish backlog.

Still to do: WiFi join and NTP time sync in Settings, the Media app, screen transitions,
and hardware verification of the later build stages.

## License

[MIT](LICENSE). Vendored and bundled third-party code and fonts keep their own licenses (see `lib/miniz/LICENSE` and `tools/fonts/ttf/*-OFL.txt`).
