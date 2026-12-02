#include "apps/files.h"
#include "apps/apps.h"
#include "apps/notes_editor.h"
#include "apps/reader.h"
#include "apps/paint.h"
#include "ui/filelist.h"
#include "config.h"
#include <Arduino.h>

// A file was activated in the browser - dispatch to the matching viewer.
static void files_on_open(const char *path) {
  switch (app_for_file(path)) {
    case APP_NOTES: notes_editor_open(path); break;
    case APP_BOOKS: reader_open(path); break; // reader shows its own message for non-epub/pdf
    case APP_PAINT: paint_editor_open(path); break;
    default:
      Serial.printf("files: %s -> %s (no viewer)\n", path,
                    app_id_name(app_for_file(path)));
      break;
  }
}

// File manager = the shared file-list screen, unfiltered. Flat like Notes/Books:
// the whole card is walked and every file is listed wherever it lives - no folder
// rows, no descending. The user dumps files anywhere; the typed apps filter, FILES
// shows the lot.
static const FileListCfg kCfg = {
    /* title        */ "FILES",
    /* root         */ "/",
    /* nvs_sort_key */ NVS_KEY_FILESSORT,
    /* filter       */ APP_NONE,
    /* browse_dirs  */ false,
    /* strip_ext    */ false,
    /* show_type    */ false,
    /* new_ext      */ nullptr,
    /* on_open      */ files_on_open,
    /* row_annotate */ nullptr,
};

void files_open() { filelist_open(&kCfg); }
