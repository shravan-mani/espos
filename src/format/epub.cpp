#include "format/epub.h"
#include "format/zip.h"
#include "format/html_text.h"
#include "reader/book_cache.h"

#include <Arduino.h>
#include <SD.h>
#include <new>
#include <stdlib.h>
#include <string.h>

namespace {

const int kMaxSpine = 400;
const uint32_t kChapterCap = 500u * 1024;      // per chapter, bytes of text

// --- small string helpers ---------------------------------------

void lower_ascii(char *s) {
  for (; *s; s++)
    if (*s >= 'A' && *s <= 'Z') *s += 32;
}

// Extract attribute `name` from a tag string like: item id="x" href="y/z.xhtml"
bool tag_attr(const char *tag, const char *name, char *out, int cap) {
  int nl = strlen(name);
  const char *p = tag;
  while ((p = strstr(p, name)) != nullptr) {
    const char *a = p;
    p += nl;
    // require a delimiter before the name and '=' (maybe spaced) after
    if (a != tag && a[-1] != ' ' && a[-1] != '\t' && a[-1] != '\n') continue;
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '=') continue;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    char q = *p;
    if (q != '"' && q != '\'') continue;
    p++;
    int i = 0;
    while (*p && *p != q && i < cap - 1) out[i++] = *p++;
    out[i] = '\0';
    return true;
  }
  return false;
}

void url_decode(char *s) {
  char *w = s;
  for (char *r = s; *r; r++) {
    if (*r == '%' && r[1] && r[2]) {
      auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
      };
      int hi = hex(r[1]), lo = hex(r[2]);
      if (hi >= 0 && lo >= 0) {
        *w++ = (char)((hi << 4) | lo);
        r += 2;
        continue;
      }
    }
    *w++ = *r;
  }
  *w = '\0';
}

// Resolve `href` (relative to `base_dir`) into `out`, collapsing ./ and ../,
// and dropping any #fragment.
void resolve_href(const char *base_dir, const char *href, char *out, int cap) {
  char work[256];
  if (base_dir[0])
    snprintf(work, sizeof(work), "%s/%s", base_dir, href);
  else
    snprintf(work, sizeof(work), "%s", href);

  char *hash = strchr(work, '#');
  if (hash) *hash = '\0';

  // normalise segments
  char *segs[32];
  int ns = 0;
  for (char *t = strtok(work, "/"); t && ns < 32; t = strtok(nullptr, "/")) {
    if (strcmp(t, ".") == 0) continue;
    if (strcmp(t, "..") == 0) {
      if (ns > 0) ns--;
      continue;
    }
    segs[ns++] = t;
  }
  int w = 0;
  for (int i = 0; i < ns; i++) {
    int need = strlen(segs[i]) + (i ? 1 : 0);
    if (w + need >= cap - 1) break;
    if (i) out[w++] = '/';
    strcpy(out + w, segs[i]);
    w += strlen(segs[i]);
  }
  out[w] = '\0';
}

void dirname_of(const char *path, char *out, int cap) {
  const char *slash = strrchr(path, '/');
  if (!slash) {
    out[0] = '\0';
    return;
  }
  int n = slash - path;
  if (n >= cap) n = cap - 1;
  memcpy(out, path, n);
  out[n] = '\0';
}

// --- streaming OPF scanner ------------------------------------------
//
// One inflate pass over the OPF. Collects the ordered <spine> idrefs and an
// id->href map for <manifest> items into two packed buffers, plus <dc:title>.

struct OpfScan {
  // tag accumulator
  char tag[600];
  int taglen;
  bool in_tag;
  // title capture
  bool grab_title;
  char title[80];
  int titlelen;
  // spine idrefs, packed "id\0id\0..."
  char *spine_buf;
  int spine_cap, spine_len, spine_n;
  // manifest map, packed "id\0href\0id\0href\0.."
  char *map_buf;
  int map_cap, map_len, map_n;
  bool over;
};

