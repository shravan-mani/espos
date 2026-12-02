// Notes app (stage 10).
//
// This slice: the list view - a vertical list of notes with a bottom bar to
// sort by Name or Recent (persisted to NVS), keypad up/down through the list,
// ESC to focus the header, its back-chevron to return home. The real SD-backed note
// source and the text editor land with stage 6 (SD) + the rest of stage 10;
// for now the list is fed by a small in-memory stub.
//
// Opened from the launcher's APP_NOTES tile.
#pragma once

void notes_open();
