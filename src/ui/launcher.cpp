#include "launcher.h"
#include "theme.h"
#include "nav.h"
#include "header.h"
#include "config.h"
#include "apps/apps.h"
#include "apps/notes.h"
#include "apps/files.h"
#include "apps/books.h"
#include "apps/settings.h"
#include "apps/calculator.h"
#include "apps/paint.h"
#include <Arduino.h>
#include <lvgl.h>
#include <stdint.h>
#include <string.h>

// Launcher tile roster. NOTES / FILES / CALC / SETTINGS are the user-approved
// v1 apps; BOOKS (epub etc.) and MEDIA (audio/video/images) are placeholders
// for later - they fill out the 3x2 grid and exercise the layout at capacity.
// The AppId ties each tile to the file-type dispatch table in apps/apps.cpp.
// NOTES / FILES / BOOKS / CALC open real screens; MEDIA / SETTINGS still log.
struct AppEntry {
  const char *icon; // LVGL built-in symbol
  const char *title;
  AppId id;
};

static const AppEntry kApps[] = {
    {LV_SYMBOL_EDIT, "NOTES", APP_NOTES},
    {LV_SYMBOL_DIRECTORY, "FILES", APP_FILES},
    {LV_SYMBOL_FILE, "BOOKS", APP_BOOKS},
    {LV_SYMBOL_VIDEO, "MEDIA", APP_MEDIA},
    {LV_SYMBOL_PLUS, "CALC", APP_CALC},
    {LV_SYMBOL_SETTINGS, "SETTINGS", APP_SETTINGS},
    {LV_SYMBOL_IMAGE, "PAINT", APP_PAINT},
};

// Explicit 3x2 layout = 6 tiles per page. When the roster outgrows one page the
// launcher pages through 3x2 grids and the page nav *cycles continuously*:
// arrow RIGHT off the right edge advances a page (past the last page wraps to
// the first), LEFT off the left edge steps back the same way - so every page
// carries the same tile grid ("the array") and there is no dead end. UP/DOWN
// still wrap within the current page (nav.cpp's grid model). Touch turns a page
// with a horizontal swipe. With <= 6 apps there is one page and none of the
// paging code runs.
static constexpr int kGridCols = 3;
static constexpr int kGridRows = 2;
static constexpr int kTilesPerPage = kGridCols * kGridRows;
static constexpr int kAppCount = (int)(sizeof(kApps) / sizeof(kApps[0]));
static constexpr int kPageCount = (kAppCount + kTilesPerPage - 1) / kTilesPerPage;

static constexpr lv_coord_t kTileW = 94;
static constexpr lv_coord_t kTileH = 90;
static constexpr lv_coord_t kGridPad = 10; // gap between tiles, both axes
static constexpr lv_coord_t kGridW = kGridCols * kTileW + (kGridCols - 1) * kGridPad;
static constexpr lv_coord_t kGridH = kGridRows * kTileH + (kGridRows - 1) * kGridPad;

static lv_obj_t *s_grid = nullptr;
static int s_page = 0;

// Page turns are always deferred through lv_async_call: a turn deletes and
// rebuilds every tile, and the trigger is normally a key/gesture event on one
// of those very tiles. Requests coalesce - the last one queued before the async
// fires wins; s_req_page is absolute (already wrapped is fine).
static int s_req_page = 0;
static bool s_req_focus_last = false;
static bool s_req_queued = false;

static void request_page(int page, bool focus_last);

static int tiles_on_page(int page) {
  const int n = kAppCount - page * kTilesPerPage;
  return n > kTilesPerPage ? kTilesPerPage : n;
}

// Step the page by a relative amount, accumulating across presses that land in
// the same frame (three quick RIGHTs = +3, wrapped) by measuring from the
// already-queued target rather than the still-current page.
static void request_page_rel(int delta, bool focus_last) {
  if (kPageCount <= 1) return;
  const int base = s_req_queued ? s_req_page : s_page;
  request_page(base + delta, focus_last);
}