void opf_tag_done(OpfScan *s) {
  // s->tag holds the text between '<' and '>' (no brackets)
  char *t = s->tag;
  while (*t == ' ' || *t == '\t' || *t == '\n' || *t == '\r') t++;

  bool closing = (*t == '/');
  // element name (with any namespace prefix, e.g. "opf:item")
  char name[32];
  int i = 0;
  const char *p = t + (closing ? 1 : 0);
  while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r' && *p != '/' &&
         *p != '>' && i < 31)
    name[i++] = *p++;
  name[i] = '\0';
  lower_ascii(name);
  // bare name = after any "prefix:" (OPFs vary: default ns vs opf:/dc: prefixes)
  const char *bare = strchr(name, ':') ? strchr(name, ':') + 1 : name;

  if (strcmp(name, "dc:title") == 0 || strcmp(bare, "title") == 0) {
    if (closing) s->grab_title = false;
    else if (s->title[0] == '\0') { s->grab_title = true; s->titlelen = 0; }
    return;
  }
  if (closing) return;

  if (strcmp(bare, "itemref") == 0) {
    char idref[64];
    if (tag_attr(t, "idref", idref, sizeof(idref)) && s->spine_n < kMaxSpine) {
      int need = strlen(idref) + 1;
      if (s->spine_len + need <= s->spine_cap) {
        memcpy(s->spine_buf + s->spine_len, idref, need);
        s->spine_len += need;
        s->spine_n++;
      } else s->over = true;
    } else if (s->spine_n >= kMaxSpine) s->over = true;
    return;
  }
  if (strcmp(bare, "item") == 0) {
    char id[64], href[192];
    if (tag_attr(t, "id", id, sizeof(id)) &&
        tag_attr(t, "href", href, sizeof(href)) && s->map_n < kMaxSpine * 2) {
      url_decode(href);
      int need = strlen(id) + 1 + strlen(href) + 1;
      if (s->map_len + need <= s->map_cap) {
        strcpy(s->map_buf + s->map_len, id);
        s->map_len += strlen(id) + 1;
        strcpy(s->map_buf + s->map_len, href);
        s->map_len += strlen(href) + 1;
        s->map_n++;
      } else s->over = true;
    }
    return;
  }
}

// inflate/zip sink
bool opf_sink(void *ctx, const uint8_t *buf, int len) {
  OpfScan *s = (OpfScan *)ctx;
  for (int k = 0; k < len; k++) {
    char c = (char)buf[k];
    if (s->in_tag) {
      if (c == '>') {
        s->tag[s->taglen] = '\0';
        s->in_tag = false;
        opf_tag_done(s);
      } else if (s->taglen < (int)sizeof(s->tag) - 1) {
        s->tag[s->taglen++] = c;
      }
    } else if (c == '<') {
      s->in_tag = true;
      s->taglen = 0;
    } else if (s->grab_title) {
      if (s->titlelen < (int)sizeof(s->title) - 1 && c != '\r' && c != '\n')
        s->title[s->titlelen++] = c;
      s->title[s->titlelen] = '\0';
    }
  }
  return true;
}

// --- chapter writer sink ------------------------------------------

struct ChapWriter {
  File *out;
  uint32_t left;   // bytes still allowed
  bool capped;
  bool err;
};

bool chap_sink(void *ctx, const uint8_t *buf, int len) {
  ChapWriter *w = (ChapWriter *)ctx;
  if (w->left == 0) { w->capped = true; return false; }
  int take = len;
  if ((uint32_t)take > w->left) { take = (int)w->left; w->capped = true; }
  size_t wr = w->out->write(buf, take);
  if ((int)wr != take) { w->err = true; return false; }
  w->left -= (uint32_t)take;
  return !w->capped;
}

bool feed_bridge(void *ctx, const uint8_t *buf, int len) {
  return htext_feed((HtmlText *)ctx, buf, len);
}

} // namespace

// ================================================================

struct EpubJob {
  File f;
  Zip z;
  char cache_dir[80];
  char opfdir[96];
  char *href_buf; // packed "href\0href\0.." in spine order (resolved, xhtml only)
  int href_len;
  uint16_t href_off[kMaxSpine];
  int nspine;
  bool truncated;  // structural only (spine / manifest map capped)
  char title[80];
};

