// Books app - the shared file-list screen (flat walk of the whole card,
// filtered to e-book types). Activating a row hands the path to reader_open()
// (src/apps/reader.cpp): EPUB reflows fully, PDF is best-effort text.
// Opened from the launcher's APP_BOOKS tile.
#pragma once

void books_open();
