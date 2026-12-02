#include "apps/notes_editor.h"
#include "ui/header.h"
#include "ui/modal.h"
#include "ui/nav.h"
#include "ui/filelist.h"
#include "ui/theme.h"
#include "hal/sd.h"
#include "hal/keypad.h"
#include "util/path.h"
#include "config.h"
#include <Arduino.h>
#include <SD.h>
#include <lvgl.h>
#include <string.h>

namespace {

// LVGL holds the whole textarea buffer in the LV_MEM pool (48 KB), so cap what
// the editor will load. Bigger files open read-only, showing the head.
const size_t kMaxBytes = 8 * 1024;

const uint32_t kAutosaveTick = 700;   // timer period
const uint32_t kIdleSaveMs = 900;     // write this long after the last keystroke
const uint32_t kForceSaveMs = 12000;  // ...or at least this often while typing

char s_path[192];
lv_obj_t *s_root = nullptr;
lv_obj_t *s_ta = nullptr;
lv_obj_t *s_hdr = nullptr;
lv_obj_t *s_save_ic = nullptr;
lv_obj_t *s_del_ic = nullptr;
lv_timer_t *s_autosave = nullptr;
bool s_ro = false;
bool s_dirty = false;
bool s_deleted = false; // set by the delete-confirm modal so close doesn't re-save
uint32_t s_last_edit_ms = 0;
uint32_t s_last_save_ms = 0;

lv_obj_t *s_rn_root = nullptr;
lv_obj_t *s_rn_field = nullptr;

lv_obj_t *s_cf_root = nullptr; // "Delete this note?" confirm modal

// --- fwd decls ---------------------------------------------------

void editor_on_crumb(int idx);
void editor_leave();
void editor_close_async(void *);
void rename_open_async(void *);
void rename_close_async(void *);
void rename_commit();
void rename_cancel();
void confirm_open_async(void *);
void confirm_close_async(void *);
void confirm_delete();
void confirm_cancel();

// --- save (streamed, tmp + rename) ------------------------------

bool save_now() {
  if (s_ro || !s_ta || !s_path[0]) return false;
  sd_busy_touch(1500); // streamed write in progress - defer the health probe
  const char *txt = lv_textarea_get_text(s_ta);
  size_t n = strlen(txt);

  char tmp[200];
  snprintf(tmp, sizeof(tmp), "%s.tmp", s_path);
  File f = SD.open(tmp, "w");
  if (!f) {
    Serial.printf("notes: save can't open %s\n", tmp);
    return false;
  }
  size_t w = f.write((const uint8_t *)txt, n);
  f.close();
  if (w != n) {
    Serial.printf("notes: short write %u/%u to %s\n", (unsigned)w, (unsigned)n, tmp);
    SD.remove(tmp);
    return false;
  }
  SD.remove(s_path);
  if (!SD.rename(tmp, s_path)) {
    Serial.printf("notes: rename %s -> %s failed\n", tmp, s_path);
    return false;
  }
  s_dirty = false;
  s_last_save_ms = millis();
  Serial.printf("notes: saved %s (%u bytes)\n", s_path, (unsigned)n);
  return true;
}

// --- save-icon flash ------------------------------------------

void restore_ic_cb(lv_timer_t *) {
  if (s_save_ic)
    lv_obj_set_style_text_color(s_save_ic, g_palette.accent2, 0);
}

void flash_save_icon() {
  if (!s_save_ic) return;
  lv_obj_set_style_text_color(s_save_ic, g_palette.accent1, 0);
  lv_timer_t *t = lv_timer_create(restore_ic_cb, 350, nullptr);
  lv_timer_set_repeat_count(t, 1); // one-shot, auto-deletes
}

// --- input handlers -------------------------------------------

// Page-aligned vertical scroll. LVGL's textarea nudges the view one line at a
// time (animated) to keep the cursor in sight - on a slow SPI LCD that repaints
// the whole editor every keystroke. Instead: leave the view put while the
// cursor stays on the visible page, and when it steps off, jump exactly one
// page so the cursor lands at the opposite edge. One repaint per page, not per
// line. (The cursor itself still moves one row per key - lv_textarea_cursor_up
// / _down do that; we only override where the *view* goes.)
lv_coord_t ta_line_h() {
  const lv_font_t *f = lv_obj_get_style_text_font(s_ta, LV_PART_MAIN);
  lv_coord_t lh = lv_font_get_line_height(f) +
                  lv_obj_get_style_text_line_space(s_ta, LV_PART_MAIN);
  return lh > 0 ? lh : 1;
}

void page_snap() {
  if (!s_ta) return;
  lv_coord_t h = lv_obj_get_content_height(s_ta);
  lv_coord_t lh = ta_line_h();
  if (h < lh) return; // not laid out yet
  int per = h / lh;   // whole lines per page (floor: last line never clipped)
  if (per < 1) per = 1;

  lv_point_t cp;
  lv_label_get_letter_pos(lv_textarea_get_label(s_ta),
                          lv_textarea_get_cursor_pos(s_ta), &cp);
  int cur_line = cp.y / lh;
  lv_coord_t target = (lv_coord_t)(cur_line / per) * per * lh;

  lv_coord_t cur_top = lv_obj_get_scroll_top(s_ta);
  lv_coord_t max_top = cur_top + lv_obj_get_scroll_bottom(s_ta);
  if (target < 0) target = 0;
  if (target > max_top) target = max_top; // last page is partial - stick to end
  if (target != cur_top)
    lv_obj_scroll_to_y(s_ta, target, LV_ANIM_OFF); // ANIM_OFF also kills LVGL's line nudge
}

void ta_key_cb(lv_event_t *) { page_snap(); } // runs after the textarea's own KEY handling

void ta_changed_cb(lv_event_t *) {
  page_snap(); // an inserted/removed newline can shove the cursor onto another page
  if (s_ro) return;
  s_dirty = true;
  s_last_edit_ms = millis();
}

void autosave_cb(lv_timer_t *) {
  if (!s_root || s_ro || !s_dirty) return;
  uint32_t now = millis();
  if (now - s_last_edit_ms >= kIdleSaveMs || now - s_last_save_ms >= kForceSaveMs)
    save_now();
}

void on_save_tap() {
  if (s_ro) {
    Serial.println("notes: read-only (file over size cap), not saved");
    return;
  }
  if (save_now()) flash_save_icon();
}

void on_delete_tap() { lv_async_call(confirm_open_async, nullptr); }

// --- open ---------------------------------------------------

void load_file() {
  sd_busy_touch(1500);
  File f = SD.open(s_path, "r");
  if (!f) {
    Serial.printf("notes: can't open %s\n", s_path);
    return;
  }
  size_t sz = f.size();
  s_ro = sz > kMaxBytes;

  lv_textarea_set_text(s_ta, "");
  char buf[513];
  size_t total = 0;
  while (f.available() && total < kMaxBytes) {
    size_t want = kMaxBytes - total;
    if (want > sizeof(buf) - 1) want = sizeof(buf) - 1;
    int r = f.read((uint8_t *)buf, want);
    if (r <= 0) break;
    buf[r] = '\0';
    lv_textarea_add_text(s_ta, buf);
    total += (size_t)r;
  }
  f.close();
  lv_textarea_set_cursor_pos(s_ta, 0);

  if (s_ro)
    Serial.printf("notes: %s is %u bytes; editing first %u read-only\n", s_path,
                  (unsigned)sz, (unsigned)kMaxBytes);
}

void set_header_title() {
  char stem[64];
  path_stem(s_path, stem, sizeof(stem));
  const char *segs[2] = {"NOTES", stem};
  header_set_crumbs(s_hdr, segs, 2, editor_on_crumb);
}

} // namespace