EpubJob *epub_begin(const char *path, const char *cache_dir, BxStatus *err) {
  EpubJob *j = new (std::nothrow) EpubJob();
  if (!j) { *err = BX_ERR_MEM; return nullptr; }
  strlcpy(j->cache_dir, cache_dir, sizeof(j->cache_dir));

  j->f = SD.open(path, "r");
  if (!j->f) {
    Serial.printf("epub: SD.open failed: %s\n", path);
    *err = BX_ERR_OPEN;
    delete j;
    return nullptr;
  }
  if (!zip_open(&j->z, &j->f)) {
    Serial.printf("epub: not a usable ZIP (size %u)\n", (unsigned)j->f.size());
    *err = BX_ERR_FORMAT;
    j->f.close();
    delete j;
    return nullptr;
  }
  Serial.printf("epub: zip ok - %u entries, cd@%u\n", j->z.n_entries,
                (unsigned)j->z.cd_ofs);
  if (zip_has(&j->z, "META-INF/encryption.xml")) {
    Serial.println("epub: encryption.xml present -> DRM");
    *err = BX_DRM;
    j->f.close();
    delete j;
    return nullptr;
  }

  // container.xml -> OPF path
  ZipEntry ce;
  if (!zip_locate(&j->z, "META-INF/container.xml", &ce)) {
    Serial.println("epub: META-INF/container.xml not found in CD");
    *err = BX_ERR_FORMAT;
    j->f.close();
    delete j;
    return nullptr;
  }
  struct MemBuf {
    char b[4096];
    int n;
  } mb = {{0}, 0};
  auto mem_sink = [](void *c, const uint8_t *buf, int len) -> bool {
    MemBuf *m = (MemBuf *)c;
    for (int i = 0; i < len && m->n < (int)sizeof(m->b) - 1; i++)
      m->b[m->n++] = (char)buf[i];
    m->b[m->n] = '\0';
    return true;
  };
  if (!zip_extract(&j->z, &ce, mem_sink, &mb) || mb.n == 0) {
    Serial.printf("epub: container.xml extract failed (method %u, %u->%u)\n",
                  ce.method, (unsigned)ce.comp_size, (unsigned)ce.uncomp_size);
    *err = BX_ERR_FORMAT;
    j->f.close();
    delete j;
    return nullptr;
  }

  // full-path = "..."  - tolerate whitespace around '=' and either quote
  char opfpath[200] = {0};
  {
    const char *fp = strstr(mb.b, "full-path");
    if (fp) {
      fp += 9;
      while (*fp == ' ' || *fp == '\t' || *fp == '\r' || *fp == '\n') fp++;
      if (*fp == '=') {
        fp++;
        while (*fp == ' ' || *fp == '\t' || *fp == '\r' || *fp == '\n') fp++;
        char q = *fp;
        if (q == '"' || q == '\'') {
          fp++;
          int i = 0;
          while (*fp && *fp != q && i < (int)sizeof(opfpath) - 1)
            opfpath[i++] = *fp++;
          opfpath[i] = '\0';
        }
      }
    }
  }
  if (!opfpath[0]) {
    Serial.printf("epub: no rootfile full-path in container.xml (%d bytes): %.120s\n",
                  mb.n, mb.b);
    *err = BX_ERR_FORMAT;
    j->f.close();
    delete j;
    return nullptr;
  }
  Serial.printf("epub: OPF = %s\n", opfpath);
  dirname_of(opfpath, j->opfdir, sizeof(j->opfdir));

  // OPF -> spine order + item map (streaming, two small packed buffers)
  ZipEntry oe;
  if (!zip_locate(&j->z, opfpath, &oe)) {
    Serial.printf("epub: OPF '%s' not found in CD\n", opfpath);
    *err = BX_ERR_FORMAT;
    j->f.close();
    delete j;
    return nullptr;
  }
  // Open-time peak is these three buffers + the ~43 KB inflate scratch of the
  // one OPF pass. map_buf trimmed 28 -> 20 KB (a manifest is rarely > ~200
  // items); href_buf is realloc'd down to its real length after the resolve
  // loop below.
  const int kMapCap = 20 * 1024;
  OpfScan *s = (OpfScan *)calloc(1, sizeof(OpfScan));
  char *spine_buf = (char *)malloc(6 * 1024);
  char *map_buf = (char *)malloc(kMapCap);
  if (!s || !spine_buf || !map_buf) {
    free(s);
    free(spine_buf);
    free(map_buf);
    *err = BX_ERR_MEM;
    j->f.close();
    delete j;
    return nullptr;
  }
  s->spine_buf = spine_buf;
  s->spine_cap = 6 * 1024;
  s->map_buf = map_buf;
  s->map_cap = kMapCap;
  bool ok = zip_extract(&j->z, &oe, opf_sink, s);
  Serial.printf("epub: OPF parsed - %d spine idrefs, %d manifest items%s\n",
                s->spine_n, s->map_n, ok ? "" : " (extract error)");
  if (!ok || s->spine_n == 0) {
    free(s);
    free(spine_buf);
    free(map_buf);
    *err = BX_ERR_FORMAT;
    j->f.close();
    delete j;
    return nullptr;
  }
  if (s->over) j->truncated = true;
  strlcpy(j->title, s->title, sizeof(j->title));

  // resolve spine idref -> href (grown into, then realloc'd down to fit)
  const int kHrefCapMax = kMaxSpine * 64;
  j->href_buf = (char *)malloc(kHrefCapMax);
  if (!j->href_buf) {
    free(s);
    free(spine_buf);
    free(map_buf);
    *err = BX_ERR_MEM;
    j->f.close();
    delete j;
    return nullptr;
  }
  j->href_len = 0;
  j->nspine = 0;
  const char *sp = s->spine_buf;
  for (int i = 0; i < s->spine_n; i++) {
    const char *idref = sp;
    sp += strlen(sp) + 1;
    // find in map
    const char *m = s->map_buf;
    const char *found = nullptr;
    for (int k = 0; k < s->map_n; k++) {
      const char *mid = m;
      const char *mhref = m + strlen(m) + 1;
      m = mhref + strlen(mhref) + 1;
      if (strcmp(mid, idref) == 0) { found = mhref; break; }
    }
    if (!found) continue;
    // keep only (x)html
    const char *dot = strrchr(found, '.');
    if (dot) {
      char ext[8];
      strlcpy(ext, dot + 1, sizeof(ext));
      lower_ascii(ext);
      if (strcmp(ext, "xhtml") && strcmp(ext, "html") && strcmp(ext, "htm") &&
          strcmp(ext, "xml"))
        continue;
    }
    char resolved[200];
    resolve_href(j->opfdir, found, resolved, sizeof(resolved));
    int need = strlen(resolved) + 1;
    if (j->href_len + need > kHrefCapMax || j->nspine >= kMaxSpine) {
      j->truncated = true;
      break;
    }
    j->href_off[j->nspine++] = (uint16_t)j->href_len;
    memcpy(j->href_buf + j->href_len, resolved, need);
    j->href_len += need;
  }

  free(s);
  free(spine_buf);
  free(map_buf);

  // hand back ~25 KB - the packed spine hrefs are usually only a few KB
  if (j->href_len > 0) {
    char *shr = (char *)realloc(j->href_buf, j->href_len);
    if (shr) j->href_buf = shr;
  }

  if (j->nspine == 0) {
    Serial.println("epub: spine idrefs resolved to 0 (x)html items - "
                   "manifest id/href mismatch?");
    *err = BX_ERR_FORMAT;
    j->f.close();
    free(j->href_buf);
    delete j;
    return nullptr;
  }
  Serial.printf("epub: %d readable spine items, opfdir='%s'\n", j->nspine,
                j->opfdir);
  return j;
}

