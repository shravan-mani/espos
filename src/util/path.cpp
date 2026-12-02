#include "util/path.h"
#include <stdio.h>
#include <string.h>

// stem_of() from notes_editor.cpp / paint.cpp, filename_stem() from reader.cpp -
// all three were byte-for-byte this.
void path_stem(const char *p, char *out, size_t cap) {
  if (cap == 0) return;
  const char *s = p ? strrchr(p, '/') : nullptr;
  s = s ? s + 1 : (p ? p : "");
  const char *dot = strrchr(s, '.');
  size_t n = (dot && dot != s) ? (size_t)(dot - s) : strlen(s);
  if (n >= cap) n = cap - 1;
  memcpy(out, s, n);
  out[n] = '\0';
}

// dir_of() from notes_editor.cpp / paint.cpp.
void path_dir(const char *p, char *out, size_t cap) {
  if (cap == 0) return;
  const char *s = p ? strrchr(p, '/') : nullptr;
  if (!s) {
    if (cap >= 2) {
      out[0] = '/';
      out[1] = '\0';
    } else {
      out[0] = '\0';
    }
    return;
  }
  size_t n = (s == p) ? 1 : (size_t)(s - p);
  if (n >= cap) n = cap - 1;
  memcpy(out, p, n);
  out[n] = '\0';
}

// basename_of() from filelist.cpp.
const char *path_base(const char *p) {
  if (!p) return "";
  const char *s = strrchr(p, '/');
  return s ? s + 1 : p;
}

// ext_of() from apps.cpp - matches on the extension, treats a leading-dot
// basename as having one, requires at least one char after the dot.
const char *path_ext(const char *p) {
  const char *base = path_base(p);
  const char *dot = strrchr(base, '.');
  return (dot && dot[1]) ? dot + 1 : "";
}

// ext_of() from notes_editor.cpp / paint.cpp - used to rebuild a name on
// rename, so a leading-dot basename is not an extension.
const char *path_ext_dot(const char *p) {
  const char *base = path_base(p);
  const char *dot = strrchr(base, '.');
  return (dot && dot != base) ? dot : "";
}

// join_path() from filelist.cpp.
void path_join(char *dst, size_t cap, const char *dir, const char *leaf) {
  if (strcmp(dir, "/") == 0)
    snprintf(dst, cap, "/%s", leaf);
  else
    snprintf(dst, cap, "%s/%s", dir, leaf);
}
