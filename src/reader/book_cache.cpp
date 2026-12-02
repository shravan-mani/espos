#include "reader/book_cache.h"
#include "format/epub.h"
#include "format/pdf.h"
#include "config.h"

#include <Arduino.h>
#include <SD.h>
#include <stdlib.h>
#include <string.h>

namespace {

// v2: chapter index == spine-item / PDF-page index (v1 compacted out near-empty
// items, so a v1 cache's text/NNN.txt numbering no longer matches).
const uint16_t kMetaVersion = 2;

void fnv_hex(const char *s, uint32_t extra, char out[9]) {
  uint32_t h = 2166136261u;
  for (const uint8_t *p = (const uint8_t *)s; *p; p++) {
    h ^= *p;
    h *= 16777619u;
  }
  for (int i = 0; i < 4; i++) {
    h ^= (extra >> (i * 8)) & 0xFF;
    h *= 16777619u;
  }
  static const char hx[] = "0123456789abcdef";
  for (int i = 0; i < 8; i++) out[i] = hx[(h >> ((7 - i) * 4)) & 0xF];
  out[8] = '\0';
}

bool ensure_one(const char *path) {
  if (SD.exists(path)) return true;
  if (SD.mkdir(path)) return true;
  Serial.printf("book_cache: mkdir failed: %s\n", path);
  return false;
}

// Recursively delete a directory tree.
void rm_rf(const char *path) {
  File d = SD.open(path);
  if (!d) return;
  if (!d.isDirectory()) {
    d.close();
    SD.remove(path);
    return;
  }
  char child[128];
  for (File f = d.openNextFile(); f; f = d.openNextFile()) {
    snprintf(child, sizeof(child), "%s/%s", path,
             strrchr(f.name(), '/') ? strrchr(f.name(), '/') + 1 : f.name());
    bool is_dir = f.isDirectory();
    f.close();
    if (is_dir) rm_rf(child);
    else SD.remove(child);
  }
  d.close();
  SD.rmdir(path);
}

} // namespace

void book_id(const char *path, uint32_t src_size, char id_out[9]) {
  fnv_hex(path, src_size, id_out);
}

bool book_cache_ensure(const char *id, char out[80]) {
  if (!ensure_one("/.espos")) return false;
  if (!ensure_one(BOOK_CACHE_ROOT)) return false;
  snprintf(out, 80, "%s/%s", BOOK_CACHE_ROOT, id);
  if (!ensure_one(out)) return false;
  char sub[96];
  snprintf(sub, sizeof(sub), "%s/text", out);
  if (!ensure_one(sub)) return false;
  snprintf(sub, sizeof(sub), "%s/idx", out);
  if (!ensure_one(sub)) return false;
  return true;
}

void book_text_path(const char *id, int chapter, char out[96]) {
  snprintf(out, 96, "%s/%s/text/%03d.txt", BOOK_CACHE_ROOT, id, chapter);
}

bool book_chapter_text_ready(const char *id, int chapter) {
  char t[96];
  book_text_path(id, chapter, t);
  return SD.exists(t);
}

// --- meta / pos -----------------------------------------------------

bool book_meta_load(const char *id, BookMeta *m) {
  char p[80];
  snprintf(p, sizeof(p), "%s/%s/meta.bin", BOOK_CACHE_ROOT, id);
  File f = SD.open(p, "r");
  if (!f) return false;
  int n = f.read((uint8_t *)m, sizeof(*m));
  f.close();
  return n == (int)sizeof(*m) && m->version == kMetaVersion;
}

bool book_meta_save(const char *id, const BookMeta *m) {
  char p[80];
  snprintf(p, sizeof(p), "%s/%s/meta.bin", BOOK_CACHE_ROOT, id);
  SD.remove(p);
  File f = SD.open(p, "w");
  if (!f) return false;
  int n = f.write((const uint8_t *)m, sizeof(*m));
  f.close();
  return n == (int)sizeof(*m);
}

bool book_pos_load(const char *id, BookPos *p) {
  char pth[80];
  snprintf(pth, sizeof(pth), "%s/%s/pos.bin", BOOK_CACHE_ROOT, id);
  File f = SD.open(pth, "r");
  if (!f) return false;
  int n = f.read((uint8_t *)p, sizeof(*p));
  f.close();
  return n == (int)sizeof(*p);
}

void book_pos_save(const char *id, const BookPos *p) {
  char pth[80];
  snprintf(pth, sizeof(pth), "%s/%s/pos.bin", BOOK_CACHE_ROOT, id);
  SD.remove(pth);
  File f = SD.open(pth, "w");
  if (!f) return;
  f.write((const uint8_t *)p, sizeof(*p));
  f.close();
}

void book_chapter_label(uint16_t chapter, uint16_t chapters, char *out,
                        size_t cap) {
  if (!out || !cap) return;
  uint16_t cur =
      chapters ? (uint16_t)(chapter < chapters ? chapter + 1 : chapters) : 0;
  snprintf(out, cap, "%u/%u", (unsigned)cur, (unsigned)chapters);
}

bool book_cache_fresh(const char *id, uint32_t src_size, BookMeta *m_out) {
  BookMeta m;
  if (!book_meta_load(id, &m)) return false;
  if (m.src_size != src_size || m.chapters == 0) return false;
  // The structure is known. Individual text/NNN.txt files fill in lazily, so no
  // per-chapter spot-check here - see book_chapter_text_ready().
  if (m_out) *m_out = m;
  return true;
}