void notes_editor_open(const char *path) {
  if (s_root) return; // one editor at a time
  if (!path || !*path || !sd_ok()) {
    Serial.println("notes: editor open ignored (no path / no card)");
    return;
  }
  strlcpy(s_path, path, sizeof(s_path));
  s_ro = s_dirty = s_deleted = false;
  s_last_edit_ms = s_last_save_ms = millis();

  s_root = lv_obj_create(lv_scr_act());
  lv_obj_remove_style_all(s_root);
  lv_obj_add_style(s_root, theme_style_screen_bg(), 0);
  lv_obj_set_size(s_root, SCREEN_W, SCREEN_H);
  lv_obj_set_pos(s_root, 0, 0);
  lv_obj_add_flag(s_root, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(s_root, LV_OBJ_FLAG_SCROLLABLE);

  s_hdr = header_create(s_root, "NOTES", editor_leave);
  // Added save-then-delete: header_add_action drops each new icon leftmost, so
  // the cluster reads [delete] [save] [wifi] [sd] ... - delete sits beside save.
  s_save_ic = header_add_action(s_hdr, LV_SYMBOL_SAVE, on_save_tap);
  s_del_ic = header_add_action(s_hdr, LV_SYMBOL_TRASH, on_delete_tap);
  set_header_title();

  // Full-bleed editor: header bottom to screen bottom, wrap at the edge.
  s_ta = lv_textarea_create(s_root);
  lv_textarea_set_one_line(s_ta, false);
  lv_obj_set_pos(s_ta, 0, HEADER_H);
  lv_obj_set_size(s_ta, SCREEN_W, SCREEN_H - HEADER_H);
  lv_obj_set_style_bg_color(s_ta, g_palette.bg, 0);
  lv_obj_set_style_border_width(s_ta, 0, 0);
  lv_obj_set_style_radius(s_ta, 0, 0);
  lv_obj_set_style_pad_all(s_ta, 8, 0);
  lv_obj_set_style_text_color(s_ta, g_palette.accent2, 0);
  lv_obj_set_style_bg_color(s_ta, g_palette.accent1, LV_PART_CURSOR | LV_STATE_FOCUSED);
  lv_obj_set_style_bg_opa(s_ta, LV_OPA_COVER, LV_PART_CURSOR | LV_STATE_FOCUSED);
  lv_obj_add_event_cb(s_ta, ta_changed_cb, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_obj_add_event_cb(s_ta, ta_key_cb, LV_EVENT_KEY, nullptr); // page-snap after cursor moves

  load_file();
  lv_obj_update_layout(s_ta); // need final size before the first page_snap
  page_snap();
  s_dirty = false; // add_text above fired VALUE_CHANGED; the fresh load isn't an edit
  if (s_ro && s_save_ic) {
    // Edits show on screen but never persist - dim the save icon to flag it.
    lv_obj_set_style_text_opa(s_save_ic, LV_OPA_30, 0);
  }

  nav_push(editor_leave);
  nav_add(s_ta); // sole focusable: arrows drive the cursor, ESC lifts to header
  lv_group_focus_obj(s_ta);
  nav_attach_header(s_hdr); // ESC -> NOTES crumb / title / save icon, arrows move along
  keypad_set_text_mode(true);

  s_autosave = lv_timer_create(autosave_cb, kAutosaveTick, nullptr);
  Serial.printf("notes: editor opened %s%s\n", s_path, s_ro ? " (read-only)" : "");
}

// --- close / crumbs -------------------------------------------

namespace {

void editor_close_async(void *) {
  if (!s_root) return;
  if (s_autosave) {
    lv_timer_del(s_autosave);
    s_autosave = nullptr;
  }
  if (!s_ro && !s_deleted && s_dirty) save_now();
  keypad_set_text_mode(false);
  nav_pop();
  lv_obj_del(s_root);
  s_root = s_ta = s_hdr = s_save_ic = s_del_ic = nullptr;
  s_path[0] = '\0';
  // The Notes list stayed mounted underneath us - re-scan it so a delete /
  // rename / freshly created "untitled" note shows immediately, not on re-entry.
  filelist_refresh();
  Serial.println("notes: editor closed");
}

void editor_leave() { lv_async_call(editor_close_async, nullptr); }

void editor_on_crumb(int idx) {
  if (idx <= 0)
    editor_leave(); // NOTES crumb -> back to the list
  else
    lv_async_call(rename_open_async, nullptr); // title -> rename dialog
}

// --- rename dialog ------------------------------------------

void rn_ready_cb(lv_event_t *) { rename_commit(); } // Enter in the one-line field
// The one-line field is a nav item so UP/DOWN can step to the Cancel / Save
// buttons - but LEFT/RIGHT must stay text-cursor moves, so swallow them before
// nav's key handler (added after this one) can treat them as focus jumps.
void rn_field_key_cb(lv_event_t *e) {
  uint32_t k = lv_event_get_key(e);
  if (k == LV_KEY_LEFT || k == LV_KEY_RIGHT) lv_event_stop_processing(e);
}

void rename_open_async(void *) {
  if (s_rn_root || !s_root) return;

  lv_obj_t *panel = modal_open("Rename note", "Save", /*ok_danger=*/false,
                               rename_commit, rename_cancel);
  s_rn_root = lv_obj_get_parent(panel);

  // Body: a one-line field, sitting between the title and the button row.
  s_rn_field = lv_textarea_create(panel);
  lv_textarea_set_one_line(s_rn_field, true);
  lv_obj_set_width(s_rn_field, lv_pct(100));
  lv_obj_move_to_index(s_rn_field, 1); // after the title, before the buttons
  char stem[64];
  path_stem(s_path, stem, sizeof(stem));
  lv_textarea_set_text(s_rn_field, stem);
  lv_obj_add_event_cb(s_rn_field, rn_ready_cb, LV_EVENT_READY, nullptr);
  lv_obj_add_event_cb(s_rn_field, rn_field_key_cb, LV_EVENT_KEY, nullptr);
  nav_add(s_rn_field); // UP/DOWN step to the buttons; LEFT/RIGHT stay cursor moves

  lv_group_focus_obj(s_rn_field);
  lv_textarea_set_cursor_pos(s_rn_field, LV_TEXTAREA_CURSOR_LAST);
}

void rename_close_async(void *) {
  if (!s_rn_root) return;
  modal_close(s_rn_root);
  s_rn_root = s_rn_field = nullptr;
  if (s_ta) lv_group_focus_obj(s_ta);
  // A committed rename rebuilt the breadcrumb - re-collect its crumb labels so
  // header nav doesn't hold pointers to the deleted ones. Harmless on cancel.
  if (s_root && s_hdr) nav_attach_header(s_hdr);
}

void rename_cancel() { lv_async_call(rename_close_async, nullptr); }

void rename_commit() {
  if (!s_rn_field || !s_root) { rename_cancel(); return; }

  // Take the field text, drop path separators, trim trailing spaces.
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
  char np[256];
  if (strcmp(dir, "/") == 0)
    snprintf(np, sizeof(np), "/%s%s", stem, ext);
  else
    snprintf(np, sizeof(np), "%s/%s%s", dir, stem, ext);

  if (strcmp(np, s_path) != 0) {
    if (SD.rename(s_path, np)) {
      Serial.printf("notes: renamed %s -> %s\n", s_path, np);
      strlcpy(s_path, np, sizeof(s_path));
      set_header_title();
    } else {
      Serial.printf("notes: rename %s -> %s FAILED\n", s_path, np);
    }
  }
  rename_cancel();
}

// --- delete confirm dialog (shared ui/modal) --------------------

void confirm_open_async(void *) {
  if (s_cf_root || !s_root) return;
  char stem[64];
  path_stem(s_path, stem, sizeof(stem));
  char q[96];
  snprintf(q, sizeof(q), "Delete \"%s\"?", stem);
  lv_obj_t *panel = modal_open(q, "Delete", /*ok_danger=*/true, confirm_delete,
                               confirm_cancel);
  s_cf_root = lv_obj_get_parent(panel);
}

void confirm_close_async(void *) {
  if (!s_cf_root) return;
  modal_close(s_cf_root);
  s_cf_root = nullptr;
  if (s_deleted)
    editor_leave(); // file's gone - tear the editor down too
  else if (s_ta)
    lv_group_focus_obj(s_ta);
}

void confirm_cancel() { lv_async_call(confirm_close_async, nullptr); }

void confirm_delete() {
  if (!s_root || !s_path[0]) { confirm_cancel(); return; }
  sd_busy_touch(1500);
  bool ok = SD.remove(s_path);
  Serial.printf("notes: delete %s %s\n", s_path, ok ? "ok" : "FAILED");
  s_dirty = false;    // don't let editor_close_async re-write the file
  s_deleted = ok;     // only leave the editor if the file is actually gone
  confirm_cancel();   // reuse the modal teardown; s_deleted routes to editor_leave
}

} // namespace
