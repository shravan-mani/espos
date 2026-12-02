#include "reader/reflow.h"
#include "config.h"

#include <Arduino.h>
#include <SD.h>
#include <stdlib.h>
#include <string.h>

// _lv_txt_get_next_line / lv_font_get_line_height come in via <lvgl.h>
// (reflow.h). Using LVGL's own line breaker to measure means the page-view
// lv_label - same font, width and line spacing - renders in exactly the line
// count we counted here.

namespace {

const uint16_t kIdxMagic = 0xF00D;
const int kMaxPagesPerCh = 6000;
const int kReadBuf = 3072; // must hold one whole page of text

char s_id[9];
char s_skey[9];

int s_loaded_ch = -1;
uint32_t *s_off = nullptr; // [s_np + 1], page starts + trailing = filesize
int s_np = 0;

void idx_dir(const char *id, const char *skey, char out[96]) {
  snprintf(out, 96, "%s/%s/idx/%s", BOOK_CACHE_ROOT, id, skey);
}
void idx_path(const char *id, const char *skey, int ch, char out[112]) {
  snprintf(out, 112, "%s/%s/idx/%s/%03d.u32", BOOK_CACHE_ROOT, id, skey, ch);
}

int line_height(const ReflowParams *p) {
  int h = lv_font_get_line_height(p->font) + p->line_space;
  return h > 0 ? h : 1;
}

} // namespace

void reflow_skey(const ReflowParams *p, char out[9]) {
  char s[64];
  snprintf(s, sizeof(s), "v2:%u:%u:%d:%d:%d", (unsigned)p->face,
           (unsigned)p->size_step, (int)p->page_w, (int)p->page_h,
           (int)p->line_space);
  uint32_t h = 2166136261u;
  for (const char *c = s; *c; c++) { h ^= (uint8_t)*c; h *= 16777619u; }
  static const char hx[] = "0123456789abcdef";
  for (int i = 0; i < 8; i++) out[i] = hx[(h >> ((7 - i) * 4)) & 0xF];
  out[8] = '\0';
}

// --- lazy per-chapter build -------------------------------------

bool reflow_chapter_ready(const char *id, const char *skey, int chapter) {
  char ip[112];
  idx_path(id, skey, chapter, ip);
  if (!SD.exists(ip)) return false; // SD.open(,"r") on a missing file logs [E]
  File f = SD.open(ip, "r");
  if (!f) return false;
  uint16_t hdr[2];
  bool ok = f.read((uint8_t *)hdr, 4) == 4 && hdr[0] == kIdxMagic && hdr[1] > 0;
  f.close();
  return ok;
}

