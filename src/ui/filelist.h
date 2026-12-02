// The "basic app" screen: espos header (title + back), a scrolling list of SD
// files, and a bottom bar with a Name / Recent sort toggle. Keypad up/down
// through the list; ESC switches focus to the header, and the back chevron (or
// root crumb) leaves - going up a directory first when browsing.
//
// The list is VIRTUALIZED: the scan holds up to ~600 files (packed, malloc'd
// while the screen is open) but only ~7 row widgets exist, recycled as the
// viewport scrolls, so file count is decoupled from the LVGL object pool.
// Keypad nav tracks a logical selection, not a widget.
//
// Notes, File manager, Books and Paint are all just a FileListCfg over this.
// Media and Calculator are not - they get bespoke UIs.
#pragma once

#include <lvgl.h>
#include "apps/apps.h"

struct FileListCfg {
  const char *title;        // header text (replaces "ESPOS")
  const char *root;         // where the scan starts, usually "/"
  const char *nvs_sort_key; // persist the sort mode here (<= 15 chars)
  AppId filter;             // APP_NONE = every file; else only app_shows_file(filter, name)
  bool browse_dirs;         // true  = File-manager view: one directory, folders shown,
                            //         tap a folder to descend; the back chevron goes
                            //         up a level, then out.
                            // false = flat view (Notes/Books): the whole card is walked
                            //         and every file matching `filter` is listed, wherever
                            //         it lives - the user dumps files anywhere.
  bool strip_ext;           // hide the extension in the row label (Notes/Books)
  bool show_type;           // right-aligned uppercase type badge per row (Notes/Books)
  const char *new_ext;      // non-null => a "+" header action creates an empty
                            //   "untitled<new_ext>" (e.g. ".txt") in the current
                            //   directory and opens it via on_open. null = no button.
  void (*on_open)(const char *full_path); // a non-directory row was activated
  // Optional: fill `out` with a short right-aligned annotation for a file row
  // (Books uses it for "N/M" chapter). Return false for no annotation. May be
  // null. `size` is the file's byte size, captured during the scan - the hook
  // gets it for free so it never has to re-open the file just to size it.
  bool (*row_annotate)(const char *full_path, uint32_t size, char *out, size_t cap);
};

// Open the screen. `cfg` must outlive it - pass a file-scope static. Only one
// file-list screen is ever open at a time (enforced).
void filelist_open(const FileListCfg *cfg);

// Re-scan the card and rebuild the list in place. No-op if no file-list screen
// is open. Call this when a viewer app (notes editor, ...) has changed the card
// underneath the still-mounted list - a deleted file vanishes and a freshly
// created one appears without waiting for a re-entry. Rebuilds synchronously, so
// call it only from outside LVGL event dispatch (an lv_async_call callback or an
// app's deferred teardown).
void filelist_refresh(void);
