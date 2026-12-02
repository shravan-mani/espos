#include "apps/books.h"
#include "apps/reader.h"
#include "reader/book_cache.h"
#include "ui/filelist.h"
#include "config.h"

#include <stddef.h>
#include <stdint.h>

// A book row was activated - hand the full path to the reflowing reader
// (epub/pdf). The reader module is only touched from here, so nothing it
// allocates exists until a book is actually opened.
static void books_on_open(const char *path) { reader_open(path); }

// "chapter / total" (e.g. "3/44"), from the reader's on-SD cache (meta.bin
// chapter count + pos.bin chapter). Nothing shown for a book never opened.
// `size` is the row's byte size, already captured by the filelist scan - the
// book id is FNV(path + size), so no SD.open is needed here at all.
static bool books_row_chapter(const char *path, uint32_t size, char *out,
                              size_t cap) {
  if (!size) return false;

  char id[9];
  book_id(path, size, id);
  BookMeta m;
  BookPos p;
  if (!book_meta_load(id, &m) || m.chapters == 0) return false;
  if (!book_pos_load(id, &p)) return false;

  book_chapter_label(p.chapter, m.chapters, out, cap);
  return true;
}

// Flat view over the whole card, filtered to e-book types (see notes.cpp).
static const FileListCfg kCfg = {
    /* title        */ "BOOKS",
    /* root         */ "/",
    /* nvs_sort_key */ NVS_KEY_BOOKSSORT,
    /* filter       */ APP_BOOKS,
    /* browse_dirs  */ false,
    /* strip_ext    */ true,
    /* show_type    */ true,
    /* new_ext      */ nullptr,
    /* on_open      */ books_on_open,
    /* row_annotate */ books_row_chapter,
};

void books_open() { filelist_open(&kCfg); }
