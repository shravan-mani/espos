// On-SD cache for the reader, plus the shared "extract a book to plain text"
// job interface that epub.cpp / pdf.cpp implement.
//
// Layout under BOOK_CACHE_ROOT/<id>/ (see config.h):
//   meta.bin              format, chapter count, source size, title
//   pos.bin              last reading position (chapter + char offset)
//   text/NNN.txt         extracted UTF-8, one file per chapter/page  (tier 1)
//   idx/<skey>/NNN.u32   page-start offsets for one render setting   (tier 2)
//
// Both tiers are filled LAZILY, one chapter at a time, as the reader navigates
// into that chapter (see src/apps/reader.cpp) - opening a book never streams
// the whole archive. Chapter index == spine-item / PDF-page index. Tier 1 is
// font-independent so it survives setting changes; reflow.cpp owns tier 2.
// Position is stored as a char offset, never a page number, so it too survives
// re-pagination.
#pragma once

#include <stddef.h>
#include <stdint.h>

enum BookFormat { BF_NONE = 0, BF_EPUB, BF_PDF };

// Step / result codes shared by the extractor and reflow.
enum BxStatus {
  BX_OK = 0,      // finished successfully
  BX_MORE,        // a step did one unit, more remain
  BX_CANCEL,      // caller asked to stop
  BX_ERR_OPEN,    // can't open the source file
  BX_ERR_FORMAT,  // not a recognisable epub / pdf
  BX_DRM,         // epub is encrypted (Adobe ADEPT etc.)
  BX_ENCRYPTED,   // pdf has /Encrypt
  BX_NO_TEXT,     // pdf carried no extractable text (likely scanned)
  BX_TOOBIG,      // structure exceeds a hard cap
  BX_ERR_SD,      // SD write failed
  BX_ERR_MEM,     // out of heap
};

struct BookMeta {
  uint16_t version;
  uint16_t format;     // BookFormat
  uint16_t chapters;
  uint16_t truncated;  // 1 = text was capped somewhere
  uint32_t src_size;
  char title[80];
};

struct BookPos {
  uint16_t chapter;
  uint16_t _pad;
  uint32_t offset;   // byte offset into that chapter's text file
  uint32_t opened;   // millis-ish stamp, for GC ordering
};

// --- identity / paths ---------------------------------------------

void book_id(const char *path, uint32_t src_size, char id_out[9]);

// BOOK_CACHE_ROOT/<id> into `out`; creates root, <id>, <id>/text, <id>/idx.
// false on SD failure.
bool book_cache_ensure(const char *id, char out[80]);

void book_text_path(const char *id, int chapter, char out[96]);

// tier-1 text for one chapter is already extracted (text/NNN.txt exists).
bool book_chapter_text_ready(const char *id, int chapter);

// --- meta / position --------------------------------------------

bool book_meta_load(const char *id, BookMeta *m);
bool book_meta_save(const char *id, const BookMeta *m);
bool book_pos_load(const char *id, BookPos *p);
void book_pos_save(const char *id, const BookPos *p);

// "chapter I'm on / total", 1-based (e.g. "3/44") into `out`. Cheapest possible
// progress readout - no SD I/O, no length weighting, no within-chapter offset -
// so it can run once per row while the Books list is built. Shared by the list
// badge and the reader header so both always agree. `out` always gets a string
// (at least "0/0") when cap > 0.
void book_chapter_label(uint16_t chapter, uint16_t chapters, char *out, size_t cap);

// The structure is known: meta.bin present and its src_size matches. Individual
// chapters may or may not be extracted yet - that is checked per chapter.
bool book_cache_fresh(const char *id, uint32_t src_size, BookMeta *m_out);

// Delete everything except the newest BOOK_CACHE_KEEP book dirs (keep_id is
// always retained and treated as newest).
void book_cache_gc(const char *keep_id);

// Delete stale idx/<skey> paginations, keeping only `keep_skey` (a font/size
// change leaves the old ones behind).
void book_cache_prune_idx(const char *id, const char *keep_skey);

// --- extraction job (implemented by epub.cpp / pdf.cpp) ----------
//
// The job stays alive for the whole reading session (the reader owns it): the
// source archive is kept open and each chapter is extracted on demand.

struct ExtractJob;

// `cache_dir` is book_cache_ensure()'s output. On failure returns nullptr and
// sets *err.
ExtractJob *extract_begin(const char *path, const char *cache_dir, BookFormat fmt,
                          BxStatus *err);

// Chapter count (== spine items / PDF pages). Valid right after extract_begin.
int extract_unit_count(ExtractJob *j);

// Extract one chapter's text into `out_path`. BX_OK, BX_ERR_SD, BX_ERR_MEM.
BxStatus extract_chapter(ExtractJob *j, int idx, const char *out_path);

// Fill chapters / title / truncated. Call right after extract_begin.
void extract_get_meta(ExtractJob *j, BookFormat fmt, BookMeta *meta);

// Re-open the source archive after sd_remount() (the retry path). false = the
// card is still unreadable.
bool extract_reopen(ExtractJob *j, const char *path);

// Free the job (any time).
void extract_free(ExtractJob *j);
