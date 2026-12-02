#include "apps/paint.h"
#include "apps/apps.h"
#include "ui/header.h"
#include "ui/modal.h"
#include "ui/nav.h"
#include "ui/theme.h"
#include "ui/filelist.h"
#include "hal/sd.h"
#include "hal/keypad.h"
#include "util/path.h"
#include "config.h"

#include <Arduino.h>
#include <SD.h>
#include <lvgl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

// ======================================================================
// Paint has two screens, exactly like Notes:
//   * paint_open()        - the shared file-list screen (src/ui/filelist)
//                           showing every .pnt on the card; "+" makes a new
//                           one. This is what the launcher PAINT tile opens.
//   * paint_editor_open() - a full-screen canvas editor for one .pnt, opened
//                           from a list row, the "+" action, or the file
//                           manager. Saves in place to the path it was given.
// ======================================================================

namespace {

// --- canvas geometry ----------------------------------------------------
// Full-bleed: the whole screen below the status bar. INDEXED_4BIT - the
// palette is only 16 colours so 4 bpp is lossless, and it halves the buffer
// to ~32 KB (64 B palette prefix + 160 B/row * 204 rows). malloc'd on open,
// freed on close; alloc_buf() logs free heap and aborts the open if it can't
// get it, so this stays the app's entire RAM cost (no PSRAM on this board).
const int CW = SCREEN_W;            // 320
const int CH = SCREEN_H - HEADER_H; // 204
const int CX = 0;
const int CY = HEADER_H;
const int STRIDE = (CW + 1) >> 1;   // 160 bytes/row - LVGL's 4-bit packing
const size_t PAL_BYTES = 4 * 16;    // sizeof(lv_color32_t) * 16
const size_t BUF_BYTES = PAL_BYTES + (size_t)STRIDE * CH;

// Index 0 = "paper": a fresh / cleared canvas and what Erase paints.
const uint32_t kPalette[16] = {
    0xFFFFFF, 0x000000, 0x555555, 0xB0B0B0, 0xE53935, 0xF57C00, 0xFDD835,
    0x43A047, 0x00897B, 0x1E88E5, 0x1A237E, 0x8E24AA, 0xD81B60, 0xF48FB1,
    0x6D4C41, 0xFFF3C4,
};
const uint8_t PAPER = 0;

enum Brush { BR_DRAW = 0, BR_FILL = 1, BR_ERASE = 2 };
const char *const kBrushName[3] = {"Draw", "Fill", "Erase"};
const int kSizeMin = 1, kSizeMax = 40, kSizeStep = 2;

// --- editor state ---------------------------------------------------
char s_path[192] = "";       // the .pnt being edited - save writes here
lv_obj_t *s_root = nullptr;
lv_obj_t *s_hdr = nullptr;
lv_obj_t *s_save_ic = nullptr;
lv_obj_t *s_canvas = nullptr;
lv_obj_t *s_cursor = nullptr; // keypad paint cursor
uint8_t *s_buf = nullptr;
uint8_t *s_pix = nullptr;     // s_buf + PAL_BYTES
bool s_dirty = false;

int s_size = 8;              // brush diameter, px
int s_color = 1;            // palette index 0..15 (default black)
Brush s_brush = BR_DRAW;

int s_cx = CW / 2, s_cy = CH / 2; // keypad cursor, canvas-local
bool s_pen = false;               // keypad pen-down (n/a for BR_FILL)

bool s_drag = false;              // pointer stroke in progress
int s_lx = 0, s_ly = 0;           // last pointer sample, canvas-local

bool s_da = false;               // accumulated dirty box valid?
int s_dx1, s_dy1, s_dx2, s_dy2;  // ...its bounds, canvas-local

// menu / rename-modal widgets
lv_obj_t *s_menu = nullptr;
lv_obj_t *s_menu_size_sl = nullptr;
lv_obj_t *s_menu_size_lbl = nullptr;
lv_obj_t *s_menu_brush[3] = {nullptr};
lv_obj_t *s_menu_sw[16] = {nullptr};

lv_obj_t *s_rn_root = nullptr;
lv_obj_t *s_rn_field = nullptr;

// --- fwd decls ----------------------------------------------------
void editor_build(const char *path);
void paint_leave();
void paint_close_async(void *);
void update_cursor();
void menu_open();
void menu_close();
void menu_open_async(void *);
void menu_close_async(void *);
void menu_refresh();
void rename_from_menu_async(void *);
void rename_open_async(void *);
void rename_close_async(void *);
void rename_commit();
void rename_cancel();
bool do_save();

// --- pixel + dirty-rect helpers -------------------------------
// 4-bit packing (LVGL layout): high nibble = even x, low nibble = odd x.
inline uint8_t px_get(int x, int y) {
  uint8_t b = s_pix[y * STRIDE + (x >> 1)];
  return (x & 1) ? (b & 0x0F) : (b >> 4);
}
inline void px_set(int x, int y, uint8_t v) {
  uint8_t *p = &s_pix[y * STRIDE + (x >> 1)];
  if (x & 1) *p = (*p & 0xF0) | (v & 0x0F);
  else *p = (*p & 0x0F) | ((v & 0x0F) << 4);
}

void mark(int x1, int y1, int x2, int y2) {
  if (x1 < 0) x1 = 0;
  if (y1 < 0) y1 = 0;
  if (x2 > CW - 1) x2 = CW - 1;
  if (y2 > CH - 1) y2 = CH - 1;
  if (x1 > x2 || y1 > y2) return;
  if (!s_da) {
    s_dx1 = x1; s_dy1 = y1; s_dx2 = x2; s_dy2 = y2;
    s_da = true;
  } else {
    if (x1 < s_dx1) s_dx1 = x1;
    if (y1 < s_dy1) s_dy1 = y1;
    if (x2 > s_dx2) s_dx2 = x2;
    if (y2 > s_dy2) s_dy2 = y2;
  }
}

// Repaint only the touched sub-rect - a full-canvas invalidate per pointer
// move is a visible stutter on this SPI LCD.
void flush_dirty() {
  if (!s_da || !s_canvas) return;
  lv_area_t cc;
  lv_obj_get_content_coords(s_canvas, &cc);
  lv_area_t a = {(lv_coord_t)(cc.x1 + s_dx1), (lv_coord_t)(cc.y1 + s_dy1),
                 (lv_coord_t)(cc.x1 + s_dx2), (lv_coord_t)(cc.y1 + s_dy2)};
  lv_obj_invalidate_area(s_canvas, &a);
  s_da = false;
}

// --- drawing primitives --------------------------------------
void stamp(int cx, int cy) {
  int s = s_size;
  int lo = s / 2, hi = s - lo - 1;
  uint8_t v = (s_brush == BR_ERASE) ? PAPER : (uint8_t)s_color;
  int x1 = cx - lo, y1 = cy - lo, x2 = cx + hi, y2 = cy + hi;
  for (int y = y1; y <= y2; y++) {
    if (y < 0 || y >= CH) continue;
    for (int x = x1; x <= x2; x++) {
      if (x < 0 || x >= CW) continue;
      px_set(x, y, v);
    }
  }
  mark(x1, y1, x2, y2);
  s_dirty = true;
}

void stamp_line(int x0, int y0, int x1, int y1) {
  int dx = x1 - x0, dy = y1 - y0;
  int n = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
  if (n == 0) { stamp(x1, y1); return; }
  for (int i = 0; i <= n; i++)
    stamp(x0 + (int)lroundf((float)dx * i / n),
          y0 + (int)lroundf((float)dy * i / n));
}

// Scanline flood fill over the index buffer. Bounded seed stack (span-starts
// only, so O(rows) live entries); if it caps, the fill just stops - partial,
// never a crash. Matches the project's "bounded walk" discipline.
void flood(int sx, int sy) {
  if (sx < 0 || sx >= CW || sy < 0 || sy >= CH) return;
  uint8_t target = px_get(sx, sy);
  uint8_t repl = (s_brush == BR_ERASE) ? PAPER : (uint8_t)s_color;
  if (target == repl) return;

  const int CAP = CH * 4;
  int *st = (int *)malloc(sizeof(int) * 2 * CAP);
  if (!st) { stamp(sx, sy); return; }
  int sp = 0;
  st[0] = sx; st[1] = sy; sp = 1;

  while (sp > 0) {
    sp--;
    int x = st[sp * 2], y = st[sp * 2 + 1];
    if (px_get(x, y) != target) continue;
    int xl = x, xr = x;
    while (xl > 0 && px_get(xl - 1, y) == target) xl--;
    while (xr < CW - 1 && px_get(xr + 1, y) == target) xr++;
    for (int i = xl; i <= xr; i++) px_set(i, y, repl);
    for (int ny = y - 1; ny <= y + 1; ny += 2) {
      if (ny < 0 || ny >= CH) continue;
      bool run = false;
      for (int i = xl; i <= xr; i++) {
        if (px_get(i, ny) == target) {
          if (!run && sp < CAP) { st[sp * 2] = i; st[sp * 2 + 1] = ny; sp++; }
          run = true;
        } else {
          run = false;
        }
      }
    }
  }
  free(st);
  mark(0, 0, CW - 1, CH - 1);
  s_dirty = true;
  Serial.println("paint: fill");
}

// --- canvas input ------------------------------------------
// Touch: press/drag paints (or floods for BR_FILL). Guarded to the pointer
// device so a keypad ENTER (which also arrives here as PRESSED) is ignored.
void canvas_pointer(lv_event_t *e) {
  lv_indev_t *in = lv_indev_get_act();
  if (!in || lv_indev_get_type(in) != LV_INDEV_TYPE_POINTER) return;
  lv_point_t p;
  lv_indev_get_point(in, &p);
  lv_area_t cc;
  lv_obj_get_content_coords(s_canvas, &cc);
  int x = p.x - cc.x1, y = p.y - cc.y1;
  if (x < 0) x = 0;
  if (x > CW - 1) x = CW - 1;
  if (y < 0) y = 0;
  if (y > CH - 1) y = CH - 1;

  switch (lv_event_get_code(e)) {
    case LV_EVENT_PRESSED:
      if (s_brush == BR_FILL) { flood(x, y); flush_dirty(); return; }
      s_drag = true;
      s_lx = x; s_ly = y;
      stamp(x, y);
      flush_dirty();
      break;
    case LV_EVENT_PRESSING:
      if (!s_drag) return;
      stamp_line(s_lx, s_ly, x, y);
      s_lx = x; s_ly = y;
      flush_dirty();
      break;
    case LV_EVENT_RELEASED:
      s_drag = false;
      break;
    default:
      break;
  }
}

// Keypad ENTER on the focused canvas: toggle pen-down, or flood for BR_FILL.
// (A finger tap also emits CLICKED - guarded out by device type.)
void canvas_clicked(lv_event_t *) {
  lv_indev_t *in = lv_indev_get_act();
  if (!in || lv_indev_get_type(in) != LV_INDEV_TYPE_KEYPAD) return;
  if (s_brush == BR_FILL) { flood(s_cx, s_cy); flush_dirty(); return; }
  s_pen = !s_pen;
  if (s_pen) { stamp(s_cx, s_cy); flush_dirty(); }
  update_cursor();
}

// Arrow keys walk the keypad cursor; while pen-down they paint as they go.
// ESC is left for nav.cpp (lift focus to the header). The canvas is the only
// content nav stop, so nav's own key handler no-ops on arrows here.
void canvas_key(lv_event_t *e) {
  uint32_t k = lv_event_get_key(e);
  int step = s_size / 2;
  if (step < 2) step = 2;
  int nx = s_cx, ny = s_cy;
  if (k == LV_KEY_LEFT) nx -= step;
  else if (k == LV_KEY_RIGHT) nx += step;
  else if (k == LV_KEY_UP) ny -= step;
  else if (k == LV_KEY_DOWN) ny += step;
  else return;
  if (nx < 0) nx = 0;
  if (nx > CW - 1) nx = CW - 1;
  if (ny < 0) ny = 0;
  if (ny > CH - 1) ny = CH - 1;
  if (s_pen && s_brush != BR_FILL) {
    stamp_line(s_cx, s_cy, nx, ny);
    flush_dirty();
  }
  s_cx = nx; s_cy = ny;
  update_cursor();
}

void canvas_focus(lv_event_t *e) {
  if (lv_event_get_code(e) == LV_EVENT_DEFOCUSED) s_pen = false;
  update_cursor();
}

void update_cursor() {
  if (!s_cursor) return;
  bool show = s_canvas && !s_menu && !s_rn_root &&
              lv_obj_has_state(s_canvas, LV_STATE_FOCUSED);
  if (!show) {
    lv_obj_add_flag(s_cursor, LV_OBJ_FLAG_HIDDEN);
    return;
  }
  int s = s_size;
  if (s < 10) s = 10;
  lv_obj_clear_flag(s_cursor, LV_OBJ_FLAG_HIDDEN);
  lv_obj_set_size(s_cursor, s, s);
  lv_obj_set_pos(s_cursor, CX + s_cx - s / 2, CY + s_cy - s / 2);
  lv_obj_set_style_border_color(
      s_cursor, s_pen ? g_palette.accent1 : g_palette.accent2, 0);
  lv_obj_move_foreground(s_cursor);
}

// --- .pnt load / save --------------------------------------
// header: "ESPP" | u16 ver(=2) | u16 w | u16 h | u8 bpp(4) | u8 ncol(16) | 16*RGB
const int PNT_HDR = 60;

void write_hdr(uint8_t *h) {
  memcpy(h, "ESPP", 4);
  h[4] = 2; h[5] = 0; // version 2 = full-screen, 4 bpp
  h[6] = CW & 0xFF; h[7] = CW >> 8;
  h[8] = CH & 0xFF; h[9] = CH >> 8;
  h[10] = 4; h[11] = 16;
  for (int i = 0; i < 16; i++) {
    h[12 + i * 3] = kPalette[i] >> 16;
    h[13 + i * 3] = (kPalette[i] >> 8) & 0xFF;
    h[14 + i * 3] = kPalette[i] & 0xFF;
  }
}

bool do_save() {
  if (!s_path[0] || !sd_ok()) {
    Serial.println("paint: save skipped (no path / no card)");
    return false;
  }
  sd_busy_touch(2000);
  char tmp[200];
  snprintf(tmp, sizeof(tmp), "%s.tmp", s_path);

  File f = SD.open(tmp, "w");
  if (!f) {
    Serial.printf("paint: can't open %s\n", tmp);
    return false;
  }
  uint8_t hdr[PNT_HDR];
  write_hdr(hdr);
  bool ok = f.write(hdr, PNT_HDR) == PNT_HDR;
  size_t total = (size_t)STRIDE * CH, off = 0;
  while (ok && off < total) {
    size_t n = total - off > 512 ? 512 : total - off;
    ok = f.write(s_pix + off, n) == n;
    off += n;
  }
  f.close();
  if (!ok) {
    Serial.printf("paint: short write to %s\n", tmp);
    SD.remove(tmp);
    return false;
  }
  SD.remove(s_path);
  if (!SD.rename(tmp, s_path)) {
    Serial.printf("paint: rename %s -> %s failed\n", tmp, s_path);
    return false;
  }
  s_dirty = false;
  Serial.printf("paint: saved %s (%u bytes)\n", s_path,
                (unsigned)(PNT_HDR + total));
  return true;
}

void load_pnt(const char *path) {
  File f = SD.open(path, "r");
  if (!f) {
    Serial.printf("paint: can't open %s\n", path);
    return;
  }
  size_t sz = f.size();
  if (sz == 0) { // a fresh file from the list's "+" action
    f.close();
    Serial.printf("paint: new painting %s\n", path);
    return;
  }
  uint8_t hdr[PNT_HDR];
  if (f.read(hdr, PNT_HDR) != PNT_HDR || memcmp(hdr, "ESPP", 4) != 0 ||
      hdr[4] != 2) {
    Serial.println("paint: unrecognised .pnt - opening blank");
    f.close();
    return;
  }
  int w = hdr[6] | (hdr[7] << 8), h = hdr[8] | (hdr[9] << 8);
  if (w != CW || h != CH) {
    Serial.printf("paint: %dx%d != %dx%d - opening blank\n", w, h, CW, CH);
    f.close();
    return;
  }
  for (int i = 0; i < 16 && i < hdr[11]; i++) {
    uint32_t rgb = ((uint32_t)hdr[12 + i * 3] << 16) |
                   ((uint32_t)hdr[13 + i * 3] << 8) | hdr[14 + i * 3];
    lv_canvas_set_palette(s_canvas, i, lv_color_hex(rgb));
  }
  size_t total = (size_t)STRIDE * CH, off = 0;
  while (off < total) {
    int n = f.read(s_pix + off, total - off > 512 ? 512 : total - off);
    if (n <= 0) break;
    off += n;
  }
  f.close();
  if (off != total) {
    Serial.printf("paint: short read %u/%u\n", (unsigned)off, (unsigned)total);
    memset(s_pix + off, 0, total - off);
  }
  Serial.printf("paint: loaded %s\n", path);
}

// --- save-icon flash (same cue as the notes editor) -----------
void restore_ic_cb(lv_timer_t *) {
  if (s_save_ic) lv_obj_set_style_text_color(s_save_ic, g_palette.accent2, 0);
}
void flash_save_icon() {
  if (!s_save_ic) return;
  lv_obj_set_style_text_color(s_save_ic, g_palette.accent1, 0);
  lv_timer_t *t = lv_timer_create(restore_ic_cb, 350, nullptr);
  lv_timer_set_repeat_count(t, 1);
}

void on_save_tap() {
  if (do_save()) flash_save_icon();
}

// --- open / build ------------------------------------------
bool alloc_buf() {
  s_buf = (uint8_t *)malloc(BUF_BYTES);
  if (!s_buf) {
    Serial.printf("paint: malloc %u failed (free heap %u) - aborting open\n",
                  (unsigned)BUF_BYTES, ESP.getFreeHeap());
    return false;
  }
  s_pix = s_buf + PAL_BYTES;
  memset(s_buf, 0, BUF_BYTES); // palette prefix + every pixel -> index 0 (paper)
  return true;
}

void editor_build(const char *path) {
  if (s_root) return; // one editor at a time
  if (!path || !*path || !sd_ok()) {
    Serial.println("paint: editor open ignored (no path / no card)");
    return;
  }
  Serial.printf("paint: opening %s (free heap %u)\n", path, ESP.getFreeHeap());
  if (!alloc_buf()) return;

  strlcpy(s_path, path, sizeof(s_path));
  s_dirty = s_pen = s_drag = false;
  s_cx = CW / 2; s_cy = CH / 2;
  s_size = 8; s_color = 1; s_brush = BR_DRAW;

  s_root = lv_obj_create(lv_scr_act());
  lv_obj_remove_style_all(s_root);
  lv_obj_add_style(s_root, theme_style_screen_bg(), 0);
  lv_obj_set_size(s_root, SCREEN_W, SCREEN_H);
  lv_obj_set_pos(s_root, 0, 0);
  lv_obj_add_flag(s_root, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(s_root, LV_OBJ_FLAG_SCROLLABLE);

  // header: back chevron (left) + centred brush icon (opens the brush menu) +
  // save icon (right). header_add_action must run while the right-side icon
  // cluster is still the last header child, i.e. before header_center_cluster.
  s_hdr = header_create(s_root, "", paint_leave);
  s_save_ic = header_add_action(s_hdr, LV_SYMBOL_SAVE, on_save_tap);
  lv_obj_t *cluster = header_center_cluster(s_hdr);
  lv_obj_t *brush_ic = lv_label_create(cluster);
  lv_label_set_text(brush_ic, LV_SYMBOL_EDIT); // closest built-in glyph to a brush
  lv_obj_set_style_text_color(brush_ic, g_palette.accent2, 0);
  lv_obj_set_ext_click_area(brush_ic, 10);
  lv_obj_add_event_cb(
      brush_ic, [](lv_event_t *) { menu_open(); }, LV_EVENT_CLICKED, nullptr);
  header_mark_nav(s_hdr, brush_ic);

  s_canvas = lv_canvas_create(s_root);
  lv_canvas_set_buffer(s_canvas, s_buf, CW, CH, LV_IMG_CF_INDEXED_4BIT);
  for (int i = 0; i < 16; i++)
    lv_canvas_set_palette(s_canvas, i, lv_color_hex(kPalette[i]));
  lv_obj_set_pos(s_canvas, CX, CY);
  lv_obj_set_style_pad_all(s_canvas, 0, 0);
  lv_obj_set_style_border_width(s_canvas, 0, 0);
  lv_obj_add_flag(s_canvas, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(s_canvas, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(s_canvas, canvas_pointer, LV_EVENT_PRESSED, nullptr);
  lv_obj_add_event_cb(s_canvas, canvas_pointer, LV_EVENT_PRESSING, nullptr);
  lv_obj_add_event_cb(s_canvas, canvas_pointer, LV_EVENT_RELEASED, nullptr);
  lv_obj_add_event_cb(s_canvas, canvas_clicked, LV_EVENT_CLICKED, nullptr);
  lv_obj_add_event_cb(s_canvas, canvas_focus, LV_EVENT_FOCUSED, nullptr);
  lv_obj_add_event_cb(s_canvas, canvas_focus, LV_EVENT_DEFOCUSED, nullptr);

  s_cursor = lv_obj_create(s_root);
  lv_obj_remove_style_all(s_cursor);
  lv_obj_set_style_border_color(s_cursor, g_palette.accent2, 0);
  lv_obj_set_style_border_width(s_cursor, 1, 0);
  lv_obj_add_flag(s_cursor, LV_OBJ_FLAG_HIDDEN);
  lv_obj_clear_flag(s_cursor, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(s_cursor, LV_OBJ_FLAG_SCROLLABLE);

  load_pnt(s_path);
  lv_obj_invalidate(s_canvas);

  nav_push(paint_leave);
  nav_add(s_canvas); // sole content stop; arrows drive the keypad cursor
  lv_obj_add_event_cb(s_canvas, canvas_key, LV_EVENT_KEY, nullptr);
  lv_group_focus_obj(s_canvas);
  nav_attach_header(s_hdr); // ESC lifts to chevron / save / brush
  update_cursor();

  Serial.printf("paint: opened %s (free heap %u)\n", s_path, ESP.getFreeHeap());
}

void paint_close_async(void *) {
  if (!s_root) return;
  if (s_dirty) do_save(); // autosave in place, like the notes editor
  nav_pop();
  lv_obj_del(s_root);
  s_root = s_hdr = s_save_ic = s_canvas = s_cursor = nullptr;
  free(s_buf);
  s_buf = s_pix = nullptr;
  s_path[0] = '\0';
  filelist_refresh(); // the PAINT list underneath re-scans in place
  Serial.printf("paint: closed (free heap %u)\n", ESP.getFreeHeap());
}

void paint_leave() { lv_async_call(paint_close_async, nullptr); }

// --- settings menu (mirrors the reader's menu model) ------------
void menu_mark(lv_obj_t *b, bool on) {
  if (!b) return;
  lv_obj_set_style_bg_color(b, on ? g_palette.accent1
                                  : lv_color_lighten(g_palette.bg, 30),
                            0);
}

lv_obj_t *menu_section(lv_obj_t *panel, const char *caption) {
  lv_obj_t *sec = lv_obj_create(panel);
  lv_obj_remove_style_all(sec);
  lv_obj_set_size(sec, lv_pct(100), LV_SIZE_CONTENT);
  lv_obj_clear_flag(sec, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(sec, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
  lv_obj_set_flex_flow(sec, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(sec, 5, 0);

  lv_obj_t *cap = lv_label_create(sec);
  lv_label_set_text(cap, caption);
  lv_obj_set_style_text_color(cap, g_palette.accent2, 0);
  lv_obj_set_style_text_opa(cap, LV_OPA_60, 0);

  lv_obj_t *row = lv_obj_create(sec);
  lv_obj_remove_style_all(row);
  lv_obj_set_size(row, lv_pct(100), LV_SIZE_CONTENT);
  lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(row, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(row, 6, 0);
  lv_obj_set_style_pad_row(row, 6, 0);
  return row;
}

lv_obj_t *menu_btn(lv_obj_t *row, const char *text, lv_event_cb_t cb,
                   intptr_t tag) {
  lv_obj_t *b = lv_btn_create(row);
  lv_obj_set_height(b, 32);
  lv_obj_set_style_pad_hor(b, 9, 0);
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)tag);
  lv_obj_t *l = lv_label_create(b);
  lv_label_set_text(l, text);
  lv_obj_center(l);
  nav_add(b);
  nav_focus_ring(b, 2);
  return b;
}

lv_obj_t *menu_wide_btn(lv_obj_t *panel, const char *text, lv_event_cb_t cb) {
  lv_obj_t *b = lv_btn_create(panel);
  lv_obj_set_width(b, lv_pct(100));
  lv_obj_set_height(b, 32);
  lv_obj_set_style_bg_color(b, lv_color_lighten(g_palette.bg, 30), 0);
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *l = lv_label_create(b);
  lv_label_set_text(l, text);
  lv_obj_center(l);
  nav_add(b);
  nav_focus_ring(b, 2);
  return b;
}

void set_size_val(int v) {
  if (v < kSizeMin) v = kSizeMin;
  if (v > kSizeMax) v = kSizeMax;
  s_size = v;
  if (s_menu_size_sl) lv_slider_set_value(s_menu_size_sl, v, LV_ANIM_OFF);
  menu_refresh();
  update_cursor();
}

// nav_slider_add step callback: LEFT/RIGHT tune the brush size by kSizeStep.
// The arrow swallow + UP/DOWN -> PREV/NEXT rewrite live in nav_slider_add.
void size_step_cb(int dir, void *) { set_size_val(s_size + dir * kSizeStep); }

void size_val_cb(lv_event_t *) { // touch drag
  if (!s_menu_size_sl) return;
  s_size = lv_slider_get_value(s_menu_size_sl);
  menu_refresh();
  update_cursor();
}
void brush_cb(lv_event_t *e) {
  s_brush = (Brush)(intptr_t)lv_event_get_user_data(e);
  menu_refresh();
}
void swatch_cb(lv_event_t *e) {
  s_color = (int)(intptr_t)lv_event_get_user_data(e);
  if (s_brush == BR_ERASE) s_brush = BR_DRAW; // picking a colour implies drawing
  menu_refresh();
}
void clear_cb(lv_event_t *) {
  memset(s_pix, 0, (size_t)STRIDE * CH);
  lv_obj_invalidate(s_canvas);
  s_dirty = true;
  Serial.println("paint: cleared");
}
void rename_cb(lv_event_t *) {
  // Collapse the menu into the rename modal at the same nav depth - the nav
  // stack has no room for menu + modal both pushed (launcher > list > editor >
  // menu is already at the 4-level ceiling).
  lv_async_call(rename_from_menu_async, nullptr);
}

void menu_refresh() {
  if (s_menu_size_lbl) lv_label_set_text_fmt(s_menu_size_lbl, "%d px", s_size);
  for (int i = 0; i < 3; i++) menu_mark(s_menu_brush[i], s_brush == i);
  for (int i = 0; i < 16; i++) {
    if (!s_menu_sw[i]) continue;
    bool on = s_color == i;
    lv_obj_set_style_border_color(
        s_menu_sw[i], on ? g_palette.accent1 : lv_color_hex(0x808080), 0);
    lv_obj_set_style_border_width(s_menu_sw[i], on ? 3 : 2, 0);
  }
}

void menu_open() {
  if (s_menu || s_rn_root) return;
  lv_async_call(menu_open_async, nullptr); // nav_push happens in the async
}

void menu_open_async(void *) {
  if (s_menu || !s_root) return;
  s_pen = false;
  nav_push(menu_close);

  s_menu = lv_obj_create(lv_scr_act());
  lv_obj_remove_style_all(s_menu);
  lv_obj_set_size(s_menu, SCREEN_W, SCREEN_H);
  lv_obj_set_pos(s_menu, 0, 0);
  lv_obj_add_flag(s_menu, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(s_menu, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(s_menu, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(s_menu, LV_OPA_50, 0);
  lv_obj_add_event_cb(
      s_menu,
      [](lv_event_t *e) {
        if (lv_event_get_target(e) == s_menu) menu_close();
      },
      LV_EVENT_CLICKED, nullptr);

  lv_obj_t *panel = lv_obj_create(s_menu);
  lv_obj_set_width(panel, 292);
  lv_obj_set_height(panel, LV_SIZE_CONTENT);
  lv_obj_set_style_max_height(panel, SCREEN_H - 8, 0);
  lv_obj_center(panel);
  lv_obj_set_style_bg_color(panel, lv_color_lighten(g_palette.bg, 18), 0);
  lv_obj_set_style_border_color(panel, g_palette.accent1, 0);
  lv_obj_set_style_border_width(panel, 2, 0);
  lv_obj_set_style_radius(panel, 10, 0);
  lv_obj_set_style_pad_all(panel, 12, 0);
  lv_obj_set_style_pad_row(panel, 10, 0);
  lv_obj_set_flex_flow(panel, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(panel, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                        LV_FLEX_ALIGN_START);

  // title row: "Brush" + an X (nav stop, ENTER dismisses)
  lv_obj_t *trow = lv_obj_create(panel);
  lv_obj_remove_style_all(trow);
  lv_obj_set_size(trow, lv_pct(100), LV_SIZE_CONTENT);
  lv_obj_clear_flag(trow, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(trow, LV_OBJ_FLAG_OVERFLOW_VISIBLE);
  lv_obj_set_flex_flow(trow, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(trow, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(trow, 8, 0);

  lv_obj_t *title = lv_label_create(trow);
  lv_obj_set_flex_grow(title, 1);
  lv_obj_set_style_text_font(title, &lv_font_montserrat_16, 0);
  lv_obj_set_style_text_color(title, g_palette.accent2, 0);
  lv_label_set_text(title, "Brush");

  lv_obj_t *xb = lv_btn_create(trow);
  lv_obj_set_size(xb, 30, 30);
  lv_obj_set_style_pad_all(xb, 0, 0);
  lv_obj_set_style_bg_color(xb, lv_color_lighten(g_palette.bg, 30), 0);
  lv_obj_add_event_cb(
      xb, [](lv_event_t *) { menu_close(); }, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *xl = lv_label_create(xb);
  lv_label_set_text(xl, LV_SYMBOL_CLOSE);
  lv_obj_center(xl);
  nav_add(xb);
  nav_focus_ring(xb, 2);

  // Size - a slider + a live "N px" readout
  lv_obj_t *r1 = menu_section(panel, "Size");
  s_menu_size_sl = lv_slider_create(r1);
  lv_slider_set_range(s_menu_size_sl, kSizeMin, kSizeMax);
  lv_slider_set_value(s_menu_size_sl, s_size, LV_ANIM_OFF);
  lv_obj_set_flex_grow(s_menu_size_sl, 1);
  lv_obj_set_style_min_width(s_menu_size_sl, 150, 0);
  lv_obj_set_height(s_menu_size_sl, 10);
  lv_obj_add_event_cb(s_menu_size_sl, size_val_cb, LV_EVENT_VALUE_CHANGED,
                      nullptr);
  nav_slider_add(s_menu_size_sl, size_step_cb, nullptr);
  nav_focus_ring(s_menu_size_sl, 2);
  s_menu_size_lbl = lv_label_create(r1);
  lv_obj_set_style_text_color(s_menu_size_lbl, g_palette.accent2, 0);
  lv_obj_set_style_pad_hor(s_menu_size_lbl, 6, 0);

  lv_obj_t *r2 = menu_section(panel, "Type");
  for (int i = 0; i < 3; i++)
    s_menu_brush[i] = menu_btn(r2, kBrushName[i], brush_cb, i);

  lv_obj_t *r3 = menu_section(panel, "Colour");
  for (int i = 0; i < 16; i++) {
    lv_obj_t *b = lv_btn_create(r3);
    lv_obj_set_size(b, 26, 26);
    lv_obj_set_style_radius(b, 3, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(kPalette[i]), 0);
    lv_obj_set_style_border_width(b, 2, 0);
    lv_obj_add_event_cb(b, swatch_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    nav_add(b);
    nav_focus_ring(b, 2);
    s_menu_sw[i] = b;
  }

  menu_wide_btn(panel, "Clear canvas", clear_cb);
  menu_wide_btn(panel, "Rename", rename_cb);
  menu_wide_btn(panel, "Close", [](lv_event_t *) { menu_close(); });

  menu_refresh();
  lv_group_focus_obj(s_menu_size_sl);
}

void menu_close_async(void *) {
  if (!s_menu) return;
  nav_pop();
  lv_obj_del(s_menu);
  s_menu = nullptr;
  s_menu_size_sl = s_menu_size_lbl = nullptr;
  for (int i = 0; i < 3; i++) s_menu_brush[i] = nullptr;
  for (int i = 0; i < 16; i++) s_menu_sw[i] = nullptr;
  if (s_canvas) lv_group_focus_obj(s_canvas);
  update_cursor();
}
void menu_close() { lv_async_call(menu_close_async, nullptr); }

// --- rename modal (clone of the notes editor's rename modal) -----
void rename_from_menu_async(void *) {
  if (s_menu) menu_close_async(nullptr); // synchronous pop + delete, same depth
  rename_open_async(nullptr);
}

void rn_ready_cb(lv_event_t *) { rename_commit(); }
// Keep LEFT/RIGHT as text-cursor moves in the one-line field, not nav jumps.
void rn_field_key_cb(lv_event_t *e) {
  uint32_t k = lv_event_get_key(e);
  if (k == LV_KEY_LEFT || k == LV_KEY_RIGHT) lv_event_stop_processing(e);
}

void rename_open_async(void *) {
  if (s_rn_root || !s_root || s_menu) return;
  s_pen = false;

  lv_obj_t *panel = modal_open("Name your painting", "Save", /*ok_danger=*/false,
                               rename_commit, rename_cancel);
  s_rn_root = lv_obj_get_parent(panel);

  s_rn_field = lv_textarea_create(panel);
  lv_textarea_set_one_line(s_rn_field, true);
  lv_obj_set_width(s_rn_field, lv_pct(100));
  lv_obj_move_to_index(s_rn_field, 1); // after the title, before the buttons
  char stem[64];
  path_stem(s_path, stem, sizeof(stem));
  lv_textarea_set_text(s_rn_field, stem);
  lv_obj_add_event_cb(s_rn_field, rn_ready_cb, LV_EVENT_READY, nullptr);
  lv_obj_add_event_cb(s_rn_field, rn_field_key_cb, LV_EVENT_KEY, nullptr);
  nav_add(s_rn_field);

  lv_group_focus_obj(s_rn_field);
  lv_textarea_set_cursor_pos(s_rn_field, LV_TEXTAREA_CURSOR_LAST);
  keypad_set_text_mode(true);
  update_cursor();
}

void rename_close_async(void *) {
  if (!s_rn_root) return;
  keypad_set_text_mode(false);
  modal_close(s_rn_root);
  s_rn_root = s_rn_field = nullptr;
  if (s_canvas) lv_group_focus_obj(s_canvas);
  update_cursor();
}
void rename_cancel() { lv_async_call(rename_close_async, nullptr); }

void rename_commit() {
  if (!s_rn_field || !s_root) { rename_cancel(); return; }
  const char *in = lv_textarea_get_text(s_rn_field);
  char stem[64];
  size_t j = 0;
  for (const char *p = in; *p && j < sizeof(stem) - 1; ++p)
    if (*p != '/' && *p != '\\') stem[j++] = *p;
  while (j > 0 && stem[j - 1] == ' ') --j;
  stem[j] = '\0';
  if (!stem[0]) { rename_cancel(); return; }

  char dir[192];
  path_dir(s_path, dir, sizeof(dir));
  const char *ext = path_ext_dot(s_path);
  if (!*ext) ext = ".pnt";
  char np[256];
  if (strcmp(dir, "/") == 0)
    snprintf(np, sizeof(np), "/%s%s", stem, ext);
  else
    snprintf(np, sizeof(np), "%s/%s%s", dir, stem, ext);

  if (strcmp(np, s_path) != 0) {
    sd_busy_touch(1500);
    if (SD.rename(s_path, np)) {
      Serial.printf("paint: renamed %s -> %s\n", s_path, np);
      strlcpy(s_path, np, sizeof(s_path));
    } else {
      Serial.printf("paint: rename %s -> %s FAILED\n", s_path, np);
    }
  }
  rename_cancel();
}

// --- the PAINT file list (launcher tile) -----------------------
void list_on_open(const char *path) { editor_build(path); }

const FileListCfg kListCfg = {
    /* title        */ "PAINT",
    /* root         */ "/",
    /* nvs_sort_key */ NVS_KEY_PAINTSORT,
    /* filter       */ APP_PAINT,
    /* browse_dirs  */ false, // flat walk of the whole card, .pnt only
    /* strip_ext    */ true,
    /* show_type    */ true,
    /* new_ext      */ ".pnt", // "+" drops an empty untitled.pnt and opens it
    /* on_open      */ list_on_open,
    /* row_annotate */ nullptr,
};

} // namespace

// --- public entry points --------------------------------------
void paint_open() { filelist_open(&kListCfg); }
void paint_editor_open(const char *path) { editor_build(path); }
