// Pagination (tier-2 cache) for the reader.
//
// Given the current render settings (font, page box, line spacing), one chapter
// at a time is split into fixed-height pages and the page-start byte offsets are
// stored under idx/<skey>/NNN.u32. Rebuilt (per chapter, on demand) whenever a
// setting changes; the reading position is kept as a char offset so it survives
// the rebuild. There is no whole-book page total - only the current chapter's
// page count is ever needed.
#pragma once

#include <lvgl.h>
#include <stdint.h>
#include "reader/book_cache.h"

struct ReflowParams {
  const lv_font_t *font;
  lv_coord_t page_w;
  lv_coord_t page_h;
  lv_coord_t line_space;
  uint8_t face;      // identity only (folded into skey)
  uint8_t size_step; // identity only
};

// 8 hex chars identifying one pagination (font/size/geometry). out[9].
void reflow_skey(const ReflowParams *p, char out[9]);

// --- lazy per-chapter build ----------------------------------
// idx/<skey>/NNN.u32 already holds this chapter's pagination.
bool reflow_chapter_ready(const char *id, const char *skey, int chapter);
// Paginate one chapter now: writes idx/<skey>/NNN.u32, returns page count
// (>=1), or -1 on an SD error.
int reflow_paginate_chapter(const char *id, const char *skey, int chapter,
                            const ReflowParams *p);

// --- read-time access -----------------------------------------
void reflow_set_book(const char *id, const char *skey); // which book/skey to read
void reflow_reset();                                    // free caches

// Load one chapter's offset table; returns its page count (0 on failure).
int reflow_load_chapter(int chapter);
// Page index within the currently loaded chapter that contains `offset`.
int reflow_locate(uint32_t offset);
// Copy page `page` of the loaded chapter into buf; returns byte length,
// and (optional) its start offset in the chapter file.
int reflow_read_page(int chapter, int page, char *buf, int cap, uint32_t *start_off);
