# Reader fonts

The reader's **Font** menu — Standard / Rounded / Serif — is fully built:

| Face     | Font                         | Files                                   |
|----------|------------------------------|-----------------------------------------|
| Standard | Montserrat (bundled in LVGL) | `lv_font_montserrat_{14,16,20,24}`      |
| Rounded  | Quicksand Medium (SIL OFL)   | `src/fonts/reader_rounded_{14,16,20,24}.c` |
| Serif    | Bitter Medium (SIL OFL)      | `src/fonts/reader_serif_{14,16,20,24}.c`   |

The generated `.c` files are committed and compiled unconditionally
(`src/reader/reader_settings.cpp` `extern "C"`-declares the symbols). No build
flag, no setup. `platformio.ini` only needed `-D LV_LVGL_H_INCLUDE_SIMPLE=1` so
`lv_font_conv`'s output picks the plain `"lvgl.h"` include.

Cost: ~217 KB flash for all 8 faces (4bpp, no compression, no kerning). Flash is
not the tight budget here.

Glyph range: `0x20-0x7F, 0xA0-0x17F` (ASCII + Latin-1 + Latin Extended-A) plus
the typographic punctuation `src/format/html_text.cpp` emits (en/em dash, curly
quotes, bullet, ellipsis, dagger, guillemets, €, ™, primes). Non-Latin scripts
(e.g. Cyrillic in an untranslated Russian text) fall back to LVGL's placeholder
box — accepted limitation.

## Regenerating (only if you want different fonts / range / sizes)

`tools/fonts/ttf/` holds the static Medium instances + their OFL licences.
`Quicksand-Medium.ttf` / `Bitter-Medium.ttf` were `fontTools.varLib.instancer`'d
from the Google Fonts variable originals at `wght=500`.

```sh
# one-time: get the converter (Node)
mkdir -p tools/fonts/_tool && cd tools/fonts/_tool
npm init -y && npm install lv_font_conv@1.5.3
cd ../../..

RANGE='0x20-0x7F,0xA0-0x17F,0x2013-0x2014,0x2018-0x201F,0x2020-0x2022,0x2026,0x2032-0x2033,0x2039-0x203A,0x20AC,0x2122'
for sz in 14 16 20 24; do
  node tools/fonts/_tool/node_modules/lv_font_conv/lv_font_conv.js \
    --font tools/fonts/ttf/Quicksand-Medium.ttf --size $sz --bpp 4 --format lvgl \
    --no-compress --no-kerning -r "$RANGE" -o src/fonts/reader_rounded_$sz.c
  node tools/fonts/_tool/node_modules/lv_font_conv/lv_font_conv.js \
    --font tools/fonts/ttf/Bitter-Medium.ttf --size $sz --bpp 4 --format lvgl \
    --no-compress --no-kerning -r "$RANGE" -o src/fonts/reader_serif_$sz.c
done
rm -rf tools/fonts/_tool
```

To swap in different families: drop a static TTF/OTF in `tools/fonts/ttf/`, point
the `--font` args at it, keep the symbol names (`reader_rounded_*` /
`reader_serif_*`) so `reader_settings.cpp` still finds them.
