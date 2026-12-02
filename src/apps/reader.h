// EPUB / PDF reader. Opened only when a book row is activated (Books list, or
// the file manager for a .epub/.pdf) - nothing here runs or allocates at boot.
//
// Full-screen reflowing page view: text wraps to the screen, images are
// stripped to an "[image]" marker, pages turn by tap (left/right third) or
// arrow key, the centre third / a header button / ENTER opens the settings
// menu (text size, page colour, font). Reading position, and all three
// settings, persist. See src/reader/ for the extraction + pagination engine.
#pragma once

void reader_open(const char *path);
