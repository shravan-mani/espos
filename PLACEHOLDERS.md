# espos — placeholders & polish backlog

Things that are deliberately provisional: stand-in art, debug-only controls, "good
enough for now" heuristics, stubbed hardware, and config values that still need a
real board to tune. Each entry says **what** it is, **where** it lives, and what
**done** looks like.

This is a living list — add to it whenever you leave a `// TODO` / "for now" /
"stub" behind, and tick items off as the staged build (see [CLAUDE.md](CLAUDE.md))
catches up.

Legend: 🎨 visual · 🔧 debug-only control · 📦 unbuilt app · 📖 reader · ✏️ notes ·
⚙️ config/tuning · 🔌 hardware · 🧪 unverified · 📄 doc drift

---

## 🎨 UI / visual polish

- **Empty-state "logo" is a coloured box, not art.**
  [src/ui/filelist.cpp:283](src/ui/filelist.cpp#L283) — `show_empty_state()` draws
  an 84×84 rounded rect with an `LV_SYMBOL_FILE` glyph as a stand-in.
  *Done:* a real 1-bit/RGB565 espos bitmap logo, shared with the launcher.

- **The "animated focus ring" doesn't animate.**
  [src/ui/theme.cpp:36](src/ui/theme.cpp#L36) — `style_tile_focused` is just a
  static border colour + width swap on `LV_STATE_FOCUSED`. CLAUDE.md and
  [src/ui/launcher.cpp:76](src/ui/launcher.cpp#L76) both call it "animated".
  *Done:* an actual transition/pulse (LVGL style transition on the border, or an
  `lv_anim` on an overlay ring), or drop the word "animated" from the docs.

- **No screen transitions.** CLAUDE.md's architecture promises "a simple slide
  transition into/out of apps". Today apps just stack an opaque full-screen
  container over the launcher — no `lv_scr_load_anim`, no slide/fade. Search for
  `transition` in `src/` returns nothing.
  *Done:* a shared slide (or fade) helper used by `nav_push`/`nav_pop`.

- **Default accent palette is still a placeholder.**
  [src/ui/theme.cpp](src/ui/theme.cpp) `kDefaultPalette` — black / red (`0xE53935`) /
  white. [sdcard/todo.txt:5](sdcard/todo.txt#L5): "pick a real accent color - the red
  is a placeholder". The palette is now user-editable at runtime — **Settings ▸ Theme**
  ([src/apps/theme_editor.cpp](src/apps/theme_editor.cpp)): a hue slider + Black/White
  per colour, live `theme_set_palette()`, persisted to NVS (`NVS_KEY_THEME`) and
  reloaded at boot by `theme_load()`. *Still to do:* commit to a good default so a
  fresh board looks right before anyone opens the editor.

- **Settings menu — rows still missing.**
  [src/apps/settings.cpp](src/apps/settings.cpp) `kItems[]` now has Theme, Brightness,
  Speaker test, Calibrate touchscreen, Refresh SD card, Storage, About, Restart. Stage 8
  still owes **WiFi join + NVS creds** and **NTP "Sync time"** (both need the on-screen
  keyboard / text-entry path). Auto-brightness (LDR) is a candidate toggle on the
  Brightness screen.

- **Launcher tile "scale to fit" is a 2-font approximation.**
  [src/ui/launcher.cpp:44](src/ui/launcher.cpp#L44) — LVGL v8 fonts are fixed
  sizes, so titles ≤5 chars get Montserrat 16, longer ones drop to 14 + wrap.
  *Done:* accept as-is, or add a mid font size / proper auto-fit.

## 🎨 Header status icons (right cluster)

All in [src/ui/header.cpp:115-124](src/ui/header.cpp#L115) — flagged as
placeholders in [src/ui/header.h:5](src/ui/header.h#L5) ("wired to real data in
steps 6 and 8").

- **WiFi icon** — `LV_SYMBOL_WIFI` drawn statically; never reflects real
  connection state. *Done:* driven by `wifi_time` state in step 8.
- ~~**Bell icon**~~ — *Removed (step 12):* replaced by a `LV_SYMBOL_KEYBOARD`
  status icon (same slot, between SD and clock) that dims when no CardKB is on
  the I2C bus, driven by `cardkb_present()` / `header_refresh_kb()`.
- **Clock** — hardcoded `"--:--"`, never updated. No RTC on this board.
  *Done:* NTP sync (step 8) + an `lv_timer` tick; also a "Sync time" Settings
  action since time is lost on every power-off.
- SD icon is the only one that already reflects real state (`sd_ok()` +
  background health check).

---

## 🔧 Serial-only debug controls that need real UI

The Serial console (`pump_serial` in [src/main.cpp:38](src/main.cpp#L38)) is the
only way to reach these. Keys are documented at
[src/main.cpp:6](src/main.cpp#L6).

- ~~**`M` = force SD remount.**~~ ✅ Now also **Settings › Refresh SD card**
  ([src/apps/settings.cpp](src/apps/settings.cpp) `act_sd_refresh`) — same
  `sd_remount()` + `header_refresh_sd()` pair. The Serial `M` key stays as a
  console convenience.
- ~~**`C` = recalibrate touch.**~~ ✅ Now also **Settings › Calibrate
  touchscreen** ([src/apps/settings.cpp](src/apps/settings.cpp) `act_calibrate`)
  → `touch_calibrate_start()`, the same entry point [src/main.cpp:136](src/main.cpp#L136)
  runs on first boot when NVS has no stored calibration.
- **`X` = clear stored calibration.** [src/main.cpp:78](src/main.cpp#L78) →
  `touch_cal_clear()`, then asks for a reboot. Pure debug affordance; probably
  stays Serial-only (or hides behind a Settings "reset" long-press).
- **Whole keypad input source is a Serial stub.**
  [src/hal/keypad.cpp](src/hal/keypad.cpp) + `pump_serial` map WASD / arrows /
  Enter / Q (and a verbatim text mode for the notes editor). *Done:* step 12 —
  swap in the real M5Stack CardKB I2C poll driver (probe `0x5F`, emit discrete
  PRESSED/RELEASED). Nothing downstream should change
  ([src/hal/keypad.h:5](src/hal/keypad.h#L5)).

---

## 📦 Launcher tiles with no app behind them

[src/ui/launcher.cpp](src/ui/launcher.cpp) — 7 tiles across paged 3×2 grids.
`tile_activated_cb` now dispatches NOTES / FILES / BOOKS / CALC / SETTINGS /
PAINT; only MEDIA still hits `default: break` after logging
`launcher: activate <AppId>`.

- **SETTINGS** (step 8) — **built, not hardware-verified**
  ([src/apps/settings.cpp](src/apps/settings.cpp) + [settings_screens.cpp](src/apps/settings_screens.cpp)):
  static `kItems[]` menu → Theme, Brightness, Speaker test, Calibrate touchscreen,
  Refresh SD card, Storage (used/total bar + a bounded per-app file count),
  About (chip/flash/heap/SDK/LVGL/build spec sheet), Restart (confirm modal).
  Still owed: **WiFi join + NVS creds** and **NTP "Sync time"** — both blocked on
  the on-screen keyboard / text-entry path, so deferred together. Auto-brightness
  (LDR) would be a toggle on the Brightness screen.
- **CALC** (step 11) — **built** ([src/apps/calculator.cpp](src/apps/calculator.cpp)),
  not yet hardware-verified. `lv_btnmatrix` keypad + an immediate-execution
  four-function evaluator (`+ − * /`, decimal, `AC` / `DEL` / `=`, repeat-`=`),
  right-aligned result display, div-by-zero / non-finite → "Error". ASCII `*` `/`
  glyphs (the `×` `÷` code points aren't in the bundled Montserrat range). Not
  built: parenthesised expressions, `%`, `±`, history.
- **MEDIA** — beyond v1 scope. `APP_MEDIA` already routes audio/video/image
  extensions in [src/apps/apps.cpp](src/apps/apps.cpp) but nothing
  consumes them; the tile just exercises the layout at capacity.
- **PAINT** (out of original v1 scope, user-requested) — **built, not
  hardware-verified** ([src/apps/paint.cpp](src/apps/paint.cpp)). 7th tile, so the
  launcher now has a page 2. Notes-shaped: the tile opens a flat `.pnt` file list
  (`+` = new); a row opens the canvas editor. Known-simple by choice: **fixed
  full-screen canvas** (no resize / zoom / scroll), **16-colour fixed palette**,
  **no undo**, `flood` is a **bounded** scanline fill (seed stack `CH*4`,
  partial-not-crash if it overflows), square brush stamps only, Clear has no
  confirm. An empty `.pnt` from `+` (or a size-mismatched one) opens blank. Also
  openable from FILES (`.pnt` → `APP_PAINT`).
- CLAUDE.md step 7 wants the `launcher: activate` **log replaced with real
  dispatch** once screens exist.

---

## 📦 File manager — incomplete

- **No delete / rename / move.** [src/apps/files.cpp](src/apps/files.cpp) only
  dispatches a tapped file to its viewer. CLAUDE.md step 9: "delete/rename in the
  file manager itself still TODO".
- **Flat, no folder navigation.** FILES is now `browse_dirs=false` like
  Notes/Books/Paint — it walks the whole card and lists every file, no folder
  rows, no descending. `browse_dirs=true` + `scan_dir()` still exist in
  `filelist.cpp` if per-folder browsing is ever wanted back.
- **File-list caps (post-virtualization).** `filelist.cpp` now renders through a
  recycled ~7-widget pool, so the LVGL object pool no longer limits row count.
  The scan still caps at **`kMaxRows`=600 files / `kMaxDirs`=40 dirs /
  `kScanBudget`=40000 entries** and an 18 KB packed-name buffer — a card with
  more than 600 listable files (or a very deep tree) still won't show them all,
  and `do_scan()` is a blocking whole-card walk (~1 s+ at `SD_SPI_HZ`=1 MHz on a
  big card, no "Scanning…" state). Truly unbounded access needs streaming the
  directory per scroll instead of holding it — deliberately out of scope.
- **Virtualized-list edges to check on hardware.** `filelist.cpp`'s manual
  scroll (`s_content` spacer + `LV_EVENT_SCROLL`/`SCROLL_END` rebind,
  `ensure_visible` snap): confirm LVGL's native scrollbar range tracks the
  spacer, that a fast touch fling stays smooth (annotation SD I/O is suppressed
  mid-fling, filled on `SCROLL_END`), and that the focus highlight follows the
  viewport on a drag rather than stranding on a recycled widget.
- **Unknown file types give no on-screen feedback.**
  [src/apps/files.cpp:14](src/apps/files.cpp#L14) — logs
  `files: <path> -> NONE (no viewer)` to Serial and does nothing visible.
  *Done:* a toast / disabled-row affordance.

---

## 📖 Reader (books) — known rough edges

- **PDF text extraction is best-effort only.**
  [src/format/pdf.cpp:3](src/format/pdf.cpp#L3),
  [src/format/pdf.h](src/format/pdf.h) — brute-force `obj` scan, FlateDecode,
  `Tj/TJ/'/"` ops, WinAnsi bytes, **no ToUnicode CMap** (subset fonts garble),
  no `/Kids` walk, no layout/images. Scanned PDFs → `BX_NO_TEXT` ("scanned").
  Accepted trade-off "on a device with no room for a real PDF stack".
- **HTML stripper is not a conforming parser.**
  [src/format/html_text.cpp](src/format/html_text.cpp) — ~1 KB streaming
  tag/entity strip. Fine for clean EPUB XHTML; odd markup may leak or over-strip.
- **Progress-bar widget in the loading overlay is unused.**
  [src/apps/reader.cpp:223](src/apps/reader.cpp#L223) — `s_ov_bar` is created then
  kept hidden; "kept for a future chunked-extract progress on very large
  chapters". Message text alone is the feedback today.
- **Non-Latin glyphs fall back to the LVGL placeholder box.**
  [tools/fonts/README.md:22](tools/fonts/README.md#L22) — the three reader faces
  only cover Latin + typographic punctuation. Cyrillic/Greek/CJK render as `▯`.
- **Nav stack is at its ceiling on the reader path.**
  [src/ui/nav.cpp:15](src/ui/nav.cpp#L15) — `s_stack[4]`; launcher → books list →
  reader → settings menu is exactly 4 deep. Any further nested level (a sub-menu,
  a modal in the reader) needs the stack bumped.

- **Progress readout is a bare chapter counter.**
  [src/reader/book_cache.cpp](src/reader/book_cache.cpp) `book_chapter_label()` —
  `(chapter+1)/chapters`, shown on the Books list (between title and type badge)
  and in the reader header. Exact but coarse: no page-within-chapter, no
  whole-book %, and "chapter" == spine item / PDF page, so front-matter and
  cover items inflate the total. Deliberate — it must run once per Books-list
  row with zero SD I/O. *Done (maybe):* a finer indicator (page-in-chapter, or a
  length-weighted % using the EPUB spine's uncompressed sizes from the ZIP
  central directory + a `pos.offset` fraction).

---

## ✏️ Notes editor — caps & workarounds

- **8 KB hard cap; larger files open read-only (head only).**
  [src/apps/notes_editor.cpp:15](src/apps/notes_editor.cpp#L15) — LVGL keeps the
  whole `lv_textarea` buffer in the 48 KB `LV_MEM` pool, so above `kMaxBytes` the
  save icon is dimmed and autosave is off
  ([src/apps/notes_editor.cpp:178](src/apps/notes_editor.cpp#L178)).
  *Done (someday):* a streaming / paged editor that doesn't hold the file in RAM.
- **Paged-scroll heuristic is a slow-LCD workaround.**
  [src/apps/notes_editor.cpp:125](src/apps/notes_editor.cpp#L125) — `page_snap()`
  jumps a whole page and forces `LV_ANIM_OFF` to avoid per-keystroke repaints on
  the SPI panel. Works, but it's a compromise vs. smooth scrolling.

---

## ⚙️ Config values that are provisional (need a real board to settle)

All in [include/config.h](include/config.h).

- **`SD_SPI_HZ` = 1 MHz** ([config.h:64](include/config.h#L64)) — dropped from the
  4 MHz default to tolerate marginal cards / a sagging 3V3 rail. Real fix is a
  better microSD + 10k pull-ups on MISO/MOSI/CS + bulk cap at the socket; a few
  board+card combos are actually *steadier* at 4/20 MHz. Re-tune on hardware.
- **`TOUCH_CAL_*` + `TOUCH_INVERT_X/Y`** ([config.h:29](include/config.h#L29)) —
  fallback seed values only; the on-screen 5-point calibration writes the real
  affine fit to NVS. Invert flags start `0/0` — "flip whichever axis tracks
  backwards" after the stage-4 drag test.
- **`SCREEN_ROTATION` = 1** ([config.h:104](include/config.h#L104)) — diagnostic
  tool reported 3; corrected by hand on this unit. Re-verify if the panel ever
  looks 180° off.
- **`TOUCH_USE_IRQ` = 1** ([config.h:52](include/config.h#L52)) — set to 0 if this
  clone floats PENIRQ (pointer stuck pressed).
- ~~**Backlight PWM on GPIO21 not implemented.**~~ ✅ [src/hal/backlight.cpp](src/hal/backlight.cpp)
  — LEDC ch7, 5 kHz / 8-bit on `PIN_TFT_BL`, level 5–100 % persisted to
  `NVS_KEY_BRIGHT`, restored at boot in `main.cpp` (`backlight_init()` after
  `display_init()`). Driven live by **Settings › Brightness**. `BACKLIGHT_MIN_PCT`
  (5) floor so the screen can't be blacked out. *Not tuned on hardware* — check the
  low end is still readable and there's no visible flicker at 5 kHz.

---

## 🔌 Hardware defined in config but unused so far

Pins are in [include/config.h](include/config.h); no driver code touches them yet.

- **M5Stack CardKB** — I2C pins + addr reserved
  ([config.h:96](include/config.h#L96)); boot probe + poll driver is step 12.
  Until then, keypad = Serial stub (see above).
- **Light sensor (LDR, GPIO34)** — planned use: LDR reading on the About screen,
  auto-brightness toggle on Settings › Brightness. Not read anywhere yet.
- **Speaker (GPIO26)** — [src/hal/sound.cpp](src/hal/sound.cpp) now drives it
  (LEDC ch4 tone generator, non-blocking `lv_timer` note sequencer). Only user so
  far is **Settings › Speaker test** (`sound_jingle()`, a 7-note arpeggio). No UI
  click sounds, no alarms, no MEDIA playback, no volume control (it's a bare
  square wave — a series resistor / RC low-pass on the piezo is the hardware TODO).
- **RGB status LED (GPIO4/16/17, active-LOW)** — no status-LED behaviour wired.
- **No RTC** — time is lost on power-off; accepted limitation, needs a "Sync
  time" action in Settings rather than an assumed-correct clock.

---

## 🧪 Built but never run on hardware

From CLAUDE.md's progress notes — flash and verify before building further on top:

- Steps **5** (dual-input scaffold), **6** (SD mount + shared file-list screen),
  **9** (Books reader), **10** (Notes editor) are all "built, not yet
  hardware-verified".
- **Paint app** ([src/apps/paint.cpp](src/apps/paint.cpp)) — built, not
  hardware-verified. Watch on a real board: (1) the **~32 KB `malloc`** for the
  full-bleed 320×204 `LV_IMG_CF_INDEXED_4BIT` canvas buffer — `alloc_buf()` logs
  `free heap` and aborts the open if it fails; confirm it fits alongside LVGL+SD.
  (2) dirty-rect repaint latency on the SPI LCD during a fast drag. (3) the
  centred brush icon uses `LV_SYMBOL_EDIT` (a pencil) — LVGL has no paintbrush
  glyph; a small custom bitmap would read better. (4) the brush-menu **Rename**
  collapses the menu into the rename modal via a single `lv_async_call` because
  the nav stack (launcher > list > editor > menu) is already at its 4-level
  ceiling — no room to push the modal on top. (5) `LV_USE_CANVAS` was flipped
  `0 → 1` in [include/lv_conf.h](include/lv_conf.h#L211).
- **Heap not measured at step 6** — CLAUDE.md's Verification section wants
  `ESP.getFreeHeap()` logged at the end of stages 3 / 6 / 8 against the
  ~100–180 KB budget. `main.cpp` logs it, but no real-board number is recorded.
- RAM-audit behaviour to re-check on hardware: flat Notes/Books walk cap
  (12 dirs / 48 rows), calibration `malloc` of the ~250-byte state block.

---

## 📄 Doc drift

- **`src/ui/touch_debug.cpp` doesn't exist.** CLAUDE.md ("Critical files" and
  step 4) describes a `touch_debug.cpp` follow-finger overlay as the post-cal
  sanity check, but there is no such file in `src/`. Either it was never
  committed or the doc is stale — resolve one way or the other.

---

## 🗂️ Mock / staging data (not a bug — just don't ship it as-is)

- **[sdcard/](sdcard/)** — staging mirror of what should live on the microSD
  card. Not part of the PlatformIO build. `book quotes.txt`, `grocery list.txt`,
  `ideas.txt`, `meeting notes.txt`, `scratch.txt`, `todo.txt` are mock notes with
  hand-set mtimes so the Name/Recent sort orders differ.
- **[sdcard/todo.txt](sdcard/todo.txt)** doubles as a real checklist — keep it in
  sync with this file or fold it in.
