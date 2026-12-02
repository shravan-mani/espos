// App identity + file-type dispatch.
//
// Every launcher tile and every "open this file" path routes through an
// AppId. app_for_file() maps a filename to the app that should open it - the
// file manager (step 9) uses it to dispatch, Notes (step 10) uses it to
// filter its list, and the launcher uses app_id_name() for its activation
// log until real dispatch lands in step 7.
#pragma once

enum AppId {
  APP_NONE = 0,
  APP_NOTES,
  APP_FILES,
  APP_BOOKS,
  APP_MEDIA, // audio + video + images
  APP_CALC,
  APP_SETTINGS,
  APP_PAINT, // simple bitmap paint app (.pnt)
};

// Which app opens this path, by extension (case-insensitive, last "." wins).
// APP_NONE if nothing claims it - the file manager still lists/renames/deletes
// such files, it just has no viewer to hand them to.
AppId app_for_file(const char *path);

// Whether this file belongs in `app`'s own list view:
//   APP_FILES              - everything (the browser is the catch-all, incl.
//                            types no viewer app claims)
//   APP_NOTES/BOOKS/MEDIA  - only files app_for_file() routes to it, so each
//                            type shows up in exactly one app plus FILES
//   anything else          - false (CALC / SETTINGS don't list files)
bool app_shows_file(AppId app, const char *path);

// Canonical filename ordering for every list view: case-insensitive with a
// case-sensitive tiebreak so the sort is stable. Returns <0 / 0 / >0.
int filename_cmp(const char *a, const char *b);

// Stable uppercase short name, for logs and the launcher.
const char *app_id_name(AppId id);
