#include "apps/notes.h"
#include "apps/notes_editor.h"
#include "ui/filelist.h"
#include "config.h"

// A note row was activated - hand the full path to the full-screen editor.
static void notes_on_open(const char *path) { notes_editor_open(path); }

// Notes = the shared file-list screen. browse_dirs=false makes it a flat view:
// the whole card is walked and every text file app_for_file() routes to NOTES
// is listed, wherever it sits - the user drops files anywhere, the OS filters.
// Rows show the name without its extension plus a right-aligned type badge.
static const FileListCfg kCfg = {
    /* title        */ "NOTES",
    /* root         */ "/",
    /* nvs_sort_key */ NVS_KEY_NOTESSORT,
    /* filter       */ APP_NOTES,
    /* browse_dirs  */ false,
    /* strip_ext    */ true,
    /* show_type    */ true,
    /* new_ext      */ ".txt", // "+" in the header makes an untitled note
    /* on_open      */ notes_on_open,
    /* row_annotate */ nullptr,
};

void notes_open() { filelist_open(&kCfg); }