// --- GC -----------------------------------------------------------

void book_cache_gc(const char *keep_id) {
  File root = SD.open(BOOK_CACHE_ROOT);
  if (!root || !root.isDirectory()) {
    if (root) root.close();
    return;
  }

  // Collect (name, mtime); keep newest BOOK_CACHE_KEEP.
  struct E {
    char name[16];
    uint32_t t;
  };
  E ents[16];
  int n = 0;
  for (File f = root.openNextFile(); f && n < 16; f = root.openNextFile()) {
    if (f.isDirectory()) {
      const char *bn = strrchr(f.name(), '/');
      bn = bn ? bn + 1 : f.name();
      strlcpy(ents[n].name, bn, sizeof(ents[n].name));
      // use pos.bin mtime as "last opened"; fall back to dir mtime
      char pb[80];
      snprintf(pb, sizeof(pb), "%s/%s/pos.bin", BOOK_CACHE_ROOT, ents[n].name);
      File pf = SD.open(pb, "r");
      ents[n].t = pf ? (uint32_t)pf.getLastWrite() : (uint32_t)f.getLastWrite();
      if (pf) pf.close();
      n++;
    }
    f.close();
  }
  root.close();
  if (n <= BOOK_CACHE_KEEP) return;

  // selection sort by t descending, delete everything past the keep count
  for (int i = 0; i < n; i++) {
    int best = i;
    for (int j = i + 1; j < n; j++)
      if (ents[j].t > ents[best].t) best = j;
    E tmp = ents[i];
    ents[i] = ents[best];
    ents[best] = tmp;
  }
  for (int i = BOOK_CACHE_KEEP; i < n; i++) {
    if (keep_id && strcmp(ents[i].name, keep_id) == 0) continue;
    char dir[80];
    snprintf(dir, sizeof(dir), "%s/%s", BOOK_CACHE_ROOT, ents[i].name);
    Serial.printf("book_cache: gc %s\n", dir);
    rm_rf(dir);
  }
}

void book_cache_prune_idx(const char *id, const char *keep_skey) {
  char idxroot[80];
  snprintf(idxroot, sizeof(idxroot), "%s/%s/idx", BOOK_CACHE_ROOT, id);
  File d = SD.open(idxroot);
  if (!d || !d.isDirectory()) {
    if (d) d.close();
    return;
  }
  char victims[6][16];
  int nv = 0;
  for (File f = d.openNextFile(); f && nv < 6; f = d.openNextFile()) {
    if (f.isDirectory()) {
      const char *bn = strrchr(f.name(), '/');
      bn = bn ? bn + 1 : f.name();
      if (strcmp(bn, keep_skey) != 0) strlcpy(victims[nv++], bn, sizeof(victims[0]));
    }
    f.close();
  }
  d.close();
  for (int i = 0; i < nv; i++) {
    char dir[112];
    snprintf(dir, sizeof(dir), "%s/%s", idxroot, victims[i]);
    Serial.printf("book_cache: prune idx %s\n", dir);
    rm_rf(dir);
  }
}

// --- extraction job dispatch ------------------------------------

struct ExtractJob {
  BookFormat fmt;
  EpubJob *epub;
  PdfJob *pdf;
};

ExtractJob *extract_begin(const char *path, const char *cache_dir, BookFormat fmt,
                          BxStatus *err) {
  ExtractJob *j = (ExtractJob *)calloc(1, sizeof(ExtractJob));
  if (!j) {
    *err = BX_ERR_MEM;
    return nullptr;
  }
  j->fmt = fmt;
  if (fmt == BF_EPUB) j->epub = epub_begin(path, cache_dir, err);
  else if (fmt == BF_PDF) j->pdf = pdf_begin(path, cache_dir, err);
  else *err = BX_ERR_FORMAT;

  if (!j->epub && !j->pdf) {
    free(j);
    return nullptr;
  }
  return j;
}

int extract_unit_count(ExtractJob *j) {
  if (!j) return 0;
  if (j->epub) return epub_spine_count(j->epub);
  if (j->pdf) return pdf_page_count(j->pdf);
  return 0;
}

BxStatus extract_chapter(ExtractJob *j, int idx, const char *out_path) {
  if (!j) return BX_ERR_FORMAT;
  if (j->epub) return epub_extract_chapter(j->epub, idx, out_path);
  if (j->pdf) return pdf_extract_page(j->pdf, idx, out_path);
  return BX_ERR_FORMAT;
}

void extract_get_meta(ExtractJob *j, BookFormat fmt, BookMeta *meta) {
  meta->version = kMetaVersion;
  meta->format = (uint16_t)fmt;
  if (j->epub) epub_get_meta(j->epub, meta);
  else if (j->pdf) pdf_get_meta(j->pdf, meta);
}

bool extract_reopen(ExtractJob *j, const char *path) {
  if (!j) return false;
  if (j->epub) return epub_reopen(j->epub, path);
  if (j->pdf) return pdf_reopen(j->pdf, path);
  return false;
}

void extract_free(ExtractJob *j) {
  if (!j) return;
  if (j->epub) epub_free(j->epub);
  if (j->pdf) pdf_free(j->pdf);
  free(j);
}
