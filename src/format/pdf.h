// Best-effort PDF text extraction. Structure (the object offset map + page
// list) is scanned at pdf_begin(); each page's text is extracted lazily, one
// page per call, so opening a PDF never decompresses the whole file at once.
//
// SCOPE - deliberately small (see pdf.cpp header comment):
//   * unencrypted only
//   * text-showing operators only (Tj TJ ' ") with Td/TD/T*/Tm for line breaks
//   * WinAnsi/Latin-1-ish byte->char mapping; NO ToUnicode CMaps, so subset
//     fonts may come out garbled
//   * no images, no columns, no original layout
//   * pdf_begin() samples page 0; if it yields almost nothing the whole doc is
//     reported BX_NO_TEXT ("looks scanned")
//
// Each PDF page becomes one "chapter" file. Chapter index == page index.
#pragma once

#include <stdint.h>
#include "reader/book_cache.h"

struct PdfJob;

PdfJob *pdf_begin(const char *path, const char *cache_dir, BxStatus *err);

// Number of page objects found = chapter count.
int pdf_page_count(PdfJob *j);

// Extract page `idx`'s text into `out_path` (overwritten). BX_OK (incl. a
// no-text page -> empty file), BX_ERR_SD.
BxStatus pdf_extract_page(PdfJob *j, int idx, const char *out_path);

// Fill chapters / title / truncated. Safe right after pdf_begin.
void pdf_get_meta(PdfJob *j, BookMeta *meta);

// Re-open the SD file after sd_remount(); the object map is kept.
bool pdf_reopen(PdfJob *j, const char *path);

void pdf_free(PdfJob *j);