// LVGL v8 fonts are fixed pre-rendered sizes (no continuous scaling), so
// "scale to fit" is approximated: shorter titles get the bigger of our two
// body fonts, longer ones drop to the smaller font and are allowed to wrap
// within the tile's width instead of overflowing it.
static void set_tile_title(lv_obj_t *label, const char *text, lv_coord_t max_w) {
  const lv_font_t *font = (strlen(text) <= 5) ? &lv_font_montserrat_16 : &lv_font_montserrat_14;
  lv_obj_set_style_text_font(label, font, 0);
  lv_obj_set_width(label, max_w);
  lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_text(label, text);
}

// Fires for both a finger tap and a keypad ENTER on the focused tile - the
// unified activation path the whole input model exists to provide. Apps that
// don't have a screen yet just log (full dispatch table fills in over
// stages 8-11).
static void tile_activated_cb(lv_event_t *e) {
  AppId id = (AppId)(intptr_t)lv_event_get_user_data(e);
  Serial.printf("launcher: activate %s\n", app_id_name(id));
  switch (id) {
    case APP_NOTES: notes_open(); break;
    case APP_FILES: files_open(); break;
    case APP_BOOKS: books_open(); break;
    case APP_CALC: calculator_open(); break;
    case APP_SETTINGS: settings_open(); break;
    case APP_PAINT: paint_open(); break;
    default: break; // MEDIA not built yet
  }
}

// LV_EVENT_KEY preprocess handler: runs before nav.cpp's own grid handler so a
// page turn at the grid edge preempts its within-page wrap (lv_event_stop_-
// processing). Only LEFT/RIGHT page; UP/DOWN fall through to nav.cpp.
static void tile_page_key_cb(lv_event_t *e) {
  if (kPageCount <= 1) return;
  const uint32_t key = lv_event_get_key(e);
  if (key != LV_KEY_LEFT && key != LV_KEY_RIGHT) return;

  const int idx = lv_obj_get_index(lv_event_get_target(e)); // 0..tiles_on_page-1
  const int col = idx % kGridCols;
  const bool at_right = (col == kGridCols - 1) || (idx == tiles_on_page(s_page) - 1);
  const bool at_left = (col == 0);

  if (key == LV_KEY_RIGHT && at_right) {
    request_page_rel(+1, /*focus_last=*/false);
    lv_event_stop_processing(e);
  } else if (key == LV_KEY_LEFT && at_left) {
    request_page_rel(-1, /*focus_last=*/true);
    lv_event_stop_processing(e);
  }
}