// Paginate one chapter: write idx/<skey>/<ch>.u32 = [magic:u16][npages:u16]
// [off0=0][off1]...[offN=filesize]. Returns page count (>=1) or -1 on error.
int reflow_paginate_chapter(const char *id, const char *skey, int ch,
                            const ReflowParams *p) {
  char d[96];
  idx_dir(id, skey, d);
  if (!SD.exists(d) && !SD.mkdir(d)) {
    Serial.printf("reflow: mkdir failed: %s\n", d);
    return -1;
  }

  char tp[96];
  book_text_path(id, ch, tp);
  File tf = SD.open(tp, "r");
  if (!tf) { Serial.printf("reflow: no text file: %s\n", tp); return -1; }
  uint32_t fsize = tf.size();

  char ip[112];
  idx_path(id, skey, ch, ip);
  if (SD.exists(ip)) SD.remove(ip); // SD.remove() on a missing file logs [E]
  File xf = SD.open(ip, "w");
  if (!xf) { tf.close(); return -1; }

  uint16_t hdr[2] = {kIdxMagic, 0};
  xf.write((uint8_t *)hdr, sizeof(hdr));

  const int max_lines =
      line_height(p) > 0 ? (p->page_h / line_height(p)) : 1;
  const int ml = max_lines > 0 ? max_lines : 1;

  char *buf = (char *)malloc(kReadBuf);
  if (!buf) { tf.close(); xf.close(); return -1; }

  uint32_t start = 0;
  int npages = 0;
  uint32_t zero = 0;
  xf.write((uint8_t *)&zero, 4); // off0 = 0

  while (start < fsize && npages < kMaxPagesPerCh) {
    tf.seek(start);
    int got = tf.read((uint8_t *)buf, kReadBuf - 1);
    if (got <= 0) break;
    buf[got] = '\0';

    int bp = 0;
    for (int ln = 0; ln < ml && buf[bp]; ln++) {
      lv_coord_t used = 0;
      uint32_t n = _lv_txt_get_next_line(buf + bp, p->font, 0, p->page_w, &used,
                                         LV_TEXT_FLAG_NONE);
      if (n == 0) { bp++; break; } // safety - never stall
      bp += (int)n;
    }
    if (bp == 0) bp = 1;

    // If we consumed the whole buffer but it wasn't the end of file, the page
    // may run longer than kReadBuf - accept the slight under-fill (rare; only
    // with a huge font + tiny line spacing).
    start += (uint32_t)bp;
    if (start > fsize) start = fsize;
    npages++;
    xf.write((uint8_t *)&start, 4); // offN
    yield();
  }
  if (npages == 0) { // empty chapter -> one empty page
    npages = 1;
    xf.write((uint8_t *)&fsize, 4);
  }

  free(buf);
  tf.close();
  xf.seek(2);
  uint16_t np16 = (uint16_t)(npages > 0xFFFF ? 0xFFFF : npages);
  xf.write((uint8_t *)&np16, 2);
  xf.close();
  return npages;
}

// --- read-time --------------------------------------------------

void reflow_set_book(const char *id, const char *skey) {
  reflow_reset();
  strlcpy(s_id, id, sizeof(s_id));
  strlcpy(s_skey, skey, sizeof(s_skey));
}

void reflow_reset() {
  free(s_off);
  s_off = nullptr;
  s_loaded_ch = -1;
  s_np = 0;
}

int reflow_load_chapter(int chapter) {
  if (chapter == s_loaded_ch && s_off) return s_np;
  free(s_off);
  s_off = nullptr;
  s_np = 0;
  s_loaded_ch = -1;

  char ip[112];
  idx_path(s_id, s_skey, chapter, ip);
  File f = SD.open(ip, "r");
  if (!f) return 0;
  uint16_t hdr[2];
  if (f.read((uint8_t *)hdr, 4) != 4 || hdr[0] != kIdxMagic) { f.close(); return 0; }
  int np = hdr[1];
  if (np <= 0 || np > kMaxPagesPerCh) { f.close(); return 0; }
  s_off = (uint32_t *)malloc((np + 1) * sizeof(uint32_t));
  if (!s_off) { f.close(); return 0; }
  int want = (np + 1) * (int)sizeof(uint32_t);
  if (f.read((uint8_t *)s_off, want) != want) {
    f.close();
    free(s_off);
    s_off = nullptr;
    return 0;
  }
  f.close();
  s_np = np;
  s_loaded_ch = chapter;
  return np;
}

int reflow_locate(uint32_t offset) {
  if (!s_off || s_np <= 0) return 0;
  for (int i = 0; i < s_np; i++)
    if (offset < s_off[i + 1]) return i;
  return s_np - 1;
}

int reflow_read_page(int chapter, int page, char *buf, int cap, uint32_t *start_off) {
  if (reflow_load_chapter(chapter) <= 0) return 0;
  if (page < 0) page = 0;
  if (page >= s_np) page = s_np - 1;
  uint32_t a = s_off[page], b = s_off[page + 1];
  if (start_off) *start_off = a;
  if (b <= a) { buf[0] = '\0'; return 0; }
  int want = (int)(b - a);
  if (want > cap - 1) want = cap - 1;

  char tp[96];
  book_text_path(s_id, chapter, tp);
  File f = SD.open(tp, "r");
  if (!f) { buf[0] = '\0'; return 0; }
  f.seek(a);
  int got = f.read((uint8_t *)buf, want);
  f.close();
  if (got < 0) got = 0;
  buf[got] = '\0';
  return got;
}
