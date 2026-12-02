#include "ui/filelist.h"
#include "ui/header.h"
#include "ui/nav.h"
#include "ui/theme.h"
#include "hal/sd.h"
#include "util/path.h"
#include "config.h"
#include <Arduino.h>
#include <Preferences.h>
#include <SD.h>
#include <ctype.h>
#include <lvgl.h>
#include <stdlib.h>
#include <string.h>

namespace {

enum { SORT_NAME = 0, SORT_RECENT = 1 };

// --- virtualized list -------------------------------------------------
// The scan can hold up to kMaxRows files card-wide, but only kPoolN row
// *widgets* ever exist - they are recycled as the viewport scrolls, so the
// LVGL object pool (LV_MEM_SIZE) no longer caps how many files show (it used
// to: ~4 widgets/row, so 48 rows was already a big chunk of the 48 KB pool).
// Row metadata is packed - basenames live NUL-joined in one shared s_names[]
// buffer and a row stores a uint32 offset into it; directories are interned
// once in s_dirs[]. The three scan buffers are malloc'd while the screen is
// open (~31 KB total) and freed on close, so nothing is resident when no list
// is up. Truly unbounded access (thousands of files) would need to stream the
// directory on every scroll instead of holding it - out of scope here; 600 is
// "the whole card" for a PDA.
const int kMaxRows = 600;
const int kMaxDirs = 40;
const int kNamePool = 18 * 1024;
const int kPathMax = 144;      // one full path from the card root
const int kScanBudget = 40000; // hard ceiling on entries examined in a walk

const lv_coord_t kBarH = 40;
const lv_coord_t kRowH = 38;
const lv_coord_t kViewH = SCREEN_H - HEADER_H - kBarH;
const int kPoolN = kViewH / kRowH + 3; // visible rows + fling slack

// The scroll spacer is kMaxRows*kRowH tall and lv_coord_t is int16 here
// (LV_USE_LARGE_COORD=0). Keep the product well under 32767 if kMaxRows grows.
static_assert((long)kMaxRows * kRowH < 30000,
              "s_content height would overflow lv_coord_t");

// A row holds only a uint32 offset into s_names[] plus its interned dir index
// and byte size - ~16 bytes, so kMaxRows of them is ~9.5 KB. row_name()/
// row_path() rebuild the text on demand. `size` is captured from the open File
// during the scan so row_annotate never has to re-open the file to size it.
struct Row {
  uint32_t name_off; // into s_names[]
  uint32_t mtime;
  uint32_t size;     // bytes (0 for a directory)
  uint16_t dir;      // into s_dirs[]
  bool is_dir;
};

// One recycled viewport row. Fixed child set (icon / name / annotation / badge)
// so a rebind is just set-text + show/hide, never create/delete.
struct PoolRow {
  lv_obj_t *btn;
  lv_obj_t *icon;
  lv_obj_t *name;
  lv_obj_t *note;
  lv_obj_t *badge;
  int li;           // logical row currently shown, or -1
  int ann_li;       // logical row s_ann was computed for, or -1
  char ann[16];     // cached annotation (row_annotate does SD I/O - don't repeat it)
};

const FileListCfg *s_cfg = nullptr;
lv_obj_t *s_root = nullptr;
lv_obj_t *s_list = nullptr;    // scrollable viewport
lv_obj_t *s_content = nullptr; // full-height spacer -> defines the scroll range
lv_obj_t *s_sort_btn = nullptr;
lv_obj_t *s_sort_lbl = nullptr;
lv_obj_t *s_header = nullptr;
lv_obj_t *s_empty = nullptr;
lv_obj_t *s_bar = nullptr;  // bottom sort bar - also hosts the truncation notice
lv_obj_t *s_more = nullptr; // passive "some files not shown" read-out, when a cap bit
char s_dir[kPathMax];
uint8_t s_sort = SORT_NAME;

Row *s_rows = nullptr;
int s_rowN = 0;
char *s_names = nullptr;
int s_nameLen = 0;
char (*s_dirs)[kPathMax] = nullptr; // s_dirs[kMaxDirs][kPathMax]
int s_dirN = 0;
// A scan cap (rows / name pool / dir table / entry budget) bit and the walk
// stopped early - the list on screen is only part of the card. Storage's
// count_walk exposes the same thing as its `partial` flag; here it drives one
// passive footer line. Reset at the top of every do_scan().
bool s_truncated = false;

PoolRow s_pool[kPoolN];
int s_first = 0; // logical index shown by s_pool[0]
int s_sel = 0;   // logical selection (keypad highlight)

// row_annotate does SD I/O (Books opens meta.bin + pos.bin per row). Running it
// inline in bind_row stalled render()/scroll for a beat on a big list. Instead
// the rows paint immediately with no badge and this timer fills a few pool
// slots per tick, so the "N/M" badges pop in over ~1 s without blocking touch
// or keypad. Armed from bind_row when a bound slot still needs its annotation;
// stops itself once every visible slot is filled.
lv_timer_t *s_ann_timer = nullptr;
const int kAnnPerTick = 4;
const uint32_t kAnnTickMs = 60;

// --- helpers -----------------------------------------------------------

void parent_path(char *dir) {
  char *s = strrchr(dir, '/');
  if (!s) return;
  if (s == dir)
    dir[1] = '\0'; // stay at "/"
  else
    *s = '\0';
}

const char *row_name(const Row &r) { return s_names + r.name_off; }

// Pack a basename into the shared buffer, returning its offset or -1 if full.
int name_intern(const char *bn) {
  int len = (int)strlen(bn) + 1;
  if (s_nameLen + len > kNamePool) return -1;
  int off = s_nameLen;
  memcpy(s_names + off, bn, len);
  s_nameLen += len;
  return off;
}

// Add a directory to the table and return its index, or -1 if it is full. The
// walk visits each dir once, so no dedup is needed.
int dir_intern(const char *path) {
  if (s_dirN >= kMaxDirs) {
    s_truncated = true; // can't descend further -> deeper files won't be listed
    return -1;
  }
  strlcpy(s_dirs[s_dirN], path, kPathMax);
  return s_dirN++;
}

// Rebuild a row's full path from its containing directory + basename.
void row_path(const Row &r, char *out, size_t cap) {
  path_join(out, cap, s_dirs[r.dir], row_name(r));
}

// --- persistence -----------------------------------------------------

void load_sort() {
  Preferences p;
  if (p.begin(NVS_NAMESPACE, true)) {
    s_sort = p.getUChar(s_cfg->nvs_sort_key, SORT_NAME);
    p.end();
  }
  if (s_sort != SORT_NAME && s_sort != SORT_RECENT) s_sort = SORT_NAME;
}
void save_sort() {
  Preferences p;
  if (p.begin(NVS_NAMESPACE, false)) {
    p.putUChar(s_cfg->nvs_sort_key, s_sort);
    p.end();
  }
}

// --- scan + sort ---------------------------------------------------

int cmp_rows(const void *a, const void *b) {
  const Row *x = (const Row *)a, *y = (const Row *)b;
  if (x->is_dir != y->is_dir) return x->is_dir ? -1 : 1; // folders first
  if (s_sort == SORT_RECENT && x->mtime != y->mtime)
    return x->mtime < y->mtime ? 1 : -1; // newest first
  int c = filename_cmp(row_name(*x), row_name(*y));
  return c ? c : filename_cmp(s_dirs[x->dir], s_dirs[y->dir]); // same name -> by dir
}

bool skip_entry(const char *bn, bool is_dir) {
  if (*bn == '.') return true; // dotfiles / macOS junk
  if (is_dir && strcmp(bn, "System Volume Information") == 0) return true;
  return false;
}

void add_row(const char *bn, int dir_idx, uint32_t mtime, uint32_t size,
             bool is_dir) {
  if (s_rowN >= kMaxRows) {
    s_truncated = true;
    return;
  }
  int off = name_intern(bn);
  if (off < 0) { // name pool full -> stop taking rows
    s_truncated = true;
    return;
  }
  Row &r = s_rows[s_rowN++];
  r.name_off = (uint32_t)off;
  r.dir = (uint16_t)dir_idx;
  r.mtime = mtime;
  r.size = size;
  r.is_dir = is_dir;
}

// File-manager view: one directory (s_dir), folders + files, no recursion.
void scan_dir() {
  int di = dir_intern(s_dir); // s_dirs[0]; every row here shares it
  if (di < 0) return;
  File d = SD.open(s_dir);
  if (!d || !d.isDirectory()) {
    if (d) d.close();
    return;
  }
  for (File f = d.openNextFile(); f && s_rowN < kMaxRows; f = d.openNextFile()) {
    const char *bn = path_base(f.name());
    bool dir = f.isDirectory();
    if (!skip_entry(bn, dir)) {
      bool keep = dir ? true
                      : (s_cfg->filter == APP_NONE ||
                         app_shows_file(s_cfg->filter, bn));
      if (keep)
        add_row(bn, di, (uint32_t)f.getLastWrite(),
                dir ? 0 : (uint32_t)f.size(), dir);
    }
    f.close();
  }
  d.close();
  if (s_rowN >= kMaxRows) s_truncated = true; // stopped before the dir ran out
}

// Flat view (Notes / Books / Paint / Files): walk the whole card breadth-first
// and keep every file the app's filter accepts, wherever it lives. s_dirs[]
// doubles as the BFS queue - a directory is interned when first seen and
// scanned when `head` reaches it, and every kept row points back at its slot.
// One dir handle open at a time; bounded by kMaxRows / kMaxDirs / kScanBudget.
void scan_recursive() {
  int budget = kScanBudget;
  dir_intern(s_cfg->root); // s_dirs[0]

  for (int head = 0; head < s_dirN && s_rowN < kMaxRows && budget > 0; head++) {
    File d = SD.open(s_dirs[head]);
    if (!d || !d.isDirectory()) {
      if (d) d.close();
      continue;
    }
    for (File f = d.openNextFile(); f && s_rowN < kMaxRows && budget-- > 0;
         f = d.openNextFile()) {
      const char *bn = path_base(f.name());
      bool dir_e = f.isDirectory();
      if (!skip_entry(bn, dir_e)) {
        if (dir_e) {
          char full[kPathMax];
          path_join(full, sizeof(full), s_dirs[head], bn);
          dir_intern(full); // table full -> just stops descending deeper
        } else if (s_cfg->filter == APP_NONE ||
                   app_shows_file(s_cfg->filter, bn)) {
          add_row(bn, head, (uint32_t)f.getLastWrite(), (uint32_t)f.size(),
                  false);
        }
      }
      f.close();
    }
    d.close();
  }
  // Ran out of row slots or entry budget with directories still unvisited /
  // entries still unread -> the card holds more than this list shows.
  if (s_rowN >= kMaxRows || budget <= 0) s_truncated = true;
}

void do_scan() {
  s_rowN = 0;
  s_dirN = 0;
  s_nameLen = 0;
  s_truncated = false;
  if (!sd_ok()) return;
  sd_busy_touch(4000); // a full-card walk at 1 MHz can take a second+
  if (s_cfg->browse_dirs)
    scan_dir();
  else
    scan_recursive();
  qsort(s_rows, s_rowN, sizeof(Row), cmp_rows);
}

// --- breadcrumb path in the header --------------------------------

// Crumb segments are sliced out of one scratch buffer instead of eight fixed
// 40-char cells: seg 0 = app title, seg 1.. = each folder below the app root,
// packed NUL-separated with s_crumb_ptr[] pointing in.
char s_crumb_buf[192];
const char *s_crumb_ptr[8];
int s_crumb_n = 0;

void build_crumbs() {
  char *w = s_crumb_buf;
  const char *const end = s_crumb_buf + sizeof(s_crumb_buf);
  s_crumb_n = 0;

  size_t n0 = strlcpy(w, s_cfg->title, (size_t)(end - w));
  if (n0 >= (size_t)(end - w)) n0 = (size_t)(end - w) - 1;
  s_crumb_ptr[s_crumb_n++] = w;
  w += n0 + 1;

  const char *p = s_dir;
  if (strcmp(s_cfg->root, "/") != 0) p += strlen(s_cfg->root);
  while (*p && s_crumb_n < 8 && w < end - 1) {
    while (*p == '/') ++p;
    if (!*p) break;
    const char *start = p;
    while (*p && *p != '/') ++p;
    size_t len = (size_t)(p - start);
    size_t room = (size_t)(end - w) - 1;
    if (len > room) len = room;
    memcpy(w, start, len);
    w[len] = '\0';
    s_crumb_ptr[s_crumb_n++] = w;
    w += len + 1;
  }
}

void rescan_async(void *);
void close_async(void *);

// A crumb was clicked. idx 0 = root; deeper idx = that folder. Clicking the
// crumb you're already on does nothing - except at the root crumb, which then
// leaves the app (like clicking the title on an app's home screen).
void on_crumb(int idx) {
  build_crumbs();
  if (idx < 0 || idx >= s_crumb_n) return;

  char target[128];
  strlcpy(target, s_cfg->root, sizeof(target));
  for (int k = 1; k <= idx; k++) {
    char joined[128];
    path_join(joined, sizeof(joined), target, s_crumb_ptr[k]);
    strlcpy(target, joined, sizeof(target));
  }

  if (strcmp(target, s_dir) == 0) {
    if (idx == 0) lv_async_call(close_async, nullptr); // home crumb, already home
    return;
  }
  strlcpy(s_dir, target, sizeof(s_dir));
  lv_async_call(rescan_async, nullptr);
}

void update_crumbs() {
  if (!s_header) return;
  build_crumbs();
  header_set_crumbs(s_header, s_crumb_ptr, s_crumb_n, on_crumb);
}

// --- empty state ------------------------------------------------

// Centered placeholder logo + message when the list has no rows. The logo box
// is a stand-in for a real bitmap later.
void show_empty_state() {
  s_empty = lv_obj_create(s_root);
  lv_obj_remove_style_all(s_empty);
  lv_obj_clear_flag(s_empty, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(s_empty, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
  lv_obj_set_flex_flow(s_empty, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(s_empty, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(s_empty, 16, 0);

  lv_obj_t *logo = lv_obj_create(s_empty);
  lv_obj_remove_style_all(logo);
  lv_obj_clear_flag(logo, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_size(logo, 84, 84);
  lv_obj_set_style_radius(logo, 16, 0);
  lv_obj_set_style_border_color(logo, g_palette.accent1, 0);
  lv_obj_set_style_border_width(logo, 4, 0);
  lv_obj_set_style_bg_color(logo, g_palette.accent1, 0);
  lv_obj_set_style_bg_opa(logo, LV_OPA_20, 0);
  lv_obj_t *lg = lv_label_create(logo);
  lv_label_set_text(lg, LV_SYMBOL_FILE);
  lv_obj_set_style_text_font(lg, &lv_font_montserrat_24, 0);
  lv_obj_set_style_text_color(lg, g_palette.accent2, 0);
  lv_obj_center(lg);

  lv_obj_t *msg = lv_label_create(s_empty);
  lv_label_set_text(msg, sd_ok() ? "Nothing here yet" : "No SD card");
  lv_obj_set_style_text_font(msg, &lv_font_montserrat_20, 0);
  lv_obj_set_style_text_color(msg, g_palette.accent2, 0);

  lv_obj_center(s_empty);
}

// --- viewport pool -------------------------------------------------

void style_row(lv_obj_t *btn) {
  lv_obj_set_style_bg_color(btn, g_palette.bg, 0);
  lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
  lv_obj_set_style_text_color(btn, g_palette.accent2, 0);
  lv_obj_set_style_bg_color(btn, g_palette.accent1, LV_STATE_FOCUSED);
  lv_obj_set_style_text_color(btn, g_palette.accent2, LV_STATE_FOCUSED);
}

void row_key_cb(lv_event_t *e);
void row_clicked(lv_event_t *e);
void row_focus_cb(lv_event_t *e);
void move_sel(int delta);
void focus_sel();
void paint_note(int k);
void annotate_arm();
void annotate_stop();

void build_pool() {
  for (int k = 0; k < kPoolN; k++) {
    PoolRow &p = s_pool[k];

    lv_obj_t *btn = lv_obj_create(s_list);
    lv_obj_remove_style_all(btn);
    lv_obj_set_size(btn, SCREEN_W, kRowH);
    lv_obj_set_flex_flow(btn, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(btn, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(btn, 10, 0);
    lv_obj_set_style_pad_column(btn, 8, 0);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(btn, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_HIDDEN);
    style_row(btn);
    // row_key_cb is registered BEFORE nav_add so it runs first and swallows the
    // arrows (this is a virtual list - nav's linear focus move would jump
    // between recycled widgets, not logical rows). ESC is left un-swallowed so
    // nav's own key_event_cb still lifts focus to the header.
    lv_obj_add_event_cb(btn, row_key_cb, LV_EVENT_KEY, (void *)(intptr_t)k);
    lv_obj_add_event_cb(btn, row_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)k);
    lv_obj_add_event_cb(btn, row_focus_cb, LV_EVENT_FOCUSED, (void *)(intptr_t)k);
    nav_add(btn);

    p.btn = btn;
    p.icon = lv_label_create(btn);

    p.name = lv_label_create(btn);
    lv_obj_set_flex_grow(p.name, 1);
    lv_label_set_long_mode(p.name, LV_LABEL_LONG_DOT);

    p.note = lv_label_create(btn);
    lv_obj_set_style_text_color(p.note, g_palette.accent1, 0);
    lv_obj_set_style_text_opa(p.note, LV_OPA_80, 0);

    p.badge = lv_label_create(btn);
    lv_obj_set_style_text_opa(p.badge, LV_OPA_50, 0);

    p.li = -1;
    p.ann_li = -1;
    p.ann[0] = '\0';
  }
}

void bind_row(int k) {
  PoolRow &p = s_pool[k];
  int li = s_first + k;

  if (li < 0 || li >= s_rowN) {
    lv_obj_add_flag(p.btn, LV_OBJ_FLAG_HIDDEN);
    p.li = -1;
    return;
  }
  Row &r = s_rows[li];
  lv_obj_clear_flag(p.btn, LV_OBJ_FLAG_HIDDEN);
  lv_obj_set_pos(p.btn, 0, li * kRowH);
  p.li = li;

  lv_label_set_text(p.icon, r.is_dir ? LV_SYMBOL_DIRECTORY : LV_SYMBOL_FILE);

  const char *nm = row_name(r);
  const char *dot = strrchr(nm, '.');
  if (s_cfg->strip_ext && !r.is_dir && dot && dot != nm) {
    char stem[96];
    size_t n = (size_t)(dot - nm);
    if (n >= sizeof(stem)) n = sizeof(stem) - 1;
    memcpy(stem, nm, n);
    stem[n] = '\0';
    lv_label_set_text(p.name, stem);
  } else {
    lv_label_set_text(p.name, nm);
  }

  // Annotation (Books: "N/M"). row_annotate does SD I/O, so it is NOT run here -
  // the row paints now with whatever is cached for this pool slot (blank if the
  // slot was just recycled onto this logical row) and annotate_tick fills a few
  // slots per tick in the background. paint_note() shows the badge only when the
  // cache is for THIS logical row, so a stale value is never displayed.
  paint_note(k);
  if (s_cfg->row_annotate && !r.is_dir && p.ann_li != li) annotate_arm();

  // Right-aligned uppercase type badge.
  if (s_cfg->show_type && !r.is_dir && dot && dot[1]) {
    char type[8];
    strlcpy(type, dot + 1, sizeof(type));
    for (char *c = type; *c; ++c) *c = (char)toupper((unsigned char)*c);
    lv_label_set_text(p.badge, type);
    lv_obj_clear_flag(p.badge, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(p.badge, LV_OBJ_FLAG_HIDDEN);
  }
}

// Show/hide pool slot k's badge from its cached annotation. Only paints when the
// cache belongs to the logical row the slot currently shows.
void paint_note(int k) {
  PoolRow &p = s_pool[k];
  if (p.li >= 0 && p.ann_li == p.li && p.ann[0]) {
    lv_label_set_text(p.note, p.ann);
    lv_obj_clear_flag(p.note, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_add_flag(p.note, LV_OBJ_FLAG_HIDDEN);
  }
}

void annotate_stop() {
  if (s_ann_timer) {
    lv_timer_del(s_ann_timer);
    s_ann_timer = nullptr;
  }
}

// Fill a few unresolved pool slots per tick so a big list paints instantly and
// its badges appear a beat later instead of the rows appearing a beat late.
void annotate_tick(lv_timer_t *) {
  if (!s_cfg || !s_cfg->row_annotate || !s_list) {
    annotate_stop();
    return;
  }
  if (lv_obj_is_scrolling(s_list)) return; // let a fling settle first
  int budget = kAnnPerTick;
  bool more = false;
  for (int k = 0; k < kPoolN; k++) {
    PoolRow &p = s_pool[k];
    if (p.li < 0 || p.li >= s_rowN || p.ann_li == p.li) continue;
    if (budget == 0) {
      more = true;
      break;
    }
    Row &r = s_rows[p.li];
    p.ann[0] = '\0';
    if (!r.is_dir) {
      char full[kPathMax];
      row_path(r, full, sizeof(full));
      if (!s_cfg->row_annotate(full, r.size, p.ann, sizeof(p.ann)))
        p.ann[0] = '\0';
    }
    p.ann_li = p.li;
    paint_note(k);
    budget--;
  }
  if (more)
    sd_busy_touch(1500);
  else
    annotate_stop();
}

void annotate_arm() {
  if (!s_ann_timer && s_cfg && s_cfg->row_annotate)
    s_ann_timer = lv_timer_create(annotate_tick, kAnnTickMs, nullptr);
}

void bind_all() {
  s_first = lv_obj_get_scroll_y(s_list) / kRowH;
  if (s_first < 0) s_first = 0;
  for (int k = 0; k < kPoolN; k++) bind_row(k);
}

// Scroll so logical row `li` is fully inside the viewport. Targets are snapped
// to kRowH so the top row is never half-clipped and s_sel - s_first stays a
// small index into the pool.
void ensure_visible(int li) {
  const int rows_vis = kViewH / kRowH; // whole rows that fit
  lv_coord_t top = lv_obj_get_scroll_y(s_list);
  lv_coord_t y0 = (lv_coord_t)(li * kRowH);
  if (y0 < top) {
    lv_obj_scroll_to_y(s_list, y0, LV_ANIM_OFF);
  } else if (y0 + kRowH > top + kViewH) {
    lv_coord_t target = (lv_coord_t)((li - rows_vis + 1) * kRowH);
    if (target < 0) target = 0;
    lv_obj_scroll_to_y(s_list, target, LV_ANIM_OFF);
  }
}

void focus_sel() {
  if (s_rowN == 0) {
    lv_group_focus_obj(s_sort_btn);
    return;
  }
  ensure_visible(s_sel); // may fire LV_EVENT_SCROLL -> bind_all
  bind_all();
  int k = s_sel - s_first;
  if (k >= 0 && k < kPoolN && s_pool[k].li == s_sel)
    lv_group_focus_obj(s_pool[k].btn);
}

void move_sel(int delta) {
  if (s_rowN == 0) return;
  int ns = s_sel + delta;
  if (ns < 0) ns = 0;
  if (ns >= s_rowN) { // past the last file -> drop to the sort button
    lv_group_focus_obj(s_sort_btn);
    return;
  }
  s_sel = ns;
  focus_sel();
}

void row_key_cb(lv_event_t *e) {
  switch (lv_event_get_key(e)) {
    case LV_KEY_UP:
    case LV_KEY_PREV:
      move_sel(-1);
      lv_event_stop_processing(e);
      break;
    case LV_KEY_DOWN:
    case LV_KEY_NEXT:
      move_sel(+1);
      lv_event_stop_processing(e);
      break;
    case LV_KEY_LEFT:
    case LV_KEY_RIGHT:
      lv_event_stop_processing(e); // no horizontal move in a list
      break;
    default:
      break; // ESC etc. -> nav's key_event_cb (lift to header)
  }
}

void row_focus_cb(lv_event_t *e) { // keep s_sel in step with a touch focus
  int k = (int)(intptr_t)lv_event_get_user_data(e);
  if (k >= 0 && k < kPoolN && s_pool[k].li >= 0) s_sel = s_pool[k].li;
}

void row_clicked(lv_event_t *e) {
  int k = (int)(intptr_t)lv_event_get_user_data(e);
  if (k < 0 || k >= kPoolN) return;
  int li = s_pool[k].li;
  if (li < 0 || li >= s_rowN) return;
  Row &r = s_rows[li];
  s_sel = li;
  if (r.is_dir) {
    row_path(r, s_dir, sizeof(s_dir));
    lv_async_call(rescan_async, nullptr);
    return;
  }
  if (s_cfg->on_open) {
    char full[kPathMax];
    row_path(r, full, sizeof(full));
    s_cfg->on_open(full);
  }
}

void on_scroll(lv_event_t *e) {
  if (!s_list) return;
  int first = lv_obj_get_scroll_y(s_list) / kRowH;
  if (first < 0) first = 0;
  bool moved = (first != s_first);
  if (!moved && lv_event_get_code(e) != LV_EVENT_SCROLL_END) return;
  s_first = first;
  for (int k = 0; k < kPoolN; k++) bind_row(k);
  // A finger drag/fling would leave the focus highlight stranded on a recycled
  // widget - keep it on the top visible row instead, so the selection tracks
  // the viewport (keypad nav then continues from there).
  if (lv_obj_is_scrolling(s_list) && s_rowN > 0) {
    s_sel = first < s_rowN ? first : s_rowN - 1;
    int k = s_sel - s_first;
    if (k >= 0 && k < kPoolN && s_pool[k].li == s_sel)
      lv_group_focus_obj(s_pool[k].btn);
  }
}

void sort_key_cb(lv_event_t *e) {
  switch (lv_event_get_key(e)) {
    case LV_KEY_UP:
    case LV_KEY_PREV:
      if (s_rowN > 0) focus_sel(); // back up into the list
      lv_event_stop_processing(e);
      break;
    case LV_KEY_DOWN:
    case LV_KEY_NEXT:
      if (s_rowN > 0) {
        s_sel = 0;
        lv_obj_scroll_to_y(s_list, 0, LV_ANIM_OFF);
        focus_sel();
      }
      lv_event_stop_processing(e);
      break;
    case LV_KEY_LEFT:
    case LV_KEY_RIGHT:
      lv_event_stop_processing(e);
      break;
    default:
      break; // ESC -> nav (lift to header)
  }
}

// --- render (rebind only - no widget churn) --------------------

void render() {
  update_crumbs();

  bool empty = (s_rowN == 0);
  if (empty && !s_empty) show_empty_state();
  if (!empty && s_empty) {
    lv_obj_del(s_empty);
    s_empty = nullptr;
  }

  // Truncation notice: a dimmed read-out pinned to the right of the sort bar,
  // shown only when a scan cap actually bit. Never nav_add'd - like the reader's
  // "N/M" it is a status line, not a focus target, so keypad nav still stops at
  // the last real row then the sort button.
  if (s_truncated && !s_more && s_bar) {
    s_more = lv_label_create(s_bar);
    lv_label_set_text(s_more, LV_SYMBOL_WARNING " Some files not shown");
    lv_obj_set_style_text_color(s_more, g_palette.accent2, 0);
    lv_obj_set_style_text_opa(s_more, LV_OPA_50, 0);
    lv_obj_clear_flag(s_more, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(s_more, LV_ALIGN_RIGHT_MID, -8, 0);
  }
  if (!s_truncated && s_more) {
    lv_obj_del(s_more);
    s_more = nullptr;
  }

  lv_obj_set_height(s_content, empty ? 1 : (lv_coord_t)(s_rowN * kRowH));
  lv_obj_update_layout(s_list); // settle the new scroll range before we scroll

  if (s_sel >= s_rowN) s_sel = empty ? 0 : s_rowN - 1;
  if (!empty) ensure_visible(s_sel);
  bind_all();

  nav_attach_header(s_header); // crumbs were rebuilt - re-collect them

  if (!empty) {
    int k = s_sel - s_first;
    if (k >= 0 && k < kPoolN && s_pool[k].li == s_sel)
      lv_group_focus_obj(s_pool[k].btn);
  } else {
    lv_group_focus_obj(s_sort_btn);
  }

  lv_label_set_text_fmt(s_sort_lbl, "Sort: %s",
                        s_sort == SORT_RECENT ? "Recent" : "Name");
}

// --- deferred actions (out of LVGL event context) ---------------

void rescan_async(void *) {
  do_scan();
  s_sel = 0;
  lv_obj_scroll_to_y(s_list, 0, LV_ANIM_OFF);
  s_first = 0;
  for (int k = 0; k < kPoolN; k++) s_pool[k].ann_li = -1;
  render();
}
void resort_async(void *) {
  qsort(s_rows, s_rowN, sizeof(Row), cmp_rows);
  s_sel = 0;
  lv_obj_scroll_to_y(s_list, 0, LV_ANIM_OFF);
  s_first = 0;
  for (int k = 0; k < kPoolN; k++) s_pool[k].ann_li = -1;
  render();
  if (s_sort_btn) lv_group_focus_obj(s_sort_btn); // stay on the button just pressed
}
void close_async(void *) {
  annotate_stop();
  nav_pop();
  if (s_root) {
    lv_obj_del(s_root);
    s_root = nullptr;
  }
  free(s_rows);
  free(s_names);
  free(s_dirs);
  s_rows = nullptr;
  s_names = nullptr;
  s_dirs = nullptr;
  s_list = s_content = s_sort_btn = s_sort_lbl = s_header = s_empty = nullptr;
  s_bar = s_more = nullptr;
  s_cfg = nullptr;
  Serial.println("filelist: closed");
}

// --- input handlers -------------------------------------------

void go_back() {
  if (s_cfg->browse_dirs && strcmp(s_dir, s_cfg->root) != 0 &&
      strcmp(s_dir, "/") != 0) {
    parent_path(s_dir);
    lv_async_call(rescan_async, nullptr);
  } else {
    lv_async_call(close_async, nullptr);
  }
}

void sort_clicked(lv_event_t *) {
  s_sort = (s_sort == SORT_NAME) ? SORT_RECENT : SORT_NAME;
  save_sort();
  lv_async_call(resort_async, nullptr);
}

// "+" header action (Notes / Paint): make an empty "untitled<new_ext>" in the
// current directory - uniquified with a " N" suffix - and hand it straight to
// on_open, exactly as if the user had tapped a freshly-appeared row. The file
// is created on the card now so it survives even if the viewer is left without a
// save; the viewer calls filelist_refresh() on close, so the new row is already
// in the list by the time the user is back here.
void new_note() {
  if (!s_cfg || !s_cfg->new_ext || !s_cfg->on_open) return;
  if (!sd_ok()) {
    Serial.println("filelist: new file ignored (no card)");
    return;
  }
  sd_busy_touch(1500);

  char leaf[80];
  char full[kPathMax];
  int n = 1;
  for (;; n++) {
    if (n == 1)
      snprintf(leaf, sizeof(leaf), "untitled%s", s_cfg->new_ext);
    else
      snprintf(leaf, sizeof(leaf), "untitled %d%s", n, s_cfg->new_ext);
    path_join(full, sizeof(full), s_dir, leaf);
    if (!SD.exists(full)) break;
    if (n >= 99) {
      Serial.println("filelist: too many untitled files");
      return;
    }
  }

  File f = SD.open(full, "w");
  if (!f) {
    Serial.printf("filelist: can't create %s\n", full);
    return;
  }
  f.close();
  Serial.printf("filelist: created %s\n", full);

  s_cfg->on_open(full);
}

} // namespace

void filelist_refresh(void) {
  if (!s_root) return; // nothing mounted - the next filelist_open() scans fresh
  // Synchronous so the rebuilt list is already on screen the instant the caller's
  // full-screen layer comes down. Call only from outside LVGL event dispatch.
  int keep = s_sel;
  do_scan();
  for (int k = 0; k < kPoolN; k++) s_pool[k].ann_li = -1;
  s_sel = (keep < s_rowN) ? keep : (s_rowN ? s_rowN - 1 : 0);
  render();
}

void filelist_open(const FileListCfg *cfg) {
  if (s_root) return; // one at a time
  s_cfg = cfg;
  strlcpy(s_dir, cfg->root, sizeof(s_dir));
  load_sort();

  s_rows = (Row *)malloc(sizeof(Row) * kMaxRows);
  s_names = (char *)malloc(kNamePool);
  s_dirs = (char (*)[kPathMax])malloc((size_t)kMaxDirs * kPathMax);
  if (!s_rows || !s_names || !s_dirs) {
    Serial.printf("filelist: OOM scan buffers (free heap %u) - not opening\n",
                  ESP.getFreeHeap());
    free(s_rows);
    free(s_names);
    free(s_dirs);
    s_rows = nullptr;
    s_names = nullptr;
    s_dirs = nullptr;
    s_cfg = nullptr;
    return;
  }
  s_rowN = s_dirN = s_nameLen = 0;
  s_first = s_sel = 0;

  s_root = lv_obj_create(lv_scr_act());
  lv_obj_remove_style_all(s_root);
  lv_obj_add_style(s_root, theme_style_screen_bg(), 0);
  lv_obj_set_size(s_root, SCREEN_W, SCREEN_H);
  lv_obj_set_pos(s_root, 0, 0);
  lv_obj_add_flag(s_root, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(s_root, LV_OBJ_FLAG_SCROLLABLE);

  s_header = header_create(s_root, cfg->title, go_back);
  if (cfg->new_ext) header_add_action(s_header, LV_SYMBOL_PLUS, new_note);

  // Scrollable viewport. Rows are absolutely positioned inside it; s_content is
  // a zero-width full-height spacer so LVGL's scroll range (and its native
  // scrollbar) span the whole logical list even though only kPoolN row widgets
  // exist.
  s_list = lv_obj_create(s_root);
  lv_obj_remove_style_all(s_list);
  lv_obj_set_pos(s_list, 0, HEADER_H);
  lv_obj_set_size(s_list, SCREEN_W, kViewH);
  lv_obj_set_style_bg_color(s_list, g_palette.bg, 0);
  lv_obj_set_style_bg_opa(s_list, LV_OPA_COVER, 0);
  lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(s_list, LV_SCROLLBAR_MODE_AUTO);
  // remove_style_all nuked the default scrollbar style - restore a thin one so
  // touch users get a position affordance on a long list.
  lv_obj_set_style_bg_color(s_list, g_palette.accent2, LV_PART_SCROLLBAR);
  lv_obj_set_style_bg_opa(s_list, LV_OPA_40, LV_PART_SCROLLBAR);
  lv_obj_set_style_width(s_list, 4, LV_PART_SCROLLBAR);
  lv_obj_set_style_radius(s_list, 2, LV_PART_SCROLLBAR);
  lv_obj_set_style_pad_right(s_list, 2, LV_PART_SCROLLBAR);
  lv_obj_add_event_cb(s_list, on_scroll, LV_EVENT_SCROLL, nullptr);
  lv_obj_add_event_cb(s_list, on_scroll, LV_EVENT_SCROLL_END, nullptr);

  s_content = lv_obj_create(s_list);
  lv_obj_remove_style_all(s_content);
  lv_obj_set_size(s_content, 1, 1);
  lv_obj_set_pos(s_content, 0, 0);
  lv_obj_clear_flag(s_content, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

  lv_obj_t *bar = lv_obj_create(s_root);
  s_bar = bar;
  lv_obj_remove_style_all(bar);
  lv_obj_add_style(bar, theme_style_status_bar(), 0);
  lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_TOP, 0);
  lv_obj_set_size(bar, SCREEN_W, kBarH);
  lv_obj_align(bar, LV_ALIGN_BOTTOM_MID, 0, 0);
  lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);

  s_sort_btn = lv_btn_create(bar);
  lv_obj_set_height(s_sort_btn, kBarH - 10);
  lv_obj_align(s_sort_btn, LV_ALIGN_LEFT_MID, 4, 0);
  lv_obj_add_event_cb(s_sort_btn, sort_key_cb, LV_EVENT_KEY, nullptr);
  lv_obj_add_event_cb(s_sort_btn, sort_clicked, LV_EVENT_CLICKED, nullptr);
  s_sort_lbl = lv_label_create(s_sort_btn);
  lv_obj_center(s_sort_lbl);

  nav_push(go_back);
  build_pool();        // kPoolN recycled row widgets, each nav_add'd
  nav_add(s_sort_btn); // always the last nav stop

  do_scan();
  render();

  Serial.printf(
      "filelist: opened %s (%s) - %d rows, %d dirs, %d name bytes, %d widgets\n",
      cfg->title, s_dir, s_rowN, s_dirN, s_nameLen, kPoolN);
}
