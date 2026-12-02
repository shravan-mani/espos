// Simple bitmap paint app, structured like Notes:
//   * paint_open()        - the shared file-list screen (src/ui/filelist) of
//                           every .pnt painting on the card, with a "+" to make
//                           a new one. This is what the launcher PAINT tile opens.
//   * paint_editor_open() - a full-screen canvas editor for one painting, opened
//                           from a list row, the "+" action, or the file manager
//                           (.pnt -> APP_PAINT). Saves in place to the given path.
//
// Canvas = a full-bleed lv_canvas over a malloc'd 4-bit palette-indexed buffer
// (~32 KB, freed on close, heap-logged + guarded). Header: back chevron, a
// centred brush icon that opens the brush menu (size slider / type Draw·Fill·
// Erase / 16-colour picker / Clear / Rename), and a save icon. Draw with touch
// (press + drag) or the keypad (an on-canvas cursor: arrows move, ENTER toggles
// pen-down / floods for Fill) - both hit the same stamp / line / flood core.
#pragma once

void paint_open();
void paint_editor_open(const char *path);
