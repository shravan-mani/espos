# espos — retro-launcher PDA firmware for ESP32 CYD (2432S028 clone)

## Context

The board (`c:\Apps\Projects\espos`) is a Cheap-Yellow-Display-style ESP32
clone. A diagnostic sketch already confirmed the display (ILI9341), touch (XPT2046), SD,
WiFi, RGB LED and light sensor all work, with exact config values (rotation, RGB order,
inversion, SPI clock, touch calibration constants) captured in project context.

**Progress:** steps 1–4 done and hardware-verified. Steps 5–6 built, not yet
hardware-verified:
- 5 (dual-input): `src/ui/nav` = per-screen `lv_group_t` stack with 2D grid key-nav;
  `src/hal/keypad` Serial stub. Launcher = 3×2 grid of 6 tiles, unified tap/ENTER activate.
  With **>6 apps** the launcher paginates into 3×2 pages and **cycles continuously**:
  arrow LEFT/RIGHT off the grid edge turns the page (wraps past the last page back to
  the first), UP/DOWN still wrap within the page; touch turns a page with a horizontal
  swipe (no on-screen page control). `show_page()` rebuilds the grid (`nav_reset_level`
  + re-add) on every turn, deferred via `lv_async_call`. The grid is a fixed-size 3×2
  block packing tiles START/START, so a short last page fills slots from the top-left
  exactly like the home page rather than floating centred.
- 6 (SD): `src/hal/sd` mounts VSPI at boot. Built the shared **"basic app" screen**
  `src/ui/filelist` (header + SD list + Name/Recent sort bar) - **Notes, File manager and
  Books** are all thin `FileListCfg`s over it now, reading the card for real. Notes rows
  strip the extension + show a type badge. Local `sdcard/` staging dir holds mock notes to
  copy onto a card. Media screen still to come.
- 11 (Calculator, out of order): `src/apps/calculator.cpp` built, not yet
  hardware-verified - `lv_btnmatrix` keypad + immediate-execution four-function
  evaluator over a right-aligned result label, full-screen off the `APP_CALC`
  tile. See the step-11 bullet in the staged build order.
- A **RAM-audit pass** then trimmed ~15KB static from the step 5–6 code (filelist row
  normalization, calibration cap + allocation changes — details in the RAM budget
  section). Calibration `malloc`s a ~250-byte state block on start (logs + aborts if that
  fails). The filelist row caps were later reworked entirely — see the **virtualized
  viewport** bullet under "Basic app format": widgets are a recycled pool of ~7, metadata
  is `malloc`'d packed, the walk caps at 600 rows / 40 dirs / 40000 entries.
- 10 (Notes editor, out of order): `src/apps/notes_editor.cpp` built - full-screen
  `lv_textarea`, arrow-driven block cursor, `NOTES / title` header with rename modal, save
  icon + debounced autosave, trash icon beside save → "are you sure" delete-confirm modal
  (`SD.remove` + editor teardown), streamed `.tmp`+rename SD writes, 8 KB read-only cap. Serial
  stub got a `keypad_set_text_mode()` for verbatim typing. The NOTES list header also has
  a `+` action (via `FileListCfg.new_ext`) that drops an empty `untitled.txt` on the card
  and opens it in the editor. Not yet hardware-verified.
