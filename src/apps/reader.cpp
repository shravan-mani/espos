#include "apps/reader.h"
#include "apps/apps.h"
#include "reader/book_cache.h"
#include "reader/reflow.h"
#include "reader/reader_settings.h"
#include "ui/header.h"
#include "ui/nav.h"
#include "ui/theme.h"
#include "hal/sd.h"
#include "util/path.h"
#include "config.h"

#include <Arduino.h>
#include <SD.h>
#include <lvgl.h>
#include <string.h>

namespace {

const int kPageBufCap = 4096;
const uint32_t kSavePosMs = 1500;
const int kPrefetchMs = 400;

// A marginal SD card / weak supply can drop the card off the bus during the
// read+write of a chapter load. Rather than fail the open, remount + reopen the
// archive and retry a few times first.
const int kPrepSdRetries = 3;

// --- state --------------------------------------------------------
char s_path[192];
BookFormat s_fmt = BF_NONE;
uint32_t s_fsize = 0;
char s_id[9];
char s_cache_dir[80];
char s_skey[9];
BookMeta s_meta;
ReflowParams s_rp;

lv_obj_t *s_root = nullptr;
lv_obj_t *s_hdr = nullptr;
lv_obj_t *s_wrap = nullptr;   // page container (owns the reading bg colour)
lv_obj_t *s_page = nullptr;   // the wrapping text label
lv_obj_t *s_chap = nullptr;   // "chapter / total" in the header centre cluster
lv_obj_t *s_overlay = nullptr;
lv_obj_t *s_ov_msg = nullptr;
lv_obj_t *s_ov_btn = nullptr;
lv_obj_t *s_ov_btn_lbl = nullptr;

lv_obj_t *s_menu = nullptr;
lv_obj_t *s_menu_size_lbl = nullptr;
lv_obj_t *s_menu_bg_btn[RDR_BGS] = {nullptr};
lv_obj_t *s_menu_face_btn[RDR_FACES] = {nullptr};
lv_obj_t *s_menu_sz_dn = nullptr;
lv_obj_t *s_menu_sz_up = nullptr;
// The menu control that had keypad focus when a render change started - restored
// after a slow (overlay) re-paginate, since overlay_hide() parks focus on the
// page. null / unused on the fast path (focus never moved).
lv_obj_t *s_menu_refocus = nullptr;

char *s_pagebuf = nullptr;
int s_chapter = 0;
int s_page_idx = 0;         // page within the chapter
uint32_t s_page_off = 0;    // char offset of the current page in the chapter
uint32_t s_keep_off = 0;    // char offset to re-locate after a (re)paginate
bool s_pos_dirty = false;

// Fresh open with no saved position: walk past leading cover / front-matter
// spine items that extracted to nothing (a cover is usually just <svg><image/>
// -> "[image]") so the book opens on its first real text. They stay reachable
// by paging back.
bool s_seek_start = false;
int s_front_skipped = 0;
const int kMaxFrontSkip = 8;

ExtractJob *s_xjob = nullptr; // created lazily on the first cache miss, freed on close
BxStatus s_open_err = BX_OK;
bool s_load_failed = false;   // true once prep_fail() has put up the error card

// per-chapter "ensure text + pagination exist" mini state machine
enum { CH_EXTRACT, CH_PAGINATE, CH_READY, CH_DONE };
lv_timer_t *s_prep_timer = nullptr;
int s_ensure_ch = 0;
int s_ensure_stage = CH_DONE;
int s_prep_sd_retries = 0;
bool s_prep_cancel = false;
void (*s_then)() = nullptr;

lv_timer_t *s_savepos_timer = nullptr;
lv_timer_t *s_prefetch_timer = nullptr;

// --- fwd ---------------------------------------------------------
void reader_leave();
void reader_close_async(void *);
void render_page();
void update_chap();
void menu_open();
void menu_close();
void menu_close_async(void *);
void menu_refresh();
void apply_render_change();
void apply_bg_change();
void prep_fail(BxStatus st);
bool ensure_job();
void chapter_ensure(int ch, bool cancellable, void (*then)());
void prefetch_cancel();
void prefetch_arm();

// --- helpers ---------------------------------------------------

BookFormat fmt_of(const char *path) {
  const char *dot = strrchr(path, '.');
  if (!dot) return BF_NONE;
  char e[8];
  strlcpy(e, dot + 1, sizeof(e));
  for (char *c = e; *c; c++)
    if (*c >= 'A' && *c <= 'Z') *c += 32;
  if (!strcmp(e, "epub")) return BF_EPUB;
  if (!strcmp(e, "pdf")) return BF_PDF;
  return BF_NONE;
}

const char *fail_msg(BxStatus st) {
  switch (st) {
    case BX_DRM: return "This book is copy-protected and can't be opened.";
    case BX_ENCRYPTED: return "This PDF is password-protected.";
    case BX_NO_TEXT:
      return "No readable text found - this file may be scanned pages.";
    case BX_ERR_FORMAT: return "This file isn't a readable EPUB or PDF.";
    case BX_TOOBIG: return "This book is too large for the reader.";
    case BX_ERR_MEM: return "Not enough memory to open this book.";
    case BX_ERR_OPEN:
    case BX_ERR_SD: return "Couldn't read this file from the SD card.";
    default: return "This book couldn't be opened.";
  }
}

void set_reading_colors() {
  ReaderBg c = rdr_bg_colors();
  if (s_root) lv_obj_set_style_bg_color(s_root, c.bg, 0);
  if (s_wrap) lv_obj_set_style_bg_color(s_wrap, c.bg, 0);
  if (s_page) lv_obj_set_style_text_color(s_page, c.fg, 0);
}

bool overlay_visible() {
  return s_overlay && !lv_obj_has_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
}

void compute_params() {
  lv_obj_update_layout(s_wrap);
  s_rp.font = rdr_font();
  s_rp.line_space = rdr_line_space();
  s_rp.page_w = lv_obj_get_content_width(s_wrap);
  s_rp.page_h = lv_obj_get_content_height(s_wrap);
  s_rp.face = rdr_face();
  s_rp.size_step = rdr_size();
  if (s_rp.page_w < 40) s_rp.page_w = SCREEN_W - 24;
  if (s_rp.page_h < 40) s_rp.page_h = SCREEN_H - HEADER_H - 20;
  // The measuring width must equal the label's render width exactly.
  if (s_page) lv_obj_set_width(s_page, s_rp.page_w);
}

// --- overlay (progress + error card) --------------------------
//
// Built once and kept for the reader's lifetime (shown for the initial open,
// hidden while reading, shown again briefly for a chapter that isn't cached
// yet). Its button joins the nav group (so the keypad can focus + ENTER it)
// but NOT nav's items[] - it must not add a second linear-nav stop to the page
// view. overlay_show / prep_fail focus it while the card is up; overlay_hide
// hands focus back to the page.

void ov_btn_cb(lv_event_t *) {
  if (s_load_failed) reader_leave();
  else s_prep_cancel = true;
}

void overlay_build() {
  s_overlay = lv_obj_create(s_root);
  lv_obj_remove_style_all(s_overlay);
  lv_obj_set_pos(s_overlay, 0, HEADER_H);
  lv_obj_set_size(s_overlay, SCREEN_W, SCREEN_H - HEADER_H);
  lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(s_overlay, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_style(s_overlay, theme_style_screen_bg(), 0);
  lv_obj_set_flex_flow(s_overlay, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(s_overlay, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_row(s_overlay, 16, 0);
  lv_obj_set_style_pad_all(s_overlay, 20, 0);

  s_ov_msg = lv_label_create(s_overlay);
  lv_obj_set_width(s_ov_msg, SCREEN_W - 56);
  lv_label_set_long_mode(s_ov_msg, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_align(s_ov_msg, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_style_text_color(s_ov_msg, g_palette.accent2, 0);
  lv_label_set_text(s_ov_msg, "Opening book...");

  // Fully touch- and keypad-operable: tap or (when focused) ENTER fires
  // ov_btn_cb. Joined to the nav group directly (not nav_add) so it can be
  // focused without becoming a linear-nav stop on the page view; it's only
  // ever focused while the overlay is up.
  s_ov_btn = lv_btn_create(s_overlay);
  lv_obj_add_event_cb(s_ov_btn, ov_btn_cb, LV_EVENT_CLICKED, nullptr);
  s_ov_btn_lbl = lv_label_create(s_ov_btn);
  lv_label_set_text(s_ov_btn_lbl, "Cancel");
  lv_obj_center(s_ov_btn_lbl);
  if (nav_group()) lv_group_add_obj(nav_group(), s_ov_btn);
}

// Loads are short (one chapter) so the message text alone is enough feedback -
// no progress bar.
void overlay_show(const char *msg, bool cancellable) {
  if (!s_overlay) return;
  s_load_failed = false;
  nav_suspend_header(true); // overlay owns the screen: ESC neither leaves nor dives into the header
  lv_obj_clear_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(s_overlay);
  lv_label_set_text(s_ov_msg, msg);
  lv_label_set_text(s_ov_btn_lbl, "Cancel");
  if (cancellable) {
    lv_obj_clear_flag(s_ov_btn, LV_OBJ_FLAG_HIDDEN);
    lv_group_focus_obj(s_ov_btn);
  } else {
    lv_obj_add_flag(s_ov_btn, LV_OBJ_FLAG_HIDDEN);
  }
}

void overlay_hide() {
  if (s_overlay) lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
  nav_suspend_header(false); // reading again: ESC lifts into the header
  if (s_wrap) lv_group_focus_obj(s_wrap);
}

void prep_fail(BxStatus st) {
  s_load_failed = true;
  nav_suspend_header(true); // the error card's own button (tap or ENTER) is the only way out
  s_then = nullptr;
  if (s_prep_timer) { lv_timer_del(s_prep_timer); s_prep_timer = nullptr; }
  prefetch_cancel();
  Serial.printf("reader: open/load failed (%d)\n", (int)st);
  if (!s_overlay) return;
  lv_obj_clear_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
  lv_obj_move_foreground(s_overlay);
  lv_label_set_text(s_ov_msg, fail_msg(st));
  lv_obj_clear_flag(s_ov_btn, LV_OBJ_FLAG_HIDDEN);
  lv_label_set_text(s_ov_btn_lbl, "Back");
  lv_group_focus_obj(s_ov_btn);
}

// --- extraction job (lazy) ----------------------------------
//
// The job holds the open archive + parsed spine. It is only needed to extract a
// chapter whose text isn't cached yet, so a fully-read book re-opens without
// ever creating one (no OPF re-parse).

bool ensure_job() {
  if (s_xjob) return true;
  BxStatus err = BX_OK;
  s_xjob = extract_begin(s_path, s_cache_dir, s_fmt, &err);
  if (!s_xjob && (err == BX_ERR_SD || err == BX_ERR_OPEN)) {
    sd_remount();
    s_xjob = extract_begin(s_path, s_cache_dir, s_fmt, &err);
  }
  if (!s_xjob) { s_open_err = err; return false; }
  extract_get_meta(s_xjob, s_fmt, &s_meta);
  s_meta.src_size = s_fsize;
  if (!s_meta.title[0]) path_stem(s_path, s_meta.title, sizeof(s_meta.title));
  book_meta_save(s_id, &s_meta);
  Serial.printf("reader: structure parsed - %d chapters\n", s_meta.chapters);
  return true;
}

// --- per-chapter ensure ------------------------------------

// SD dropped out mid-load: remount, reopen the archive, rewind the mini state
// machine. false once the retry budget is spent.
bool ensure_sd_retry() {
  if (s_prep_sd_retries >= kPrepSdRetries) return false;
  s_prep_sd_retries++;
  Serial.printf("reader: SD error on chapter %d - remount + retry %d/%d\n",
                s_ensure_ch, s_prep_sd_retries, kPrepSdRetries);
  sd_remount();
  if (s_xjob) extract_reopen(s_xjob, s_path); // best effort; may fail + retry again
  s_ensure_stage =
      book_chapter_text_ready(s_id, s_ensure_ch) ? CH_PAGINATE : CH_EXTRACT;
  return true;
}

void ensure_fail(BxStatus st) {
  s_ensure_stage = CH_DONE;
  prep_fail(st);
}

void ensure_tick(lv_timer_t *) {
  if (s_prep_cancel) {
    if (s_prep_timer) { lv_timer_del(s_prep_timer); s_prep_timer = nullptr; }
    reader_leave();
    return;
  }
  sd_busy_touch(1500); // extraction/pagination in flight - defer the health probe
  const int ch = s_ensure_ch;

  switch (s_ensure_stage) {
    case CH_EXTRACT: {
      if (!ensure_job()) { ensure_fail(s_open_err); return; }
      char tp[96];
      book_text_path(s_id, ch, tp);
      BxStatus r = extract_chapter(s_xjob, ch, tp);
      if (r == BX_OK) { s_ensure_stage = CH_PAGINATE; return; }
      if (r == BX_ERR_SD && ensure_sd_retry()) return;
      ensure_fail(r);
      return;
    }
    case CH_PAGINATE: {
      int np = reflow_paginate_chapter(s_id, s_skey, ch, &s_rp);
      if (np < 0) {
        if (ensure_sd_retry()) return;
        ensure_fail(BX_ERR_SD);
        return;
      }
      s_ensure_stage = CH_READY;
      return;
    }
    case CH_READY: {
      if (s_prep_timer) { lv_timer_del(s_prep_timer); s_prep_timer = nullptr; }
      s_ensure_stage = CH_DONE;
      reflow_load_chapter(ch);
      overlay_hide();
      void (*f)() = s_then;
      s_then = nullptr;
      if (f) f();
      return;
    }
    default:
      if (s_prep_timer) { lv_timer_del(s_prep_timer); s_prep_timer = nullptr; }
      return;
  }
}

// Make sure chapter `ch`'s text + pagination exist and its offset table is
// loaded, then call `then`. Fast path (both cached) runs `then` synchronously.
void chapter_ensure(int ch, bool cancellable, void (*then)()) {
  if (ch < 0) ch = 0;
  if (s_meta.chapters > 0 && ch >= s_meta.chapters) ch = s_meta.chapters - 1;
  sd_busy_touch(1000);
  prefetch_cancel();
  s_ensure_ch = ch;
  s_then = then;
  s_prep_cancel = false;
  s_prep_sd_retries = 0;

  if (book_chapter_text_ready(s_id, ch) &&
      reflow_chapter_ready(s_id, s_skey, ch)) {
    reflow_load_chapter(ch);
    void (*f)() = s_then;
    s_then = nullptr;
    if (f) f();
    return;
  }

  // s_rp / s_skey are fixed for the reader's lifetime (set by open_tick /
  // apply_render_change); the page box never changes mid-session.
  s_ensure_stage =
      book_chapter_text_ready(s_id, ch) ? CH_PAGINATE : CH_EXTRACT;
  overlay_show("Loading...", cancellable);
  if (s_prep_timer) lv_timer_del(s_prep_timer);
  s_prep_timer = lv_timer_create(ensure_tick, 15, nullptr);
}

// --- open (deferred one tick so the overlay paints) ------------

void savepos_tick(lv_timer_t *) {
  if (s_pos_dirty && s_root && s_meta.chapters) {
    sd_busy_touch(600);
    BookPos p = {(uint16_t)s_chapter, 0, s_page_off, (uint32_t)millis()};
    book_pos_save(s_id, &p);
    s_pos_dirty = false;
  }
}

// A chapter is "front matter" if its text file is empty or, when short (<= 64
// bytes), holds only whitespace and "[image]" markers - i.e. a cover / plate
// page with nothing to read.
bool chapter_is_frontmatter(int ch) {
  char tp[96];
  book_text_path(s_id, ch, tp);
  File f = SD.open(tp, "r");
  if (!f) return false;
  uint32_t total = f.size();
  char buf[80];
  int n = f.read((uint8_t *)buf, sizeof(buf) - 1);
  f.close();
  if (n <= 0) return true;      // empty spine item
  if (total > 64) return false; // real content past the peek window
  buf[n] = '\0';
  for (const char *p = buf; *p;) {
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++;
    if (!*p) break;
    if (strncmp(p, "[image]", 7) == 0) { p += 7; continue; }
    return false; // some actual text
  }
  return true;
}

void render_first() {
  // Skip leading cover / front-matter pages on a fresh open.
  if (s_seek_start && s_front_skipped < kMaxFrontSkip &&
      s_chapter + 1 < s_meta.chapters && chapter_is_frontmatter(s_chapter)) {
    Serial.printf("reader: skip front-matter chapter %d\n", s_chapter);
    s_front_skipped++;
    s_chapter++;
    s_keep_off = 0;
    chapter_ensure(s_chapter, /*cancellable=*/true, render_first);
    return;
  }
  s_seek_start = false;
  s_page_idx = reflow_locate(s_keep_off);
  overlay_hide();
  render_page();
  lv_group_focus_obj(s_wrap);
  if (!s_savepos_timer)
    s_savepos_timer = lv_timer_create(savepos_tick, kSavePosMs, nullptr);
  Serial.printf("reader: open done, ch %d/%d, free heap %u\n", s_chapter,
                s_meta.chapters, ESP.getFreeHeap());
}

void open_tick(lv_timer_t *t) {
  lv_timer_del(t);
  s_prep_timer = nullptr;
  if (s_prep_cancel) { reader_leave(); return; }
  sd_busy_touch(2000); // cache scan + structure parse ahead - defer the health probe

  if (!book_cache_ensure(s_id, s_cache_dir)) {
    sd_remount();
    if (!book_cache_ensure(s_id, s_cache_dir)) { prep_fail(BX_ERR_SD); return; }
  }

  // Structure: trust a fresh meta.bin; otherwise parse it now (needs the job).
  if (!book_cache_fresh(s_id, s_fsize, &s_meta)) {
    book_cache_gc(s_id);
    if (!ensure_job()) { prep_fail(s_open_err); return; }
  }
  if (s_meta.chapters == 0) { prep_fail(BX_NO_TEXT); return; }

  compute_params();
  reflow_skey(&s_rp, s_skey);
  reflow_set_book(s_id, s_skey);
  book_cache_prune_idx(s_id, s_skey);

  BookPos p;
  s_chapter = 0;
  s_keep_off = 0;
  s_front_skipped = 0;
  bool have_pos = book_pos_load(s_id, &p) && p.chapter < s_meta.chapters &&
                  (p.chapter > 0 || p.offset > 0);
  if (have_pos) {
    s_chapter = p.chapter;
    s_keep_off = p.offset;
  }
  s_seek_start = !have_pos; // fresh open -> skip past the cover
  chapter_ensure(s_chapter, /*cancellable=*/true, render_first);
}

// --- rendering ------------------------------------------------

// "chapter / total" - same helper as the Books list badge (book_chapter_label),
// so the header and the list always agree. 1-based; does not move within a
// chapter.
void update_chap() {
  if (!s_chap) return;
  char buf[16];
  book_chapter_label((uint16_t)s_chapter, s_meta.chapters, buf, sizeof(buf));
  lv_label_set_text(s_chap, buf);
}

void render_page() {
  if (!s_page) return;
  int n = reflow_read_page(s_chapter, s_page_idx, s_pagebuf, kPageBufCap,
                           &s_page_off);
  lv_label_set_text(s_page, n > 0 ? s_pagebuf : " ");
  lv_obj_scroll_to_y(s_wrap, 0, LV_ANIM_OFF);
  update_chap();
  s_pos_dirty = true;
  prefetch_arm();
}

void turn_fwd_done() {
  s_chapter = s_ensure_ch;
  s_page_idx = 0;
  render_page();
}

void turn_back_done() {
  s_chapter = s_ensure_ch;
  int pn = reflow_load_chapter(s_chapter);
  s_page_idx = (pn > 0 ? pn : 1) - 1;
  render_page();
}

void turn(int dir) {
  if (overlay_visible() || s_menu) return;
  int np = reflow_load_chapter(s_chapter);
  if (np <= 0) np = 1;
  if (dir > 0) {
    if (s_page_idx + 1 < np) { s_page_idx++; render_page(); return; }
    if (s_chapter + 1 < s_meta.chapters) {
      s_keep_off = 0;
      chapter_ensure(s_chapter + 1, /*cancellable=*/false, turn_fwd_done);
    }
  } else {
    if (s_page_idx > 0) { s_page_idx--; render_page(); return; }
    if (s_chapter > 0)
      chapter_ensure(s_chapter - 1, /*cancellable=*/false, turn_back_done);
  }
}

// --- prefetch: quietly prepare the next chapter during an idle dwell so a
// forward turn across a chapter boundary doesn't stall. A failure here is
// silent - the real turn re-tries it in the foreground with retry + feedback.

void prefetch_cancel() {
  if (s_prefetch_timer) { lv_timer_del(s_prefetch_timer); s_prefetch_timer = nullptr; }
}

bool next_chapter_ready() {
  int nc = s_chapter + 1;
  return nc >= s_meta.chapters ||
         (book_chapter_text_ready(s_id, nc) && reflow_chapter_ready(s_id, s_skey, nc));
}

void prefetch_tick(lv_timer_t *t) {
  lv_timer_del(t);
  s_prefetch_timer = nullptr;
  if (s_menu || overlay_visible() || s_prep_timer || next_chapter_ready()) return;
  sd_busy_touch(1500); // background extract ahead - defer the health probe
  int nc = s_chapter + 1;
  if (!ensure_job()) return;
  char tp[96];
  book_text_path(s_id, nc, tp);
  if (!book_chapter_text_ready(s_id, nc) &&
      extract_chapter(s_xjob, nc, tp) != BX_OK)
    return;
  if (!reflow_chapter_ready(s_id, s_skey, nc))
    reflow_paginate_chapter(s_id, s_skey, nc, &s_rp);
  Serial.printf("reader: prefetched chapter %d\n", nc);
}

void prefetch_arm() {
  prefetch_cancel();
  if (s_menu || overlay_visible() || s_prep_timer || next_chapter_ready()) return;
  s_prefetch_timer = lv_timer_create(prefetch_tick, kPrefetchMs, nullptr);
}

// --- input ---------------------------------------------------

void page_key_cb(lv_event_t *e) {
  uint32_t k = lv_event_get_key(e);
  if (k == LV_KEY_LEFT || k == LV_KEY_UP) turn(-1);
  else if (k == LV_KEY_RIGHT || k == LV_KEY_DOWN) turn(1);
  else if (k == LV_KEY_ENTER) menu_open();
}

void page_click_cb(lv_event_t *e) {
  (void)e;
  lv_indev_t *d = lv_indev_get_act();
  if (d && lv_indev_get_type(d) != LV_INDEV_TYPE_POINTER) return; // ENTER handled in key cb
  lv_point_t p = {SCREEN_W / 2, 0};
  if (d) lv_indev_get_point(d, &p);
  if (p.x < SCREEN_W / 3) turn(-1);
  else if (p.x > (SCREEN_W * 2) / 3) turn(1);
  else menu_open();
}

// --- settings menu (the sketch) -----------------------------
//
// A centred panel: a title row (book title + an X close button), then three
// captioned sections - Size / Colour / Font - matching the hand sketch (caption
// above its buttons), and a Close button at the foot. Every control is a nav
// stop: arrow keys walk them (linear, wrapping), the focused one shows an accent
// outline ring, ENTER activates. Dismiss with the X, the foot Close (keypad or
// tap) or a tap outside. The panel scrolls if it can't fit the screen.

lv_obj_t *menu_section(lv_obj_t *panel, const char *caption) {
  lv_obj_t *sec = lv_obj_create(panel);
  lv_obj_remove_style_all(sec);
  lv_obj_set_size(sec, lv_pct(100), LV_SIZE_CONTENT);
  lv_obj_clear_flag(sec, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(sec, LV_OBJ_FLAG_OVERFLOW_VISIBLE); // don't clip a button's focus ring
  lv_obj_set_flex_flow(sec, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_style_pad_row(sec, 5, 0);

  lv_obj_t *cap = lv_label_create(sec);
  lv_label_set_text(cap, caption);
  lv_obj_set_style_text_color(cap, g_palette.accent2, 0);
  lv_obj_set_style_text_opa(cap, LV_OPA_60, 0);

  lv_obj_t *btnrow = lv_obj_create(sec);
  lv_obj_remove_style_all(btnrow);
  lv_obj_set_size(btnrow, lv_pct(100), LV_SIZE_CONTENT);
  lv_obj_clear_flag(btnrow, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(btnrow, LV_OBJ_FLAG_OVERFLOW_VISIBLE); // don't clip a button's focus ring
  lv_obj_set_flex_flow(btnrow, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_set_style_pad_column(btnrow, 6, 0);
  lv_obj_set_style_pad_row(btnrow, 6, 0);
  return btnrow;
}

lv_obj_t *menu_btn(lv_obj_t *row, const char *text, lv_event_cb_t cb, intptr_t tag) {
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

void menu_mark(lv_obj_t *b, bool on) {
  if (!b) return;
  if (on) {
    lv_obj_set_style_bg_color(b, g_palette.accent1, 0);
    lv_obj_set_style_border_width(b, 0, 0);
  } else {
    lv_obj_set_style_bg_color(b, lv_color_lighten(g_palette.bg, 30), 0);
  }
}

void menu_refresh() {
  if (s_menu_size_lbl) {
    static const char *nm[RDR_SIZES] = {"S", "M", "L", "XL"};
    lv_label_set_text(s_menu_size_lbl, nm[rdr_size()]);
  }
  // Dim (NOT LV_STATE_DISABLED) the -/+ button at its limit: a disabled focused
  // object makes LVGL's lv_group_send_data() swallow every arrow key
  // (lv_group.c), which freezes keypad nav whenever the menu opens at min/max
  // size. size_cb already no-ops past the ends, so a visual dim is enough.
  auto set_lim = [](lv_obj_t *b, bool at_limit) {
    if (b) lv_obj_set_style_opa(b, at_limit ? LV_OPA_40 : LV_OPA_COVER, 0);
  };
  set_lim(s_menu_sz_dn, rdr_size() == 0);
  set_lim(s_menu_sz_up, rdr_size() == RDR_SIZES - 1);
  for (int i = 0; i < RDR_BGS; i++) menu_mark(s_menu_bg_btn[i], rdr_bg() == i);
  for (int i = 0; i < RDR_FACES; i++) menu_mark(s_menu_face_btn[i], rdr_face() == i);
}

void size_cb(lv_event_t *e) {
  if (overlay_visible()) return; // a re-paginate is already in progress
  intptr_t d = (intptr_t)lv_event_get_user_data(e);
  int v = (int)rdr_size() + (d < 0 ? -1 : 1);
  if (v < 0 || v >= RDR_SIZES) return;
  rdr_set_size((uint8_t)v);
  reader_settings_save();
  menu_refresh();
  apply_render_change();
}
void bg_cb(lv_event_t *e) {
  rdr_set_bg((uint8_t)(intptr_t)lv_event_get_user_data(e));
  reader_settings_save();
  menu_refresh();
  apply_bg_change();
}
void face_cb(lv_event_t *e) {
  if (overlay_visible()) return;
  rdr_set_face((uint8_t)(intptr_t)lv_event_get_user_data(e));
  reader_settings_save();
  menu_refresh();
  apply_render_change();
}

void menu_open_async(void *) {
  if (s_menu || !s_root || overlay_visible()) return;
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
      s_menu, [](lv_event_t *e) {
        if (lv_event_get_target(e) == s_menu) menu_close();
      },
      LV_EVENT_CLICKED, nullptr);

  lv_obj_t *panel = lv_obj_create(s_menu);
  lv_obj_set_width(panel, 290);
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

  // title row: book title + an X to dismiss (tap or, as a nav stop, ENTER)
  lv_obj_t *trow = lv_obj_create(panel);
  lv_obj_remove_style_all(trow);
  lv_obj_set_size(trow, lv_pct(100), LV_SIZE_CONTENT);
  lv_obj_clear_flag(trow, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(trow, LV_OBJ_FLAG_OVERFLOW_VISIBLE); // don't clip the X button's focus ring
  lv_obj_set_flex_flow(trow, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(trow, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                        LV_FLEX_ALIGN_CENTER);
  lv_obj_set_style_pad_column(trow, 8, 0);

  lv_obj_t *title = lv_label_create(trow);
  lv_obj_set_flex_grow(title, 1);
  lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
  lv_obj_set_style_text_font(title, &lv_font_montserrat_16, 0);
  lv_obj_set_style_text_color(title, g_palette.accent2, 0);
  lv_label_set_text(title, s_meta.title[0] ? s_meta.title : "Book");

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

  // section 1 - size
  lv_obj_t *r1 = menu_section(panel, "Text size");
  s_menu_sz_dn = menu_btn(r1, LV_SYMBOL_MINUS, size_cb, -1);
  s_menu_size_lbl = lv_label_create(r1);
  lv_obj_set_style_text_color(s_menu_size_lbl, g_palette.accent2, 0);
  lv_obj_set_style_pad_hor(s_menu_size_lbl, 6, 0);
  lv_obj_set_style_pad_ver(s_menu_size_lbl, 6, 0);
  s_menu_sz_up = menu_btn(r1, LV_SYMBOL_PLUS, size_cb, 1);

  // section 2 - background colour
  lv_obj_t *r2 = menu_section(panel, "Background");
  for (int i = 0; i < RDR_BGS; i++)
    s_menu_bg_btn[i] = menu_btn(r2, rdr_bg_name(i), bg_cb, i);

  // section 3 - font face
  lv_obj_t *r3 = menu_section(panel, "Font");
  for (int i = 0; i < RDR_FACES; i++)
    s_menu_face_btn[i] = menu_btn(r3, rdr_face_name(i), face_cb, i);

  // foot Close: a big last nav stop; the title-row X and a tap outside dismiss too
  lv_obj_t *closeb = lv_btn_create(panel);
  lv_obj_set_width(closeb, lv_pct(100));
  lv_obj_set_height(closeb, 34);
  lv_obj_set_style_bg_color(closeb, lv_color_lighten(g_palette.bg, 30), 0);
  lv_obj_add_event_cb(
      closeb, [](lv_event_t *) { menu_close(); }, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *closel = lv_label_create(closeb);
  lv_label_set_text(closel, "Close");
  lv_obj_center(closel);
  nav_add(closeb);
  nav_focus_ring(closeb, 2);

  menu_refresh();
  lv_group_focus_obj(s_menu_sz_dn);
}

void menu_open() {
  if (s_menu || overlay_visible()) return;
  prefetch_cancel();
  lv_async_call(menu_open_async, nullptr); // nav_push happens in the async
}

void menu_close_async(void *) {
  if (!s_menu) return;
  nav_pop();
  lv_obj_del(s_menu);
  s_menu = nullptr;
  s_menu_size_lbl = s_menu_sz_dn = s_menu_sz_up = nullptr;
  for (int i = 0; i < RDR_BGS; i++) s_menu_bg_btn[i] = nullptr;
  for (int i = 0; i < RDR_FACES; i++) s_menu_face_btn[i] = nullptr;
  if (s_wrap) lv_group_focus_obj(s_wrap);
  prefetch_arm();
}
void menu_close() { lv_async_call(menu_close_async, nullptr); }

void apply_bg_change() {
  set_reading_colors();
}

// Font / size change: re-paginate ONLY the current chapter (its text is already
// extracted), re-locate by char offset, redraw. Other chapters re-paginate
// lazily when next visited.
//
// The heavy re-pagination is routed through chapter_ensure() - the same
// CH_EXTRACT -> CH_PAGINATE -> CH_READY timer + "Loading..." overlay path a
// chapter turn uses - instead of running synchronously in the menu click
// handler (a big chapter at 1 MHz froze the menu for hundreds of ms to
// seconds). A size/font already paginated for this book is a skey cache hit:
// chapter_ensure's fast path runs render_change_done() synchronously with no
// overlay, so toggling S -> M -> S stays instant.

// part 1: swap the live font, recompute the skey, stash the reading position.
// Must run before chapter_ensure() - ensure_tick's CH_PAGINATE reads &s_rp.
void render_change_begin() {
  lv_obj_set_style_text_font(s_page, rdr_font(), 0);
  lv_obj_set_style_text_line_space(s_page, rdr_line_space(), 0);
  s_keep_off = s_page_off;
  s_menu_refocus = (s_menu && nav_group()) ? lv_group_get_focused(nav_group())
                                           : nullptr;
  compute_params();
  reflow_skey(&s_rp, s_skey);
  reflow_set_book(s_id, s_skey);
}

// part 2: the chapter's pagination for the new skey now exists (built inline on
// the fast path, on the timer on the slow path). Re-locate by char offset,
// redraw, refresh the menu, drop the previous skey's index files.
void render_change_done() {
  reflow_load_chapter(s_chapter);
  s_page_idx = reflow_locate(s_keep_off);
  render_page();
  if (s_menu) {
    menu_refresh();
    // the slow path ran overlay_hide(), which parks focus on the page - put it
    // back on the menu control the user was on.
    if (s_menu_refocus) lv_group_focus_obj(s_menu_refocus);
  }
  s_menu_refocus = nullptr;
  book_cache_prune_idx(s_id, s_skey);
}

void apply_render_change() {
  if (!s_page) return;
  render_change_begin();
  chapter_ensure(s_chapter, /*cancellable=*/false, render_change_done);
}

// --- teardown ----------------------------------------------

void reader_close_async(void *) {
  if (!s_root) return;
  if (s_prep_timer) { lv_timer_del(s_prep_timer); s_prep_timer = nullptr; }
  if (s_savepos_timer) { lv_timer_del(s_savepos_timer); s_savepos_timer = nullptr; }
  prefetch_cancel();
  s_then = nullptr;
  if (s_xjob) { extract_free(s_xjob); s_xjob = nullptr; }
  if (s_menu) {
    nav_pop();
    lv_obj_del(s_menu);
    s_menu = nullptr;
  }
  if (s_meta.chapters) {
    BookPos p = {(uint16_t)s_chapter, 0, s_page_off, (uint32_t)millis()};
    book_pos_save(s_id, &p);
  }
  reflow_reset();
  free(s_pagebuf);
  s_pagebuf = nullptr;
  nav_pop();
  lv_obj_del(s_root);
  s_root = s_hdr = s_wrap = s_page = s_chap = nullptr;
  s_overlay = s_ov_msg = s_ov_btn = s_ov_btn_lbl = nullptr;
  s_fmt = BF_NONE;
  Serial.printf("reader: closed, free heap %u\n", ESP.getFreeHeap());
}

void reader_leave() { lv_async_call(reader_close_async, nullptr); }

} // namespace

// ================================================================

void reader_open(const char *path) {
  if (s_root) return;
  if (!path || !*path || !sd_ok()) {
    Serial.println("reader: open ignored (no path / no card)");
    return;
  }
  strlcpy(s_path, path, sizeof(s_path));
  s_fmt = fmt_of(path);
  memset(&s_meta, 0, sizeof(s_meta));
  s_xjob = nullptr;
  s_open_err = BX_OK;
  s_load_failed = false;
  s_ensure_stage = CH_DONE;
  s_then = nullptr;
  s_prep_cancel = false;
  s_seek_start = false;
  s_front_skipped = 0;

  { // source size + id
    File f = SD.open(s_path, "r");
    s_fsize = f ? (uint32_t)f.size() : 0;
    if (f) f.close();
  }
  book_id(s_path, s_fsize, s_id);
  reader_settings_load();

  ReaderBg c = rdr_bg_colors();

  s_root = lv_obj_create(lv_scr_act());
  lv_obj_remove_style_all(s_root);
  lv_obj_set_size(s_root, SCREEN_W, SCREEN_H);
  lv_obj_set_pos(s_root, 0, 0);
  lv_obj_add_flag(s_root, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_clear_flag(s_root, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_bg_color(s_root, c.bg, 0);
  lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, 0);

  s_hdr = header_create(s_root, "", reader_leave);
  lv_obj_t *cluster = header_center_cluster(s_hdr);
  s_chap = lv_label_create(cluster);
  lv_label_set_text(s_chap, "...");
  lv_obj_t *menu_ic = lv_label_create(cluster);
  lv_label_set_text(menu_ic, LV_SYMBOL_LIST);
  lv_obj_set_ext_click_area(menu_ic, 10);
  lv_obj_add_event_cb(
      menu_ic, [](lv_event_t *) { menu_open(); }, LV_EVENT_CLICKED, nullptr);
  header_mark_nav(s_hdr, menu_ic); // ☰ is keypad-selectable; the "N/M" label isn't

  s_wrap = lv_obj_create(s_root);
  lv_obj_remove_style_all(s_wrap);
  lv_obj_set_pos(s_wrap, 0, HEADER_H);
  lv_obj_set_size(s_wrap, SCREEN_W, SCREEN_H - HEADER_H);
  lv_obj_clear_flag(s_wrap, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_flag(s_wrap, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_style_bg_color(s_wrap, c.bg, 0);
  lv_obj_set_style_bg_opa(s_wrap, LV_OPA_COVER, 0);
  lv_obj_set_style_pad_hor(s_wrap, 12, 0);
  lv_obj_set_style_pad_ver(s_wrap, 10, 0);

  s_page = lv_label_create(s_wrap);
  lv_obj_set_width(s_page, lv_obj_get_content_width(s_wrap) > 0
                              ? lv_obj_get_content_width(s_wrap)
                              : SCREEN_W - 24);
  lv_label_set_long_mode(s_page, LV_LABEL_LONG_WRAP);
  lv_obj_set_style_text_font(s_page, rdr_font(), 0);
  lv_obj_set_style_text_line_space(s_page, rdr_line_space(), 0);
  lv_obj_set_style_text_color(s_page, c.fg, 0);
  lv_label_set_text(s_page, "");
  lv_obj_align(s_page, LV_ALIGN_TOP_LEFT, 0, 0);

  s_pagebuf = (char *)malloc(kPageBufCap);
  if (!s_pagebuf) {
    Serial.println("reader: OOM page buffer");
    lv_obj_del(s_root);
    s_root = nullptr;
    return;
  }

  nav_push(reader_leave);
  nav_add(s_wrap);
  lv_obj_add_event_cb(s_wrap, page_key_cb, LV_EVENT_KEY, nullptr);
  lv_obj_add_event_cb(s_wrap, page_click_cb, LV_EVENT_CLICKED, nullptr);
  lv_group_focus_obj(s_wrap);
  nav_attach_header(s_hdr); // ESC lifts focus to the back chevron / chapter menu

  Serial.printf("reader: opening %s (fmt %d, %u bytes), free heap %u\n", s_path,
                (int)s_fmt, s_fsize, ESP.getFreeHeap());

  overlay_build();

  if (s_fmt == BF_NONE) {
    prep_fail(BX_ERR_FORMAT);
    return;
  }

  // Heavy work (structure parse + first chapter) runs off a timer so the
  // overlay paints first.
  overlay_show("Opening book...", /*cancellable=*/true);
  s_prep_timer = lv_timer_create(open_tick, 15, nullptr);
}