int epub_spine_count(EpubJob *j) { return j ? j->nspine : 0; }

BxStatus epub_extract_chapter(EpubJob *j, int idx, const char *out_path) {
  if (!j || idx < 0 || idx >= j->nspine) return BX_ERR_FORMAT;
  const char *href = j->href_buf + j->href_off[idx];

  SD.remove(out_path);
  File out = SD.open(out_path, "w");
  if (!out) {
    Serial.printf("epub: SD.open(w) failed: %s\n", out_path);
    return BX_ERR_SD;
  }

  ZipEntry e;
  if (!zip_locate(&j->z, href, &e)) {
    // spine points at something not in the archive - leave an empty page so the
    // chapter slot still exists and navigation is not thrown off by one index.
    Serial.printf("epub: spine item %d not in zip: %s\n", idx, href);
    out.close();
    return BX_OK;
  }

  ChapWriter cw = {&out, kChapterCap, false, false};
  HtmlText *h = htext_begin(chap_sink, &cw);
  if (!h) {
    out.close();
    SD.remove(out_path);
    return BX_ERR_MEM;
  }
  bool zok = zip_extract(&j->z, &e, feed_bridge, h);
  htext_end(h);
  out.flush();
  uint32_t wrote = kChapterCap - cw.left;
  out.close();

  if (cw.err) {
    SD.remove(out_path);
    return BX_ERR_SD;
  }
  if (cw.capped) j->truncated = true;
  if (!zok) {
    // A dropout mid-read, a corrupt DEFLATE stream, or the inflate scratch
    // malloc failing. Never keep a half-written chapter - drop it and let the
    // caller retry (SD path) rather than silently show truncated text.
    Serial.printf("epub: spine item %d extract incomplete (%u bytes)\n", idx,
                  (unsigned)wrote);
    SD.remove(out_path);
    return wrote == 0 ? BX_ERR_MEM : BX_ERR_SD;
  }
  return BX_OK;
}

void epub_get_meta(EpubJob *j, BookMeta *meta) {
  meta->chapters = (uint16_t)j->nspine;
  meta->truncated = j->truncated ? 1 : 0;
  if (j->title[0]) strlcpy(meta->title, j->title, sizeof(meta->title));
}

bool epub_reopen(EpubJob *j, const char *path) {
  if (!j) return false;
  if (j->f) j->f.close();
  j->f = SD.open(path, "r");
  if (!j->f) {
    Serial.printf("epub: reopen SD.open failed: %s\n", path);
    return false;
  }
  if (!zip_open(&j->z, &j->f)) {
    Serial.println("epub: reopen zip_open failed");
    j->f.close();
    return false;
  }
  return true;
}

void epub_free(EpubJob *j) {
  if (!j) return;
  if (j->f) j->f.close();
  free(j->href_buf);
  delete j;
}
