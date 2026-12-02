// Full-screen plain-text editor for the Notes app (stage 10).
//
// Opened from a Notes list row. Fills the screen below the status bar (no
// bottom bar), wraps at the screen edge, shows a block cursor moved by the
// arrow keys, and takes character input from the keypad indev (Serial stub
// now, CardKB later). The header reads "NOTES / <title>": tapping NOTES
// returns to the list, tapping the title opens a rename dialog. A save icon
// in the status cluster writes immediately; edits also autosave a beat after
// you stop typing. A trash icon beside it deletes the note after an "are you
// sure" confirm, then leaves the editor. Files above the size cap open
// read-only, because LVGL keeps the whole textarea buffer in the 48 KB LV_MEM
// pool.
#pragma once

void notes_editor_open(const char *path);
