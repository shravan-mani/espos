// EPUB -> plain-text extraction. Structural parse up front; each spine item
// (chapter) is extracted lazily, on demand, one at a time, so opening a book
// never streams the whole archive at once (see src/apps/reader.cpp).
//
// Reads META-INF/container.xml -> the OPF -> the <spine> reading order at
// epub_begin(); epub_extract_chapter() then streams one XHTML item through
// html_text.cpp into a caller-named text file. EPUB2 and EPUB3; DRM
// (META-INF/encryption.xml) is refused up front.
#pragma once

#include <stdint.h>
#include "reader/book_cache.h"

struct EpubJob;

// Parse container.xml + OPF, resolve the spine to (x)html hrefs, and keep the
// ZIP open for the lifetime of the job. nullptr + *err on failure.
EpubJob *epub_begin(const char *path, const char *cache_dir, BxStatus *err);

// Number of readable spine items = chapter count. Chapter index == spine index
// (no compaction of near-empty items).
int epub_spine_count(EpubJob *j);

// Stream spine item `idx` through the tag-stripper into `out_path` (overwritten).
// BX_OK (incl. an empty item -> empty file), BX_ERR_SD, BX_ERR_MEM.
BxStatus epub_extract_chapter(EpubJob *j, int idx, const char *out_path);

// Fill chapters / title / (structural) truncated. Safe to call right after
// epub_begin - it needs no chapter extraction.
void epub_get_meta(EpubJob *j, BookMeta *meta);

// Re-open the SD file + ZIP after sd_remount() invalidated the handle. The
// already-parsed spine list is kept. false = still unreadable.
bool epub_reopen(EpubJob *j, const char *path);

void epub_free(EpubJob *j);