static lv_obj_t *make_tile(lv_obj_t *parent, const AppEntry &app) {
  lv_obj_t *tile = lv_obj_create(parent);
  lv_obj_remove_style_all(tile);
  lv_obj_add_style(tile, theme_style_tile(), 0);
  // Applied automatically by LVGL whenever this tile holds focus (keypad or
  // touch) - the animated focus ring from the theme.
  lv_obj_add_style(tile, theme_style_tile_focused(), LV_STATE_FOCUSED);
  lv_obj_set_size(tile, kTileW, kTileH);
  lv_obj_clear_flag(tile, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(tile, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(tile, tile_activated_cb, LV_EVENT_CLICKED, (void *)(intptr_t)app.id);
  nav_add(tile);
  // Grid-edge page turn - added after nav_add so it sits alongside nav.cpp's
  // key handler; PREPROCESS makes it the first to see the key.
  lv_obj_add_event_cb(tile, tile_page_key_cb,
                      (lv_event_code_t)(LV_EVENT_KEY | LV_EVENT_PREPROCESS), nullptr);

  lv_obj_t *icon = lv_label_create(tile);
  lv_label_set_text(icon, app.icon);
  lv_obj_set_style_text_font(icon, &lv_font_montserrat_24, 0);
  lv_obj_set_style_text_color(icon, g_palette.accent2, 0);
  lv_obj_align(icon, LV_ALIGN_TOP_MID, 0, 6);

  lv_obj_t *title = lv_label_create(tile);
  lv_obj_set_style_text_color(title, g_palette.accent2, 0);
  set_tile_title(title, app.title, kTileW - 12);
  lv_obj_align(title, LV_ALIGN_BOTTOM_MID, 0, -6);

  return tile;
}

// Rebuild the grid for `page` and land focus on it. Continuous cycle: the page
// index is normalized into [0, kPageCount) so +1 past the last page wraps to 0
// and -1 before the first wraps to the last. Used for the first render and
// every turn - one code path. The grid packs tiles START/START into a
// fixed-size 3x2 block, so tile N always sits in the same one of the 6 slots -
// a short last page just fills from the top-left like the home page.
static void show_page(int page, bool focus_last) {
  page = ((page % kPageCount) + kPageCount) % kPageCount;
  s_page = page;

  nav_reset_level();
  lv_obj_clean(s_grid);
  nav_set_grid_cols(kGridCols);

  const int start = page * kTilesPerPage;
  const int end = start + tiles_on_page(page);
  lv_obj_t *first = nullptr;
  lv_obj_t *last = nullptr;
  for (int i = start; i < end; i++) {
    lv_obj_t *tile = make_tile(s_grid, kApps[i]);
    if (!first) first = tile;
    last = tile;
  }

  // Land the focus ring on a real tile so keypad nav has a starting point and
  // the launcher looks "alive" - the first tile on a forward turn, the last on
  // a backward (LEFT-edge) turn so the cursor doesn't jump across the page.
  lv_obj_t *f = (focus_last && last) ? last : first;
  if (f) lv_group_focus_obj(f);
}

static void apply_page_async(void *) {
  s_req_queued = false;
  show_page(s_req_page, s_req_focus_last);
}

static void request_page(int page, bool focus_last) {
  if (kPageCount <= 1) return;
  s_req_page = page;
  s_req_focus_last = focus_last;
  if (!s_req_queued) {
    s_req_queued = true;
    lv_async_call(apply_page_async, nullptr);
  }
}

// Horizontal swipe anywhere on the launcher = page turn (the touch equivalent
// of the arrow-key edge-wrap). Gestures bubble up from the tiles to the screen.
static void scr_gesture_cb(lv_event_t *e) {
  LV_UNUSED(e);
  if (kPageCount <= 1) return;
  const lv_dir_t d = lv_indev_get_gesture_dir(lv_indev_get_act());
  if (d == LV_DIR_LEFT)
    request_page_rel(+1, /*focus_last=*/false);
  else if (d == LV_DIR_RIGHT)
    request_page_rel(-1, /*focus_last=*/true);
}

void launcher_build() {
  lv_obj_t *scr = lv_scr_act();
  lv_obj_add_style(scr, theme_style_screen_bg(), 0);
  lv_obj_set_style_pad_all(scr, 0, 0);
  lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(scr, scr_gesture_cb, LV_EVENT_GESTURE, nullptr);

  // Shared status bar - "ESPOS" at home, no back chevron.
  header_create(scr, "ESPOS", nullptr);

  // --- App tile grid: a fixed 3x2 block of kTileW x kTileH tiles, centred in
  // the area below the header. The container is sized to exactly the block
  // (+2px horizontal slack so an exact-fit third column never wraps) and packs
  // tiles START/START, so tile N always lands in the same one of the 6 slots no
  // matter how many tiles the current page carries. Row-major add order matches
  // nav's grid model. show_page() fills it. ---
  s_grid = lv_obj_create(scr);
  lv_obj_remove_style_all(s_grid);
  lv_obj_set_size(s_grid, kGridW + 2, kGridH);
  lv_obj_set_pos(s_grid, (SCREEN_W - kGridW) / 2,
                 HEADER_H + (SCREEN_H - HEADER_H - kGridH) / 2);
  lv_obj_set_flex_flow(s_grid, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_flex_align(s_grid, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
  lv_obj_set_style_pad_all(s_grid, 0, 0);
  lv_obj_set_style_pad_row(s_grid, kGridPad, 0);
  lv_obj_set_style_pad_column(s_grid, kGridPad, 0);
  lv_obj_clear_flag(s_grid, LV_OBJ_FLAG_SCROLLABLE);

  nav_set_grid_cols(kGridCols);
  show_page(0, /*focus_last=*/false);
}