- 8 (Settings, built - not hardware-verified): `src/apps/settings.cpp` is a static
  `kItems[] {icon,label,action}` table rendered as an `lv_list`, every row a keypad nav
  stop + touch target (not a `FileListCfg` - keeps the RAM-audited filelist SD-only).
  Rows: **Theme** → `theme_editor_open`; **Brightness** → `brightness_open`;
  **Speaker test** → `sound_jingle`; **Calibrate touchscreen** → `touch_calibrate_start`;
  **Refresh SD card** → `sd_remount` + `header_refresh_sd`; **Storage** → `storage_open`;
  **About** → `about_open`; **Restart** → a Cancel/Restart confirm modal (own `nav_push`
  level, no header so ESC inert, `ESP.restart()`). Brightness / About / Storage live in
  `src/apps/settings_screens.cpp` and share one root (mutually exclusive - each covers the
  menu): **Brightness** = one slider driving `src/hal/backlight` (LEDC PWM ch7 on
  `PIN_TFT_BL`, 5-100 %, `NVS_KEY_BRIGHT`, `backlight_init()` in `main.cpp` after
  `display_init`; `BACKLIGHT_MIN_PCT` floor), live on move + `backlight_save()` on leave,
  same slider/keypad trick as the theme editor. **About** = a read-only key/value spec
  sheet (chip / flash / heap / sketch size / SDK / LVGL / build date / MAC); the body is
  the sole nav stop and arrows scroll it (`LV_EVENT_KEY | LV_EVENT_PREPROCESS` handler,
  ESC still lifts to the header). **Storage** = SD used/total `lv_bar` + a **bounded
  one-pass card walk** (`count_walk`, BFS, one dir handle at a time, 40-dir / 12000-entry
  caps, malloc'd queue freed after; `partial` flag if capped) counting files per app via
  `app_for_file`. **Speaker test** = `src/hal/sound` (LEDC ch4 tone generator, non-blocking
  `lv_timer` note sequencer) playing a 7-note arpeggio; `sound_init()` in `main.cpp`.
  `src/apps/theme_editor.cpp` = the palette editor: three colours (Background /
  Primary=accent1 / Secondary=accent2), each a label + a **continuous hue slider**
  (`lv_slider` 0..359 → `lv_color_hsv_to_rgb(h,100,100)`) + a passive live swatch +
  **Black / White** snap buttons. Every control is a nav stop (footer Reset / Done too);
  the slider owns LEFT/RIGHT via a `LV_EVENT_KEY | LV_EVENT_PREPROCESS` handler that
  tunes hue on ±kHueStep and rewrites UP/DOWN→PREV/NEXT so nav walks stops without the
  slider's own ±1 nudge and without wandering into the header. Changes apply **live**
  (`theme_set_palette` on every move); back chevron / Done persist via `theme_save()`.
  New: `theme_load/theme_save/theme_default_palette` in `theme.cpp`, `NVS_KEY_THEME`,
  `theme_load()` called in `main.cpp` before `theme_init()`.
  Launcher SETTINGS tile → `settings_open()`. **WiFi join + NTP "Sync time" are the
  only step-8 rows still missing** - both deferred until the on-screen keyboard /
  text-entry path exists.
- 9 (Books reader, out of order): `src/apps/reader.cpp` + `src/reader/` + `src/format/`
  built, **not yet hardware-verified**. Opening a `.epub`/`.pdf` row (`books.cpp` /
  `files.cpp` `on_open` → `reader_open`) launches a full-screen reflowing page view:
  wrapping `lv_label`, tap left/right third or arrow keys to turn pages, centre third /
  header ≣ button / ENTER opens the **settings menu from the hand sketch** (Text size −/+,
  Background Black/White/Paper, Font Standard/Rounded/Serif — all persisted to NVS, live
  recolour, re-paginate the current chapter on size/font change). The menu is fully
  keypad-operable: every control is a nav stop with an accent focus-ring, arrows walk
  them, and it has an **X** in the title row plus the foot Close (see the Architecture
  input-model section for the disabled-widget arrow-key trap this fixed). Header centre cluster =
  a **"chapter / total"** indicator (1-based, e.g. `3/44`) + ≣ (`header_center_cluster()`);
  the BOOKS home list shows the same **"N/M"** per row, between the title and the
  right-aligned type badge (`books.cpp` `books_row_chapter` via the `FileListCfg.row_annotate`
  hook). Both call the shared `book_chapter_label()` (`book_cache.cpp`) — `(chapter+1)/chapters`
  from `meta.bin` chapters + `pos.bin` chapter, no SD I/O, no within-chapter granularity.
  Nothing in the reader allocates until a book is opened.
  Pipeline: `format/inflate` (vendored miniz `tinfl`, `lib/miniz/`, MIT - the ESP32-ROM
  copy was tried first but its streaming path is unreliable on the classic ESP32;
  `inflate_mem_read` lets callers inflate from a RAM copy so a chapter/stream extract is
  one big source read + sink-only writes, not dozens of read/write seek-pairs on the
  shared SPI bus - the main SD-dropout mitigation, alongside `SD_SPI_HZ` now 1 MHz) →
  `format/zip` (EOCD + CD walk, tolerates a ZIP comment; deflate entries ≤160 KB slurped
  to RAM first) → `format/html_text` (streaming
  tag-strip → render-ready UTF-8) → `format/epub` (container.xml + streamed OPF spine
  parse; tolerates `opf:`/`dc:` namespace prefixes and whitespace around `full-path=`) OR
  `format/pdf` (**best-effort**: brute-force `obj` scan, FlateDecode, Tj/TJ/'/" text ops,
  WinAnsi bytes, no ToUnicode CMap → subset fonts may garble; scanned PDFs → "no text").
  The epub/zip/inflate paths log every failure reason to Serial (`epub:` / `zip:` /
  `inflate:` prefixes) - that trail is the first thing to read if a book won't open.
  **Loading is lazy** (redesigned - the old whole-book prepare streamed every spine item
  then paginated every chapter behind a blocking overlay, which was minutes of sustained
  4 MHz SD I/O = the window a marginal CYD card drops off the bus in, and 50 back-to-back
  43 KB inflate mallocs fragmenting the heap). Now `extract_begin` only parses structure
  (container.xml → OPF → resolved spine); `reader.cpp`'s `chapter_ensure(ch)` extracts +
  paginates **one chapter at a time**, on demand, as navigation crosses into it, behind a
  brief "Loading..." overlay (fast path = both tiers already cached → instant, no
  overlay). A `kPrefetchMs` (400 ms) idle-dwell `lv_timer` pre-fetches chapter +1 so
  forward turns stay seamless. `ExtractJob` (open archive + spine list) is created
  **lazily on the first cache miss** and lives for the session, so a fully-read book
  re-opens with zero OPF re-parse. Two-tier SD cache under `/.espos/books/<id>/`:
  `text/NNN.txt` (extraction, font-independent) + `idx/<skey>/NNN.u32` (page offsets, per
  render-setting; a size/font change starts a new `<skey>` and `book_cache_prune_idx`
  drops the old ones) + `pos.bin` (reading position as a **char offset**, survives every
  re-paginate). **Chapter index == spine-item / PDF-page index** (no compaction of
  near-empty items - meta `kMetaVersion` bumped to 2, old caches re-extract); a fresh
  open with no saved position walks past leading cover / front-matter spine items that
  extracted to just `[image]` / whitespace (`chapter_is_frontmatter` +
  `s_seek_start`, cap `kMaxFrontSkip`) so the book opens on its first real text -
  they stay reachable by paging back.
  `reader/reflow` paginates with LVGL's own `_lv_txt_get_next_line` so the label renders
  in exactly the measured line count. A chapter load that fails on an SD error
  (`BX_ERR_SD`) doesn't abort the open - `ensure_sd_retry()` `sd_remount()`s +
  `extract_reopen()`s the archive and rewinds the mini state machine, up to 3 times, to
  ride out a marginal card / weak-supply dropout (the CYD's `sdCommand(): no token
  received` failure mode; SD clock is `SD_SPI_HZ` in `config.h`, now 1 MHz, and a
  background `sd_health_check()` also auto-remounts). Prefetch failures are silent - the
  real page turn retries in the foreground. LRU-`BOOK_CACHE_KEEP` (4) eviction when
  building a fresh cache. `src/reader/reader_settings` owns size/face/bg + the font table;
  all three faces are real and compiled in - Standard = bundled Montserrat, Rounded =
  Quicksand, Serif = Bitter (`src/fonts/reader_{rounded,serif}_{14,16,20,24}.c`, generated
  by `lv_font_conv`, ~217 KB flash; regen recipe in `tools/fonts/README.md`). **`nav.cpp`
  `s_stack` is at its ceiling on this path** (launcher→books list→reader→menu = 4); no
  room for a further nested level without bumping it.
- **Paint (out of original scope, user-requested)**: `src/apps/paint.cpp` built, **not
  hardware-verified**. Structured **exactly like Notes** — two screens in one file:
  - `paint_open()` (launcher **PAINT** tile — `LV_SYMBOL_IMAGE`, 7th tile so the
    launcher's paging shows a page 2; `APP_PAINT` in `apps.h`) = a `FileListCfg` over
    `src/ui/filelist` listing **every `.pnt` on the card** (flat walk, `strip_ext` +
    `PNT` badge), with the **`+`** action (`new_ext=".pnt"`) dropping an empty
    `untitled.pnt` and opening it. `NVS_KEY_PAINTSORT`.
  - `paint_editor_open(path)` (a row, the `+`, or the file manager via `.pnt` →
    `APP_PAINT`) = the canvas editor. **Full-bleed `lv_canvas`** = the whole screen
    below the header (`CW=320`, `CH=SCREEN_H-HEADER_H=204`), **`LV_IMG_CF_INDEXED_4BIT`**
    (the palette is only 16 colours, so 4 bpp is lossless and halves the buffer) over a
    single `malloc` (**~32 KB** = 64 B palette prefix + 160 B/row × 204). `alloc_buf()`
    logs free heap and **aborts the open** if it can't get it — the app's entire RAM
    cost, instrumented (re-check `ESP.getFreeHeap()` on Serial). 16-colour fixed palette,
    index 0 = "paper" (fresh/cleared canvas + Erase). Raw pixel access via `px_get/px_set`
    nibble helpers matching LVGL's 4-bit layout.
  - **Header** (`header_create("")` → no title): back chevron, a **centred brush icon**
    (`header_center_cluster` + `LV_SYMBOL_EDIT` — closest built-in glyph; opens the menu)
    and a **save icon** (`header_add_action`, called *before* `header_center_cluster` so
    it still targets the right-side icon cluster). All three are keypad nav stops; ESC
    lifts to them.
  - **Dual-operability drawing**: touch = press/drag paints interpolated `stamp_line`s,
    tap = dot / flood; keypad = an on-canvas cursor (`s_cursor`, shown while the canvas
    holds focus) — arrows move it (`canvas_key`; canvas is the sole content nav stop so
    nav's own key handler no-ops on arrows), ENTER (`canvas_clicked`, guarded to
    `LV_INDEV_TYPE_KEYPAD`) toggles pen-down or floods for Fill. One `stamp` /
    `stamp_line` / `flood` core. Repaints are **dirty-rect only** (`mark()` +
    `flush_dirty()` → `lv_obj_invalidate_area`). `flood` = bounded scanline fill
    (seed stack `CH*4`, partial-not-crash if it caps).
  - **Brush menu** (overlay, mirrors the reader menu — focus-ring nav stops, X + foot
    **Close** + tap-outside, its own `nav_push`): **Size** = an `lv_slider` 1–40 px
    (`LV_EVENT_KEY|LV_EVENT_PREPROCESS` handler owns LEFT/RIGHT ±2 + swallows, rewrites
    UP/DOWN→PREV/NEXT — same trick as the theme editor) + a live "N px" label; **Type**
    Draw / Fill / Erase; **Colour** 16-swatch picker (selected = accent1 3px border);
    **Clear canvas**; **Rename** (collapses the menu → the rename modal at the *same* nav
    depth via one async — the stack has no room for menu + modal both pushed).
  - **Save** = the save icon writes in place to `s_path` (streamed `.tmp` + `SD.rename`,
    flashes the icon); autosave on close if dirty; `filelist_refresh()` on close.
    **Rename modal** = the shared `src/ui/modal.cpp` (`keypad_set_text_mode(true)`,
    Cancel/Save, tap-outside, LEFT/RIGHT kept as text-cursor moves) → `SD.rename` keeping
    the `.pnt` ext + dir.
  - **`.pnt`** = native format: `"ESPP"` magic + 60-byte header (`u16` ver=**2** / w / h,
    `u8` bpp=**4** / ncol=16, 16×RGB palette) + raw 4-bit index rows. An empty file (fresh
    `+`) opens blank; a size-mismatch / bad magic opens blank with a Serial reason.
  - Nav depth: launcher→PAINT list→editor→(menu **xor** rename modal) = **4**, at the
    stack ceiling like the reader/notes paths — no room for a further nested level.
    Needed `LV_USE_CANVAS 1` in `lv_conf.h` (was 0).
- **File manager is now flat too** (`files.cpp` `browse_dirs=false`): like Notes/Books it
  walks the whole card and lists every file wherever it lives — **no folder rows, no
  descending**. The breadcrumb is just `FILES`.
- 12 (**real CardKB, built - not hardware-verified**): `src/hal/cardkb.cpp` is the real
  M5Stack CardKB I2C driver, wired in ahead of schedule. `cardkb_init()` in `main.cpp`
  (after `keypad_init()`) does `Wire.begin(PIN_I2C_SDA=27, PIN_I2C_SCL=22)` + probes
  `0x5F`; `cardkb_poll()` runs from `loop()` — reads ≤1 byte per 20 ms and `keypad_inject()`s
  the translation into **the same queue the Serial stub uses** (the stub is kept for
  debugging, both run). Byte map: `0xB4..0xB7` → LEFT/UP/DOWN/RIGHT, CR/LF → ENTER,
  `0x1B` → ESC, `0x08`/`0x7F` → BACKSPACE, Tab → NEXT, `0x20..0x7E` → verbatim char.
  **Mode-independent** — it ignores `keypad_set_text_mode()` (always emits chars +
  real control codes; nav mode just makes the printables inert), which is what step 12
  always specified. Hot-plug safe: re-probes every 1 s while absent, flips to absent on a
  bus error, no reboot needed either way. New **CardKB status icon** in the header
  (`LV_SYMBOL_KEYBOARD`, third right-side icon after WiFi/SD, dims at `LV_OPA_30` when no
  keyboard) + `header_refresh_kb()`, called from `loop()` on the connect/drop edge
  `cardkb_poll()` returns. Throwaway bring-up tool: `tools/cardkb_scan/cardkb_scan.cpp` +
  a `[env:cardkb_scan]` PlatformIO env (`pio run -e cardkb_scan -t upload -t monitor`,
  swaps the whole `src/` tree for the one scanner file).
- **Shared helpers extracted** (dedup passes, no behaviour change):
  - `src/util/path.cpp` — non-allocating `/`-path string helpers used by notes_editor /
    paint / reader / filelist / apps: `path_stem` (basename minus ext), `path_dir`,
    `path_base`, `path_ext` (no dot, leading-dot basename counts — `app_for_file` rule),
    `path_ext_dot` (with dot, for rebuilding a name on rename), `path_join` (one `/`,
    handles root). Replaces five byte-identical private copies.
  - `src/ui/modal.cpp` — the shared confirm/prompt modal, lifted verbatim from the
    notes-editor rename modal (the canonical look): `LV_OPA_60` scrim + centred 264 px
    panel, title line, `SPACE_EVENLY` `[Cancel] [ok_text]` row, **its own `nav_push`
    with no header** (ESC inert; tap-outside or the nav-added Cancel is the keyboard
    exit). `ok_danger` only chooses who's focused first (Cancel for delete/restart, OK
    otherwise). A prompt caller adds its field as a panel child at index 1, `nav_add`s +
    focuses it. Now backs the notes rename + delete-confirm modals, the paint rename
    modal, **and** the Settings **Restart** confirm (previously bespoke in
    `settings.cpp`).

The goal is a from-scratch "PDA OS" firmware: a home-screen launcher styled like a retro
handheld launcher (MinUI / Retro-Go / GarlicOS — bold color tiles, chunky borders, a focus
highlight, big pixel-ish labels), functionally inspired by the PocketMage PDA project
(notes/text-editor, file manager, calculator, settings — PocketMage's own text
editor/file-manager/calculator/dictionary app suite, adapted since PocketMage assumes an
e-ink screen + physical keyboard and this board has an LCD + touchscreen instead).

Confirmed scope for v1 (user-approved): **Notes/text editor, File manager, Calculator,
Settings+clock**. A physical M5Stack CardKB I2C keyboard is now wired in
(`src/hal/cardkb.cpp`, step 12, built ahead of order — not yet hardware-verified) — the UI
was keyboard-navigable from day one (parallel to touch) so the CardKB dropped in against
the existing keypad indev with no navigation changes, as planned.

A Plan-agent feasibility pass (see below) validated the toolchain against this board's
real constraints (4MB flash, **no PSRAM**, two hardware SPI buses already spoken for) and
surfaced concrete risks this plan accounts for.

## Toolchain

- **PlatformIO** (Arduino framework, `board = esp32dev`) — not Arduino IDE, for reliable
  build-flag-based library config and partition control.
- **TFT_eSPI** — configured entirely via `build_flags` in `platformio.ini` (not by editing
  `User_Setup.h`), using the confirmed-working settings:
  `ILI9341_2_DRIVER`, `TFT_RGB_ORDER=TFT_BGR`, `TFT_INVERSION_ON`, `SPI_FREQUENCY=40000000`,
  rotation 1 set in code (the diagnostic sketch reported 3, but on this physical unit that
  renders 180° off — see `include/config.h`). The LVGL flush path uses `pushPixelsDMA()`
  with the write transaction held open for LVGL's exclusive use of the bus, so
  `LV_COLOR_16_SWAP` is `1` in `lv_conf.h` (DMA has no per-pixel byte-swap).
- **LVGL v8.3.x** — the UI framework. Chosen specifically because its `lv_group_t` +
  keypad-indev model natively supports simultaneous pointer (touch) and keypad (future
  CardKB) navigation, and its built-in widgets (keyboard, textarea, list, grid, button
  matrix) cover every v1 app without custom widget code.
- **XPT2046** touch via bit-banged SPI (see wiring note below) using the confirmed
  calibration constants (swap=0, x=273..3527, y=382..3721, rot=1).
- **SD.h** (VSPI default pins) for all user data (notes, file manager).
- **Wire.h** — thin polling driver for the M5Stack CardKB (`src/hal/cardkb.cpp`, I2C addr
  `0x5F` on SDA=27/SCL=22), boot-time probed and safely no-op'd if absent, re-probed each
  second so a hot-plug works with no reboot. Built (step 12) — not yet hardware-verified.
- **WiFi.h + configTime()/SNTP** for clock (no RTC chip on this board — time is lost on
  power-off and must be re-synced; this is a known, accepted limitation, surfaced in the
  Settings app as a "Sync time" action rather than assumed-always-correct).
- **Preferences.h (NVS)** for WiFi credentials, touch calibration, brightness, and other
  small settings.

### Pin map (standard CYD pinout — **must be spot-checked against the user's own
diagnostic sketch source** before first flash, since this is a "clone" board)

| Function | Pins |
|---|---|
| TFT (HSPI-default pins, needs `USE_HSPI_PORT`) | MOSI=13, MISO=12, SCLK=14, CS=15, DC=2, RST=none, BL=21 |
| Touch XPT2046 (bit-banged, not a 3rd hw SPI) | CLK=25, CS=33, DIN=32, DOUT=39, IRQ=36 |
| SD card (VSPI default, `SD.begin()`/global `SPI`) | MOSI=23, MISO=19, SCK=18, CS=5 |
| RGB LED (active-LOW, discrete, not addressable) | R=4, G=16, B=17 |
| Light sensor (LDR, analog) | GPIO34 |
| Speaker | GPIO26 |
| I2C header (CardKB, addr 0x5F — `src/hal/cardkb.cpp`, wired) | SDA=27, SCL=22 |

Key finding from feasibility review: TFT pins are literally ESP32 HSPI defaults, SD pins
are literally VSPI defaults — both hardware SPI controllers are already claimed, so touch
(a third, distinct pin set) **must** be software/bit-banged SPI, not a "shared bus" as
some generic CYD docs imply. This is what the code should do — no bus-sharing hacks.

### RAM/flash budget (no PSRAM — the binding constraint)

- Non-OTA, single large app partition (~3MB+), no/minimal SPIFFS — assets live on SD, so
  OTA isn't needed for v1.
- LVGL draw buffer: **partial**, ~320×32px single buffer (~20KB), not a full-frame double
  buffer (would be 2×150KB — doesn't fit).
- `LV_MEM_SIZE`: start at 48KB, watch Serial for alloc failures, raise to 64KB only if needed.
- Disable unused LVGL widgets/themes (chart, meter, animimg, spinbox, calendar, lottie) and
  extra font sizes in `lv_conf.h`.
- No TLS anywhere (NTP is plain UDP) — a TLS session alone can burn 40-50KB that isn't
  there to spend.
- Stream file contents from SD for the text editor; don't buffer whole files as `String`.
- Expect ~100-180KB free heap once WiFi+LVGL+SD are all initialized — workable but not
  generous; re-check `ESP.getFreeHeap()` at each build step below.
- A RAM-audit pass over the step 5–6 code reclaimed ~15KB of static (`.bss`): filelist
  row/queue/breadcrumb normalization (see below) and `touch_calibrate.cpp`'s `CalState`
  moved off `.bss` (malloc on flow start, free on teardown) with its 5-point sample arrays
  sized to 5, not 8. Prefer index-into-a-shared-table over a fixed-width string field per
  element when adding new list/scan code. `filelist.cpp` went further later — its scan
  buffers (`s_rows` / `s_names` / `s_dirs`, ~31KB) are now `malloc`'d only while a list
  screen is open, and the rows render through a recycled ~7-widget viewport pool instead
  of one widget per file (the LVGL object pool, not `.bss`, was the real ceiling). (`nav.cpp` `s_stack` is back to 4 levels since
  the notes editor + its rename modal nest launcher→list→editor→modal — and the Books
  reader nests launcher→books list→reader→settings menu, also exactly 4, so the stack has
  no headroom left. Each `Level` also carries an `hdr[8]` pointer array for header nav —
  ~48 B/level, ~190 B total static, negligible.)
- Books reader (step 9) follows the same discipline: **~600 B static** (`reader.cpp`
  pointers + `reader_settings` state), everything else malloc'd only while a book is open.
  Transient peak is during extraction — `format/inflate` pulls ~43 KB (~9 KB vendored
  `tinfl` state + 32 KB LZ window + 2 KB in) for the duration of one
  `zip_extract`/FlateDecode call then frees it; `epub_begin` briefly adds ~34 KB more
  (packed spine/manifest buffers, freed before stepping) and keeps a ~26 KB href buffer
  for the job. `reflow` and steady-state
  reading are cheap (~a 4 KB page buffer + a per-chapter `uint32` offset array). Re-check
  `ESP.getFreeHeap()` on Serial while a large EPUB is being prepared — this is the reader's
  worst case and it lands on the pre-WiFi budget; step 8's WiFi will make it tighter.

## Architecture

**Input model (build and validate this before any app code):** one `lv_group_t` holds
every focusable widget. A pointer indev (touch) and a keypad indev (initially fed by a
few hardware buttons or a temporary debug stub, later the real CardKB) both drive the
same group, so tap-to-select and future arrow-key/CardKB navigation are the same
underlying mechanism from day one. LVGL 8.x groups are **linear** (focus_next/prev only),
so the launcher's grid navigation needs explicit app-level mapping of
right/down→focus_next, left/up→focus_prev in row-major tile order — this is not automatic
and must be written deliberately.

**Dual operability is a hard rule — touch and keypad are independent, complete paths.**
Every actionable element, in an app screen, a header, or a modal, MUST be reachable and
activatable *both* ways:
- If it responds to a tap it MUST be a keypad target — `nav_add()` for content widgets,
  `header_mark_nav()` (or `header_add_action()`, which calls it) for header widgets —
  and it must activate on `LV_KEY_ENTER` when focused (a plain `lv_btn` + `LV_EVENT_CLICKED`
  handler already does; keypad ENTER on a focused clickable fires `CLICKED`).
- If it is a keypad target it MUST also take a pointer press (`LV_OBJ_FLAG_CLICKABLE` +
  the same `CLICKED` handler).
- Nothing is tap-only or key-only. A widget that must not be selectable by either path
  (passive status icons, the reader's "N/M" label, section read-outs) is simply not made
  interactive at all.
- Whole-surface touch affordances (tap-outside-a-modal to dismiss, tap-a-screen-third to
  turn a reader page) need a keypad equivalent that reaches the same code: a nav-added
  Cancel/Close button, an arrow-key handler. When a transient layer (the reader
  loading/error overlay) covers the screen, its button is `nav_add`'d and explicitly
  focused while it is up, with arrow keys pinned to it (`lv_event_stop_processing`), so
  the keypad user has exactly the one action the tap user has.

**App model:** each app is a self-contained module with an `<app>_open()` entry point,
dispatched from the launcher tile by `AppId`. Opening an app builds an opaque full-screen
container over the launcher and `nav_push()`es a fresh focus level with a back
handler; closing pops it (structural teardown deferred via `lv_async_call` - LVGL can't
delete the object whose event is mid-dispatch).

**ESC does exactly one thing: switch keypad focus between the app content and its
header ("app menu").** It never pops a level, leaves a screen, or dismisses anything -
those are ENTER on the header back chevron, or touch. A level with no header attached
ignores ESC at the nav layer. Modal dialogs therefore carry their own keyboard exit
(per the dual-operability rule above): the confirm/prompt modals share
`src/ui/modal.cpp` (scrim + 264 px panel + `SPACE_EVENLY` Cancel/OK row, its own
headerless `nav_push`, `ok_danger` picks the initially-focused button) — the notes rename
modal adds its one-line field as a panel child, nav-adds it (UP/DOWN from the field steps
to Cancel / Save; LEFT/RIGHT stay text-cursor moves via a `lv_event_stop_processing`
guard) and cancels on a tap outside the panel; the notes delete-confirm, paint rename and
Settings **Restart** dialogs are the same modal with different text. The
reader settings menu nav-adds every control (an **X** in its title row, the size −/+,
each Background / Font button, a full-width **Close** at the foot) - arrows walk them
linearly (wrapping), the focused one shows an accent outline ring (`menu_focus_ring`,
`LV_STATE_FOCUSED`), ENTER activates; the X / Close / a tap outside all dismiss. The
size −/+ at its limit is opacity-dimmed, **not** `LV_STATE_DISABLED` - a disabled
focused widget makes LVGL's `lv_group_send_data()` swallow every arrow key, which
froze keypad nav whenever the menu opened at min/max size. The reader's loading / error overlay joins its Cancel/Back button to the nav
group (bare `lv_group_add_obj`, not `nav_add`, so it's not a page-view nav stop) and
focuses it while the card is up; `nav_suspend_header` stays on so ESC does nothing there.
No screen relies on ESC to leave or dismiss.

**Header nav (reader / notes editor / filelist):** a screen whose header carries controls
calls `nav_attach_header(header)` after `nav_push` (filelist re-calls it at the end of
every `render()` since it rebuilds crumbs). The first ESC lifts keypad focus *into*
the header; arrows step along the nav items, ENTER activates, a second ESC drops focus
back to the content. Keyboard users leave the app via the header's own back chevron
(always item 0). `nav_suspend_header(true/false)` temporarily stops ESC from lifting
into the header - the reader holds it while its loading / error overlay is up, and
`page_key_cb` maps ESC to the overlay's Cancel/Back so one press still aborts the load.

**Which header widgets are nav targets is explicit, not inferred.** `header_mark_nav(header,
w)` opts a widget in (sets `LV_OBJ_FLAG_USER_1` + a FOCUSED/DEFOCUSED handler that drives
the underline). The back chevron, every breadcrumb segment and `header_add_action`'s icon
mark themselves; a builder adding an icon to `header_center_cluster` (the reader's ≣ menu)
calls it by hand. Status icons (wifi/SD/bell/clock) and passive labels (the reader's "N/M")
are never marked, so they can't be selected. `header_focus_items()` just gathers the marked
widgets for `nav_attach_header`.

**Focus underline:** one accent bar per header (`header_underline_to`, a child of the
header), moved under the focused nav item on its FOCUSED event and hidden on DEFOCUSED -
so keypad focus and a plain touch on a header icon show the same cue. It sits flush with
the header's own 2px bottom border (BOTTOM_LEFT align + `pad_bottom + border` offset), 4px
thick, so it reads as that line thickening under the item rather than a separate mark.

**"Basic app format"** (`src/ui/filelist.cpp`, built in step 6): shared screen for every
list-style app - **Notes, File manager, Books, Paint** (Media and Calculator are bespoke).
It is `header_create(title, back)` + a **virtualized** scrolling viewport of SD files + a
bottom bar with a Name/Recent sort toggle (persisted per app in NVS). An app is just a
`FileListCfg`:
`{title, root dir, nvs sort key, AppId filter, browse_dirs, strip_ext, show_type,
new_ext, on_open}`. `filter` uses `app_shows_file()` (APP_NONE = list everything).
`strip_ext` + `show_type` (Notes/Books) hide the extension in the row label and add a
right-aligned uppercase type badge. `new_ext` (non-null, Notes only = `".txt"`) adds a
`+` header action (`header_add_action`, `LV_SYMBOL_PLUS` — tap or, via header nav,
ENTER, like the editor's save icon) that creates an empty `untitled<new_ext>` in the current dir — uniquified
`untitled 2.txt`, `untitled 3.txt`, … via `SD.exists` — and opens it through `on_open`,
exactly as if a fresh row were tapped; the file lands on the card immediately so it
survives an unsaved exit. The notes editor calls **`filelist_refresh()`** on close, so
a create / delete / rename is reflected in the still-mounted list the instant the editor
comes down — no wait for a re-entry, no one-frame flash of the stale row (it re-scans
`s_dir` + re-renders synchronously; no-op when no list screen is open). `on_open` is the
only place the viewer apps differ: Notes → `notes_editor_open`, Books (and an .epub/.pdf
opened from Files) → `reader_open`, Paint → `paint_editor_open`.
- `browse_dirs=true`: one directory, folders shown, tap to descend. **Nothing uses this
  any more** — File manager went flat too (see below). Kept in `filelist.cpp` for a
  future need.
- `browse_dirs=false` (**Notes / Books / Paint / Files** — all of them): **flat view -
  the whole card is walked** (BFS, one dir handle at a time, capped at **600 rows / 40
  directories / 40000 entries**) and every file matching `filter` is listed wherever it
  lives (`filter=APP_NONE` for Files = every file). The user drops files anywhere; the OS
  filters by type. No folder rows anywhere.
- **Virtualized viewport (`filelist.cpp` rework):** `s_list` is a plain scrollable
  `lv_obj` with a zero-width full-height spacer (`s_content` = `rows × kRowH`) that gives
  LVGL's scroll range + native scrollbar. Only **`kPoolN` (≈7) row widgets** ever exist -
  a `PoolRow s_pool[]` of `{btn,icon,name,note,badge}` recycled on scroll (`bind_row`,
  driven by `LV_EVENT_SCROLL`/`SCROLL_END`), so file count is decoupled from the LVGL
  object pool (48 rows used to be ~190 objects ≈ a big slice of `LV_MEM`). Keypad nav
  tracks a **logical** `s_sel` (not a widget): `row_key_cb` (registered *before* `nav_add`
  so it runs first and `lv_event_stop_processing`s the arrows) moves `s_sel`,
  `ensure_visible` snap-scrolls it into view (`kRowH` multiples), focus lands on whichever
  pool slot shows it; ESC is left un-swallowed so nav's `key_event_cb` still lifts to the
  header. A touch fling keeps the highlight on the top visible row. `row_annotate` (SD
  I/O) is cached per pool slot and skipped mid-fling (filled on `SCROLL_END`). **This
  breaks the old `nav.cpp` `Level.items[]` ≥ `kMaxRows` coupling** - the list now
  `nav_add`s only ~8 widgets (pool + sort button) regardless of file count.
- Row metadata is **packed**: `Row` = `uint32 name_off` (into a shared `s_names[]`
  buffer) + `mtime` + `uint16 dir` (into `s_dirs[]`) + `is_dir` ≈ 12 B. `s_rows[600]` /
  `s_names[18 KB]` / `s_dirs[40][144]` are **`malloc`'d in `filelist_open` (~31 KB) and
  freed in `close_async`** - nothing resident when no list is up (this moved ~5 KB off
  `.bss`). `row_name()` / `row_path()` rebuild strings on demand. The BFS "queue to
  visit" *is* `s_dirs[]` - a dir is interned when first seen, scanned when the head index
  reaches it.
- Header title is a **clickable breadcrumb** (`header_set_crumbs`): `APP / folder / sub`,
  each segment jumps to that directory (Explorer-style); clicking the root/app crumb when
  already at the app's home leaves the app. Deep paths collapse the middle to `...`.
  Truncated so it never reaches the status icons. Segments are sliced out of one scratch
  buffer (`s_crumb_buf` + `s_crumb_ptr[]`), not eight fixed 40-char cells.
- Empty list shows a centered placeholder **logo box + "Nothing here yet"** ("No SD card"
  with no card). The logo box is a stand-in for a real bitmap.
- Settings (step 8) will reuse the screen with a non-SD row source.

**Retro-launcher look:** dark background, bold saturated per-app tile colors, thick tile
borders, animated focus ring, a top status bar (clock, WiFi state, SD state) updated on an
LVGL timer, simple slide transition into/out of apps. Icons: LVGL built-in symbol font
plus a handful of small custom bitmaps (kept small deliberately — flash isn't the
constraint but there's no reason to bloat it).

## Staged build order (each stage flashed and verified on real hardware before the next —
this is embedded, there's no simulator, and the riskiest assumption — dual touch+keypad
input — is deliberately front-loaded)

1. **Blank PlatformIO project** ✅ — `esp32dev` board, confirm serial monitor + basic blink,
   confirm partition scheme (`huge_app.csv`, no OTA).
2. **Display bring-up** ✅ — TFT_eSPI only, confirmed config, fill-screen/text test. No LVGL yet.
3. **LVGL integration** ✅ — flush callback wired to TFT_eSPI, `lv_conf.h` tuned per budget
   above, a static launcher-look preview screen (`src/ui/`). Confirms LVGL+TFT_eSPI coexist
   without watchdog resets. Flush uses `tft.pushPixelsDMA()` with two 320×14 partial draw
   buffers (`kDrawBufLines=14`, ~17.5 KB together) and the write transaction held open, so the callback returns without blocking on
   the transfer (not `pushColors`); `LV_COLOR_16_SWAP=1` compensates for DMA having no
   per-pixel byte-swap.
4. **Touch input** 🔨 — XPT2046 bit-banged driver (`src/hal/touch.cpp`: read 0xD0/0x90,
   trimmed-average sampling, PENIRQ gate) wired as an LVGL pointer indev. Coordinate mapping
   is a **6-coefficient affine `TouchCal`** (`src/hal/touch_cal.cpp`) — handles swap / mirror
   / scale / offset / skew in one model — fitted by a reusable **5-point calibration flow**
   (`src/ui/touch_calibrate.cpp`) and persisted to NVS. Boot runs calibration if none stored;
   `config.h` `TOUCH_CAL_*` (SWAP now 1) only seeds the pre-calibration fallback. Recalibrate
   from Settings ▸ Calibrate touchscreen. `src/ui/touch_debug.cpp` overlay (follow-finger dot +
   raw/mapped readout) is the post-cal sanity check. Not yet confirmed on hardware.
5. **Dual-input scaffold (highest-risk step, do this before any real app)** 🔨 — one
   `lv_group_t` (`src/ui/nav.cpp`) driven by BOTH the touch pointer (LVGL auto-focuses on
   press) and a keypad indev (`src/hal/keypad.cpp`, keys pass through verbatim). Stub keypad
   source = Serial (WASD / arrow escape codes / Enter / Q — and a bare Esc keypress:
   `pump_serial` flushes a lone `0x1b` as `LV_KEY_ESC` after a ~50 ms idle gap once it's
   clear no `[` follows), swapped for the CardKB at step 12. `nav` adds a real 2D model over the linear group: `nav_set_grid_cols(n)` treats
   the added widgets as an n-wide row-major grid and an `LV_EVENT_KEY` handler on each maps
   UP/DOWN→row, LEFT/RIGHT→column (both wrap); ENTER/CLICKED still go through LVGL normally.
   Validated on the real launcher tiles (not a throwaway screen - they existed from step 3):
   explicit 3-column grid (`kGridCols`), 6 tiles filling a 3×2 - NOTES/FILES/BOOKS/MEDIA/
   CALC/SETTINGS, where BOOKS (epub etc.) and MEDIA (audio/video/images) are placeholders
   beyond v1 scope. Each tile carries an `AppId` (`src/apps/apps.h`) tying it to the
   file-type dispatch table. Focus ring = `theme_style_tile_focused` on `LV_STATE_FOCUSED`,
   activation logs `launcher: activate <AppId>` from one `LV_EVENT_CLICKED` handler hit by
   both tap and ENTER. Not yet confirmed on hardware.
6. **SD card** 🔨 — `src/hal/sd.cpp` mounts on VSPI (explicit `SPI.begin()` then
   `SD.begin(CS, SPI, SD_SPI_HZ)` - some clones need the explicit bus bring-up; clock is
   `SD_SPI_HZ` in `config.h`, **now 1 MHz** - this firmware only streams text so throughput
   is irrelevant and a slow clock is far more dropout-tolerant) at boot; heap logged after.
   No bus arbitration (TFT=HSPI held open, touch bit-banged, SD=VSPI). **Glitch recovery
   (added after "needs card-yank + double reboot" reports):** `sd_init()`/`sd_remount()`
   now retry the mount up to 5× with `SD.end()` + a 60 ms gap between (a warm reset never
   drops the card's VCC, so a card left mid-transaction by the old firmware boots wedged
   and ignores the first CMD0; the gap lets it re-idle). A background `lv_timer`
   (`sd_health_check()`, `SD_HEALTH_MS` = 3 s) re-probes with a real root read - two
   consecutive failures → `sd_ok()` false + auto-remount + `header_refresh_sd()` dims the
   icon; while the card is absent it retries the mount so a re-insert recovers with no
   reboot. Long SD ops (`filelist` walk, reader extraction/`open_tick`, notes save/load)
   call `sd_busy_touch(ms)` so the probe never piles I/O onto a struggling card. A manual
   remount is available from Settings ▸ Refresh SD card. Real fixes are still hardware: better
   card, 10k pull-ups on
   MISO/MOSI/CS, bulk caps at the socket. `sd_debug_dump()` lists the card root + one level
   to Serial at boot. Status-bar SD icon dims when absent. The list apps
   (Notes/Files/Books) now read the card for real via the shared `src/ui/filelist.cpp`
   screen. Not yet hardware-verified. **This is also where the "basic app format" was
   built** (see below) - not just an SD mount.
7. **Launcher shell** — status bar, app registry, retro-style grid of tiles, touch +
   scaffold-keypad navigation per step 5's model (already wired into the tiles in step 5),
   tile activation opens a blank placeholder screen (replace the `launcher: activate` log
   with real dispatch).
8. **Settings app** 🔨 — WiFi join (store creds in NVS via Preferences.h), NTP sync button,
   brightness slider (backlight PWM via `ledcWrite` on GPIO21), touch recalibration flow
   (just calls `touch_calibrate_start()` from step 4), system info screen
   (chip/flash/heap/SD size/LDR reading). Built early because later apps
   benefit from having WiFi/time available, and it's a good low-risk place to shake out the
   NVS + PWM patterns. **Built, not hardware-verified** — a static `kItems[]` menu
   (`src/apps/settings.cpp`, deliberately not a `FileListCfg` so the RAM-audited filelist
   stays SD-only): **Theme** (palette editor), **Brightness** (LEDC PWM via
   `src/hal/backlight`), **Speaker test** (`src/hal/sound` LEDC tone jingle), **Calibrate
   touchscreen** (`touch_calibrate_start()`, same as the first-boot path), **Refresh SD
   card** (`sd_remount()` + `header_refresh_sd()`), **Storage** (SD used/total bar +
   bounded per-app file count), **About** (chip/flash/heap/SDK/LVGL/build spec sheet),
   **Restart** (Cancel/Restart confirm → `ESP.restart()`). Brightness/About/Storage are in
   `src/apps/settings_screens.cpp`. Each row is a touch + keypad nav stop; ESC lifts to the
   header back-chevron. **Still missing: WiFi join + NTP "Sync time"** — deferred until the
   on-screen keyboard / text-entry path exists.
9. **File manager + Books reader** 🔨 — File manager: SD directory browser (list widget),
   open/delete/rename, dispatch opens via `app_for_file()` (`src/apps/apps.cpp`): .txt/.md →
   Notes, .epub/.pdf → Books reader, audio/video/image → Media, unknown → no viewer.
   Listing rule (`app_shows_file()`): FILES shows every file including unclassified types;
   Notes/Books/Media each show only the files routed to them, so a typed file appears in
   FILES + its one app. All list views sort with `filename_cmp()` (case-insensitive,
   stable). **Books reader built + reworked to a lazy per-chapter loader**
   (`src/apps/reader.cpp` + `src/reader/` + `src/format/`), not yet hardware-verified — see
   the step-9 bullet in Progress above and the reader files in Critical files. EPUB is the
   solid path; PDF is best-effort text-only; delete/rename in the file manager itself still
   TODO.
10. **Notes/text editor** 🔨 — list view is the shared `src/ui/filelist.cpp` screen (built
    in step 6, reads the card for real). **Editor built** (`src/apps/notes_editor.cpp`),
    not yet hardware-verified: a full-screen `lv_textarea` from the header bottom to the
    screen bottom, **no bottom bar**, wraps at the screen edge, block cursor (`LV_PART_CURSOR`
    in accent1) moved one row per key by the arrows. **Paged vertical scroll** (`page_snap()`,
    a post-`LV_EVENT_KEY` handler): the view holds still while the cursor stays on the
    visible page and jumps exactly one page when it steps off, so the cursor lands at the
    opposite edge - `lv_obj_scroll_to_y(LV_ANIM_OFF)` also cancels LVGL's own per-line
    animated nudge. One editor repaint per page instead of per keystroke. Character input
    comes from the keypad indev - the
    Serial stub gains a **text mode** (`keypad_set_text_mode()`): printable bytes pass
    through verbatim, arrows still navigate, ESC lifts focus to the header (see **Header
    nav** above - `nav_attach_header`; re-called after a rename rebuilds the breadcrumb).
    Header shows a clickable
    breadcrumb `NOTES / <title>` via `header_set_crumbs` - NOTES returns to the list (the
    filelist screen stays mounted underneath), the title opens a small **rename modal**
    (its own `nav_push` level: one-line field, Enter = save; UP/DOWN from the field to the
    nav-added Cancel / Save buttons, tap outside = cancel; `SD.rename`,
    keeps the original extension). A **save icon** (`header_add_action`, `LV_SYMBOL_SAVE`)
    writes on tap or header-nav ENTER; an `lv_timer` **autosaves** ~0.9s after the last keystroke (and at least
    every 12s while typing) and on close. Save = stream the textarea text to `<path>.tmp`
    then remove + `SD.rename` over the original (no whole-file `String`). A **delete icon**
    (`header_add_action`, `LV_SYMBOL_TRASH`) sits beside save (each `header_add_action` icon
    lands leftmost, so the cluster reads `[trash] [save] [wifi] [sd] …`); tap or header-nav
    ENTER opens an **"are you sure" confirm modal** (its own `nav_push` level like the rename
    modal, mutually exclusive with it so the nav stack still peaks at 4: `Delete "<name>"?`
    + nav-added Cancel / Delete buttons with **Cancel focused first**, tap-outside = cancel,
    no header so ESC is inert there). Confirm → `SD.remove` then tear the editor down
    (`s_deleted` flag makes `editor_close_async` skip its dirty-save); a failed remove logs
    and leaves the editor open. `editor_close_async` always calls **`filelist_refresh()`**
    after `nav_pop`, so the mounted list re-scans in place — the deleted note is gone, a
    freshly created `untitled` note is present — before the user sees the list again (no
    stale-row flash, no re-entry needed). `kTitleRight` in `header.cpp` was widened
    (`SCREEN_W - 164`) to fit the second action icon. Files over **8 KB open read-only**
    (head only) -
    `lv_textarea` keeps the whole buffer in the 48 KB `LV_MEM` pool - with the save icon
    dimmed and autosave off (delete still works).
11. **Calculator** 🔨 — **built** (`src/apps/calculator.cpp`), not yet hardware-verified.
    `lv_btnmatrix` keypad (digits + `.`, `+ - * /`, `AC` / `DEL` / `=`) over a
    right-aligned result label, opened full-screen from the launcher `APP_CALC` tile.
    Not a full expression parser: an **immediate-execution** four-function evaluator
    (each operator applies the pending one; `=` repeats the last op+operand),
    div-by-zero / overflow → "Error". One nav stop (the matrix); LVGL's own
    btnmatrix arrow-nav walks the keys, ESC lifts to the header back chevron.
    Operator glyphs are ASCII `*` `/` — the `×` `÷` code points aren't in the
    bundled Montserrat range.
12. **Real CardKB swap-in** 🔨 — **built ahead of order, not yet hardware-verified**
    (`src/hal/cardkb.cpp`, see the step-12 bullet in Progress). It doesn't *replace* the
    Serial stub — both feed `keypad_inject()` and both run, the stub kept for debugging.
    `cardkb_poll()` from `loop()` reads ≤1 byte / 20 ms off `0x5F`, translates to the LVGL
    keypad codes, and emits **discrete presses** (one per keystroke, as the CardKB byte
    protocol and the Serial stub both do — no long-press repeat synthesised, which the
    notes editor relies on for one-row-per-key cursor motion). Probes at boot, no-op silently
    if absent, re-probes every 1 s so a hot-plug recovers with no reboot. No navigation
    logic changed — it was built against the abstract keypad indev from step 5. New header
    CardKB icon + `header_refresh_kb()` on the connect/drop edge; `tools/cardkb_scan/` +
    `[env:cardkb_scan]` is the throwaway I2C bring-up scanner.

## Critical files

- `platformio.ini` — board config, TFT_eSPI build_flags, partition scheme, library deps
- `include/lv_conf.h` — LVGL config tuned to the RAM budget above
- `include/config.h` — all pin definitions from the pin-map table, calibration + NVS keys
- `src/hal/display.cpp` — TFT_eSPI + LVGL flush glue
- `src/hal/touch.cpp` — XPT2046 bit-banged driver + LVGL pointer indev
- `src/hal/touch_cal.cpp` — affine `TouchCal` model, least-squares solver, NVS persistence
- `src/ui/touch_calibrate.cpp` — reusable 5-point calibration flow (step 4 + Settings step 8); `CalState` is heap-allocated only while the flow is on screen
- `src/hal/keypad.cpp` — abstract keypad indev + `keypad_inject()` queue, fed by BOTH the Serial stub (`main.cpp` `pump_serial`) and the real CardKB, concurrently; `keypad_set_text_mode()` switches the *Serial stub* between WASD-nav and verbatim character entry for the notes editor (the CardKB ignores the flag — always emits chars + real control codes)
- `src/hal/cardkb.cpp` — real M5Stack CardKB I2C driver (step 12, built ahead of order, not hardware-verified). `cardkb_init()` (`Wire` on 27/22, probe `0x5F`) + `cardkb_poll()` from `loop()` (≤1 byte / 20 ms → `keypad_inject()`; re-probe 1 Hz while absent; returns true on the connect/drop edge so `main.cpp` calls `header_refresh_kb()`). Byte→key map in `translate()`
- `src/util/path.cpp` — non-allocating `/`-path string helpers (`path_stem` / `path_dir` / `path_base` / `path_ext` / `path_ext_dot` / `path_join`), replacing five byte-identical private copies across notes_editor / paint / reader / filelist / apps
- `src/ui/modal.cpp` — shared confirm/prompt modal (scrim + 264 px panel + Cancel/OK row, own headerless `nav_push`, `ok_danger` picks initial focus), lifted from the notes rename modal; backs notes rename + delete-confirm, paint rename, and the Settings Restart confirm
- `src/apps/notes_editor.cpp` — full-screen notes text editor: `lv_textarea` + block cursor, `NOTES / title` breadcrumb header (title → rename modal), save icon + debounced autosave, trash icon → "are you sure" delete-confirm modal (`SD.remove` + editor teardown), streamed `.tmp`+rename SD writes, 8 KB read-only cap
- `src/ui/nav.cpp` — per-screen `lv_group_t` stack (push/pop) + 2D grid key nav + a `back` handler (touch/ENTER only, never ESC), bound to touch + keypad. `Level.items[]` (52) is the **keypad-reachable ceiling** for a screen — only widgets recorded there get the arrow-key handler. Since `filelist.cpp` was virtualized it `nav_add`s only ~8 widgets regardless of file count, so 52 is now just generous headroom for the busiest bespoke screen (nothing drives it that high today). **ESC's sole job is the content ↔ header switch.** `nav_attach_header(header)` makes the header keypad-reachable (ESC from content → focus the header's icons/crumbs, held in `Level.hdr[8]` alongside the group but out of `items[]`; arrows walk them, second ESC returns, `hdr_key_event_cb`). A level with no header attached ignores ESC; `nav_suspend_header(bool)` stops ESC lifting into the header while set (the reader's overlay handles ESC itself)
- `src/ui/header.cpp` — shared status bar (per-screen title, optional back chevron, WiFi/SD/**CardKB**/clock; SD icon reflects mount, CardKB icon dims when no keyboard is on the I2C bus). `header_refresh_sd()` / `header_refresh_kb()` re-dim their icons after the SD health check flips `sd_ok()` / after `cardkb_poll()` reports a connect/drop (tracks the most-recent header via file-static ptr, nulled on that header's `LV_EVENT_DELETE`; a persistent screen underneath won't live-update until re-entered). `header_add_action()` inserts a clickable icon (notes-editor save + delete) at the left of the icon cluster; `header_center_cluster()` swaps the title area for a centred flex row (reader's "chapter / total" + ≣ menu button). `header_mark_nav(header, w)` opts a widget into keypad nav (`LV_OBJ_FLAG_USER_1` + FOCUSED/DEFOCUSED → `header_underline_to()`, the flush focus bar); chevron / crumbs / `header_add_action` icons self-mark, status icons never do. `header_focus_items()` gathers the marked widgets left-to-right for `nav_attach_header`
- `src/ui/filelist.cpp` — the shared "basic app" screen (SD list + sort bar); Notes/Files/Books/Paint are `FileListCfg`s over it. **Virtualized**: a scrollable `lv_obj` + full-height spacer + a recycled pool of ~7 row widgets (`s_pool[]`), so file count (up to `kMaxRows`=600, `malloc`'d packed metadata) is decoupled from the LVGL object pool; keypad nav drives a logical `s_sel`, `ensure_visible` snap-scrolls, `row_key_cb` runs before `nav_add`'s handler and swallows the arrows (ESC still lifts to header). `FileListCfg.row_annotate` (optional cb) adds a per-file annotation between the title and the type badge — Books uses it for a "chapter / total" indicator (cached per pool slot; it does SD I/O). `filelist_refresh()` re-scans + re-renders in place (synchronous, no-op when no list is open) so a viewer app that changed the card — the notes editor's create / delete / rename — is reflected the moment its full-screen layer comes down, not on re-entry
- `src/hal/sd.cpp` — SD mount on VSPI (explicit `SPI.begin` + `SD_SPI_HZ` = 1 MHz) + status. Recovery: `mount_retry()` (5× end/gap/begin) behind `sd_init`/`sd_remount`; `sd_health_check()` periodic re-probe + auto-remount (driven by an `lv_timer` in `main.cpp`, `SD_HEALTH_MS`); `sd_busy_touch()` back-off window callers set around long I/O; `sd_debug_dump()` boot listing
- `src/apps/apps.cpp` — `AppId` enum, `app_for_file()` dispatch, `app_shows_file()` list rule, `filename_cmp()` sort order
- `src/apps/notes.cpp`, `src/apps/files.cpp`, `src/apps/books.cpp` — `FileListCfg` + `on_open` handler each (thin); Notes `on_open` → `notes_editor_open`, Books/Files-ebook `on_open` → `reader_open`
- `src/apps/settings.cpp` — Settings screen: `header_create` + an `lv_list` over a **static `kItems[]` table** of `{icon, label, action}` rows. No scan / sort / refresh - deliberately not a `FileListCfg` so the RAM-audited filelist stays SD-only. Rows: *Theme*, *Brightness*, *Speaker test* (`sound_jingle()`), *Calibrate touchscreen*, *Refresh SD card*, *Storage*, *About*, *Restart* (shared `src/ui/modal.cpp` Cancel/Restart confirm → `ESP.restart()`). Each row `nav_add`'d (linear), `nav_attach_header` for the back chevron. Add a capability = one `kItems[]` entry
- `src/apps/settings_screens.cpp` — the Brightness / About / Storage sub-screens (one shared root, only one up at a time). Brightness = a slider over `src/hal/backlight` (live + `backlight_save()` on leave). About = read-only key/value spec sheet, body is the sole nav stop, arrows scroll it via a `LV_EVENT_KEY|LV_EVENT_PREPROCESS` handler (ESC still lifts to header). Storage = SD used/total `lv_bar` + `count_walk()` (bounded BFS, malloc'd dir queue freed after, `partial` flag) counting files per app through `app_for_file`
- `src/hal/backlight.cpp` — `PIN_TFT_BL` as LEDC PWM (ch7, 5 kHz / 8-bit). `backlight_init()` (in `main.cpp` after `display_init`) restores `NVS_KEY_BRIGHT`; `backlight_set_percent()` clamps to `[BACKLIGHT_MIN_PCT=5, 100]` and applies live; `backlight_save()` persists
- `src/hal/sound.cpp` — `PIN_SPEAKER` as an LEDC tone generator (ch4, own timer group). `sound_jingle()` / `sound_tone()` are non-blocking - a one-shot `lv_timer` walks the `{hz,ms}` note list, so calling from an LVGL event cb is fine. Self-inits; `sound_init()` in `main.cpp` is optional warm-up
- `src/apps/theme_editor.cpp` — palette editor (Settings ▸ Theme). Background / Primary (`accent1`) / Secondary (`accent2`): label + continuous **hue slider** (`lv_slider` 0..359 → `lv_color_hsv_to_rgb(h,100,100)`) + passive live swatch + **Black / White** snap buttons; footer Reset (`theme_default_palette`) / Done. Slider owns LEFT/RIGHT via a `LV_EVENT_KEY | LV_EVENT_PREPROCESS` cb (tune hue ±`kHueStep`, `lv_event_stop_processing`); it rewrites UP/DOWN → `LV_KEY_PREV`/`NEXT` so `nav.cpp` walks the stops linearly (no slider ±1 nudge, no drift into the header). `theme_set_palette` live on every change; back chevron / Done call `theme_save()`. `theme_load()` (in `main.cpp` before `theme_init()`) restores it at boot; `NVS_KEY_THEME` = packed 3×`0x00RRGGBB`
- `src/apps/reader.cpp` — EPUB/PDF reader UI: full-screen reflowing page view, tap-third / arrow page turns, the sketch's Size/Colour/Font settings menu, reading-position + settings persistence. **Lazy loader**: `open_tick` (deferred one tick) parses structure only; `chapter_ensure(ch, cancellable, then)` extracts+paginates one chapter on demand (fast path when both cache tiers exist = synchronous, no overlay) driven by a small `CH_EXTRACT→CH_PAGINATE→CH_READY` `lv_timer` machine; `prefetch_*` warms chapter +1 on an idle dwell; `ensure_sd_retry()` remounts+reopens on `BX_ERR_SD`. Only touched from `books.cpp`/`files.cpp` `on_open`, so nothing here allocates at boot
- `src/reader/book_cache.cpp` — `/.espos/books/<id>/` cache (id = FNV of path+size): `meta.bin` (`kMetaVersion` 2), `pos.bin`, `text/NNN.txt` (tier 1), `idx/<skey>/` (tier 2); LRU eviction (`BOOK_CACHE_KEEP`) on a fresh build; `book_chapter_text_ready()` / `book_cache_prune_idx()` helpers; `ExtractJob` = session-lived `extract_begin` + `extract_chapter(idx,out_path)` + `extract_reopen` dispatch to epub/pdf
- `src/reader/reflow.cpp` — pagination: measures with LVGL's `_lv_txt_get_next_line` (so the page `lv_label` renders in the exact line count). `reflow_paginate_chapter(id,skey,ch,params)` writes one `idx/<skey>/NNN.u32` on demand; `reflow_chapter_ready` / `reflow_load_chapter` / `reflow_locate` / `reflow_read_page` at read time. No whole-book page total (`pc.bin` gone); `skey` = hash of face/size/geometry
- `src/reader/reader_settings.cpp` — NVS-backed text size (0-3 → 14/16/20/24 px), font face (0 Standard=Montserrat, 1 Rounded=Quicksand, 2 Serif=Bitter — all compiled in from `src/fonts/`), page colour (Black/White/Paper) + the font/colour tables
- `src/fonts/reader_{rounded,serif}_{14,16,20,24}.c` — `lv_font_conv` output (Quicksand / Bitter Medium, 4bpp, no compression/kerning, Latin + typographic-punctuation range). `extern "C"`-declared in `reader_settings.cpp`. Needs `-D LV_LVGL_H_INCLUDE_SIMPLE=1` (in `platformio.ini`) so the generated `#include` resolves
- `lib/miniz/` — vendored miniz `tinfl` (MIT, `miniz_common.h` + `miniz_tinfl.{h,c}` + a stub `miniz_export.h`; `MZ_ASSERT` neutered so malformed book data returns an error instead of `abort()`)
- `src/format/inflate.cpp` — streaming raw-DEFLATE / zlib over vendored `tinfl` (`lib/miniz/`); ~43 KB of work buffers (tinfl state + 32 KB LZ window + 2 KB in) malloc'd for one call then freed. Logs `inflate:` + status/bytes on failure
- `src/format/zip.cpp` — minimal read-only ZIP over an open `File`: EOCD scan, central-directory walk, locate-by-name, stream an entry (stored/deflate) to a sink. No Zip64/encryption
- `src/format/html_text.cpp` — streaming (X)HTML → render-ready UTF-8: tag/attr strip, entity decode, block→blank-line / `<br>`→newline (≤2), `<img>/<svg>`→`[image]`, `<script/style/head>` dropped. ~1 KB heap state, not a conforming parser
- `src/format/epub.cpp` — EPUB2/3 → tier-1 text: refuse `META-INF/encryption.xml` (DRM), read `container.xml` → OPF, streaming OPF scan (packed spine idrefs + item map, caps at `kMaxSpine` 400) → one XHTML spine item per `epub_step`
- `src/format/pdf.cpp` — **best-effort** PDF text: brute-force `N G obj` offset map, page list from `/Type/Page` in file order (no `/Kids` walk), `/Contents` FlateDecode, text-operator tokenizer (`Tj TJ ' "`, `Td/TD/T*/Tm` line breaks), WinAnsi/Latin-1 bytes — **no ToUnicode CMap** (subset fonts garble), no images/layout; `<200` chars in the whole doc → `BX_NO_TEXT` ("scanned")
- `src/hal/sd.cpp`, `src/hal/wifi_time.cpp` — SD mount, WiFi/NTP
- `src/ui/theme.cpp` — retro tile styling shared by launcher + apps
- `src/ui/launcher.cpp` — app registry, grid, status bar
- `src/apps/notes.cpp`, `src/apps/files.cpp`, `src/apps/calculator.cpp`, `src/apps/settings.cpp`
- `src/apps/paint.cpp` — bitmap paint app, Notes-shaped: `paint_open()` = a `FileListCfg` listing every `.pnt` on the card (flat, `+` makes a new one); `paint_editor_open(path)` = the canvas editor. Full-bleed `lv_canvas` (`LV_IMG_CF_INDEXED_4BIT`, ~32 KB `malloc` freed on close, heap-logged + guarded), touch **and** keypad-cursor drawing over one `stamp` / `stamp_line` / `flood` core, dirty-rect repaints. Header: back chevron + centred brush icon (`header_center_cluster`, opens the menu) + save icon. Brush menu (reader-style overlay): size **slider** (1–40 px), type Draw·Fill·Erase, 16-colour picker, Clear, Rename. Save writes in place (streamed `.tmp`+rename); `.pnt` = magic-`ESPP` v2 header + 4-bit index rows; `.pnt` → `APP_PAINT` so the file manager opens paintings too

## Verification

Since this is embedded firmware with no simulator, "testing" means flashing each stage to
the real board and checking: Serial monitor output (free heap after each stage, explicit
error logging for SD mount / WiFi join / I2C probe failures), visual confirmation on the
actual LCD, and touch/keypad interaction confirmed by hand. Track `ESP.getFreeHeap()` at
the end of stages 3, 6, 8 specifically (LVGL init, SD+LVGL together, WiFi+SD+LVGL together)
against the ~100-180KB expected-free budget — a much lower number there is the signal to
go back and trim `lv_conf.h` or drop TLS/unused libraries before adding more apps.
