// Small path-string helpers, shared by the apps that juggle SD paths
// (notes editor, paint, reader, file dispatch, the file list).
//
// All operate on '/'-separated POSIX-style paths as used by SD.h. None
// allocate; the char* returners point into the input string.
#pragma once

#include <stddef.h>

// basename minus its extension, into out (NUL-terminated, truncated to cap-1).
// "/a/b/note.txt" -> "note";  "/a/b/name" -> "name";  a leading-dot basename
// keeps its dot (".vimrc" -> ".vimrc").
void path_stem(const char *p, char *out, size_t cap);

// Parent directory of p, into out. "/a/b/c.txt" -> "/a/b";  "/c.txt" -> "/";
// "c.txt" (no slash) -> "/".
void path_dir(const char *p, char *out, size_t cap);

// Pointer to the basename inside p (past the last '/', or p itself).
const char *path_base(const char *p);

// Extension without the dot, for type matching: "note.txt" -> "txt".
// No extension (or a trailing dot with nothing after) -> "". A leading-dot
// basename counts as an extension (".gitignore" -> "gitignore"), matching the
// old app_for_file() behaviour.
const char *path_ext(const char *p);

// Extension WITH the dot, for rebuilding a filename after a rename:
// "note.txt" -> ".txt". No real extension -> "". A leading-dot basename is
// NOT treated as an extension here (".vimrc" -> "").
const char *path_ext_dot(const char *p);

// Join dir + leaf into dst with exactly one separator, handling a "/" root:
// ("/", "a.txt") -> "/a.txt";  ("/a/b", "c.txt") -> "/a/b/c.txt".
void path_join(char *dst, size_t cap, const char *dir, const char *leaf);
