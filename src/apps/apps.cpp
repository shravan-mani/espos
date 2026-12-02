#include "apps/apps.h"
#include "util/path.h"
#include <ctype.h>
#include <string.h>

namespace {

struct Assoc {
  const char *ext; // lowercase, no dot
  AppId app;
};

// Extension -> app. Keep lowercase; matching is case-insensitive.
const Assoc kAssoc[] = {
    // plain text -> Notes
    {"txt", APP_NOTES},  {"md", APP_NOTES},   {"markdown", APP_NOTES},
    {"text", APP_NOTES}, {"log", APP_NOTES},  {"csv", APP_NOTES},
    {"ini", APP_NOTES},  {"cfg", APP_NOTES},

    // e-books -> Books
    {"epub", APP_BOOKS}, {"mobi", APP_BOOKS}, {"azw3", APP_BOOKS},
    {"fb2", APP_BOOKS},  {"pdf", APP_BOOKS},

    // espos paint document -> Paint
    {"pnt", APP_PAINT},

    // audio -> Media
    {"mp3", APP_MEDIA},  {"wav", APP_MEDIA},  {"m4a", APP_MEDIA},
    {"aac", APP_MEDIA},  {"ogg", APP_MEDIA},  {"flac", APP_MEDIA},

    // video -> Media
    {"mp4", APP_MEDIA},  {"m4v", APP_MEDIA},  {"mov", APP_MEDIA},
    {"mkv", APP_MEDIA},  {"avi", APP_MEDIA},  {"webm", APP_MEDIA},

    // images -> Media
    {"jpg", APP_MEDIA},  {"jpeg", APP_MEDIA}, {"png", APP_MEDIA},
    {"gif", APP_MEDIA},  {"bmp", APP_MEDIA},  {"webp", APP_MEDIA},
};

bool iequals(const char *a, const char *b) {
  while (*a && *b) {
    if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
    ++a;
    ++b;
  }
  return *a == *b;
}

} // namespace

AppId app_for_file(const char *path) {
  const char *e = path_ext(path);
  if (!*e) return APP_NONE;
  for (const Assoc &a : kAssoc)
    if (iequals(e, a.ext)) return a.app;
  return APP_NONE;
}

bool app_shows_file(AppId app, const char *path) {
  if (app == APP_FILES) return true;   // the browser lists everything
  if (app == APP_NONE) return false;
  return app_for_file(path) == app;    // CALC / SETTINGS never match anything
}

int filename_cmp(const char *a, const char *b) {
  const char *a0 = a, *b0 = b;
  for (; *a && *b; ++a, ++b) {
    int ca = tolower((unsigned char)*a);
    int cb = tolower((unsigned char)*b);
    if (ca != cb) return ca - cb;
  }
  if (*a != *b) return (unsigned char)*a - (unsigned char)*b; // shorter name first
  return strcmp(a0, b0); // identical ignoring case -> case-sensitive tiebreak
}

const char *app_id_name(AppId id) {
  switch (id) {
    case APP_NOTES: return "NOTES";
    case APP_FILES: return "FILES";
    case APP_BOOKS: return "BOOKS";
    case APP_MEDIA: return "MEDIA";
    case APP_CALC: return "CALC";
    case APP_SETTINGS: return "SETTINGS";
    case APP_PAINT: return "PAINT";
    default: return "NONE";
  }
}
