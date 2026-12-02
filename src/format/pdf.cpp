// Best-effort PDF text extraction. See pdf.h for the (small) scope.
//
// Strategy, chosen for robustness over fidelity on a device with no room for a
// real PDF stack:
//   * brute-force scan for "N G obj" to map object number -> file offset
//     (ignores the xref table, which is often what's broken)
//   * page list = every object containing "/Type /Page" in file order
//     (no /Kids tree walk - fine for writer-generated linear PDFs, which is
//      the target; heavily restructured PDFs may come out in the wrong order)
//   * per page: pull /Contents streams, FlateDecode (or raw), run a text-only
//     content-stream tokenizer (Tj TJ ' " with Td/TD/T*/Tm for line breaks)
//   * bytes -> chars as WinAnsi-ish Latin-1; NO ToUnicode CMap
//
// One PDF page -> one chapter file. Pages with no text are skipped.
#include "format/pdf.h"
#include "format/inflate.h"
#include "reader/book_cache.h"

#include <Arduino.h>
#include <SD.h>
#include <math.h>
#include <new>
#include <stdlib.h>
#include <string.h>

namespace {

const int kMaxObj = 6000;    // object numbers we track (direct-indexed)
const int kMaxPages = 2000;
const uint32_t kPageTextCap = 200u * 1024;
const int kMinDocChars = 200; // below this over the whole doc => "scanned"

// WinAnsi overrides in 0x80-0x9F (rest handled as Latin-1).
uint32_t winansi(uint8_t b) {
  switch (b) {
    case 0x80: return 0x20AC; // euro
    case 0x82: return 0x201A;
    case 0x83: return 0x0192;
    case 0x84: return 0x201E;
    case 0x85: return 0x2026; // ellipsis
    case 0x86: return 0x2020;
    case 0x87: return 0x2021;
    case 0x88: return 0x02C6;
    case 0x89: return 0x2030;
    case 0x8A: return 0x0160;
    case 0x8B: return 0x2039;
    case 0x8C: return 0x0152;
    case 0x8E: return 0x017D;
    case 0x91: return 0x2018; // 'left single
    case 0x92: return 0x2019; // 'right single
    case 0x93: return 0x201C; // "left double
    case 0x94: return 0x201D; // "right double
    case 0x95: return 0x2022; // bullet
    case 0x96: return 0x2013; // en dash
    case 0x97: return 0x2014; // em dash
    case 0x98: return 0x02DC;
    case 0x99: return 0x2122; // trademark
    case 0x9A: return 0x0161;
    case 0x9B: return 0x203A;
    case 0x9C: return 0x0153;
    case 0x9E: return 0x017E;
    case 0x9F: return 0x0178;
    case 0xA0: return 0x20; // nbsp -> space
    default: return b;      // Latin-1 for the rest
  }
}

} // namespace

struct PdfJob {
  File f;
  char cache_dir[80];
  uint32_t *obj_ofs; // [kMaxObj], 0 = unknown
  uint32_t *pages;   // [kMaxPages] object numbers (chapter index == page index)
  int npages;
  bool truncated;
  char title[80];
};

// --- file scanning helpers ---------------------------------------

namespace {

// read up to `cap` bytes at `ofs`; returns count
int read_at(File &f, uint32_t ofs, uint8_t *buf, int cap) {
  if (!f.seek(ofs)) return 0;
  return f.read(buf, cap);
}

bool is_delim(uint8_t c) {
  return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' ||
         c == '{' || c == '}' || c == '/' || c == '%';
}
bool is_ws(uint8_t c) {
  return c == 0 || c == 9 || c == 10 || c == 12 || c == 13 || c == 32;
}

// Scan the whole file once: fill obj_ofs[] and collect /Type/Page objects.
void scan_objects(PdfJob *j) {
  const int CH = 4096;
  const int OV = 32; // overlap so "N G obj" / "/Type/Page" isn't split
  uint8_t *buf = (uint8_t *)malloc(CH + OV);
  if (!buf) return;
  uint32_t fsize = j->f.size();
  uint32_t pos = 0;
  int carry = 0;
  int last_obj_num = -1; // most recently opened object (scan is forward)

  while (pos < fsize && j->npages < kMaxPages) {
    int got = read_at(j->f, pos, buf + carry, CH);
    if (got <= 0) break;
    int have = carry + got;

    for (int i = 0; i + 6 <= have; i++) {
      // "obj" preceded by "<int> <int> "
      if (buf[i] == 'o' && buf[i + 1] == 'b' && buf[i + 2] == 'j' &&
          (i + 3 >= have || is_ws(buf[i + 3]) || is_delim(buf[i + 3]))) {
        // walk back over: ws, digits(gen), ws, digits(num)
        int k = i - 1;
        while (k >= 0 && is_ws(buf[k])) k--;
        int ge = k;
        while (k >= 0 && buf[k] >= '0' && buf[k] <= '9') k--;
        if (k == ge) continue;
        while (k >= 0 && is_ws(buf[k])) k--;
        int ne = k;
        int ns = k;
        while (ns >= 0 && buf[ns] >= '0' && buf[ns] <= '9') ns--;
        if (ns == ne) continue;
        long num = atol((const char *)buf + ns + 1);
        if (num > 0 && num < kMaxObj) {
          uint32_t abs_ofs = pos - carry + (ns + 1);
          j->obj_ofs[num] = abs_ofs;
          last_obj_num = (int)num;
        }
      }
      // "/Type" ... "/Page" (not "/Pages")
      if (buf[i] == '/' && i + 5 <= have && buf[i + 1] == 'P' &&
          buf[i + 2] == 'a' && buf[i + 3] == 'g' && buf[i + 4] == 'e' &&
          (i + 5 >= have || (buf[i + 5] != 's'))) {
        // confirm a nearby "/Type" within ~24 bytes before
        int lo = i - 28 < 0 ? 0 : i - 28;
        bool typed = false;
        for (int t = lo; t + 5 <= i; t++)
          if (buf[t] == '/' && buf[t + 1] == 'T' && buf[t + 2] == 'y' &&
              buf[t + 3] == 'p' && buf[t + 4] == 'e') {
            typed = true;
            break;
          }
        if (typed && last_obj_num > 0 && j->npages < kMaxPages) {
          // the object currently being scanned is the most recent "N G obj"
          if (j->npages == 0 || (int)j->pages[j->npages - 1] != last_obj_num)
            j->pages[j->npages++] = last_obj_num;
        }
      }
    }

    carry = have > OV ? OV : have;
    memmove(buf, buf + have - carry, carry);
    pos += got;
    yield();
  }
  free(buf);
}

// Read an integer that may be inline ("/Length 1234") or indirect
// ("/Length 12 0 R"). `p` points just past the "/Length" key.
long resolve_int(PdfJob *j, const char *p) {
  while (*p == ' ' || *p == '\r' || *p == '\n' || *p == '\t') p++;
  char *end = nullptr;
  long n1 = strtol(p, &end, 10);
  if (!end || end == p) return 0;
  const char *r = end;
  while (*r == ' ' || *r == '\r' || *r == '\n' || *r == '\t') r++;
  char *end2 = nullptr;
  long n2 = strtol(r, &end2, 10);
  (void)n2;
  if (end2 && end2 != r) {
    while (*end2 == ' ' || *end2 == '\r' || *end2 == '\n' || *end2 == '\t') end2++;
    if (*end2 == 'R' && n1 > 0 && n1 < kMaxObj && j->obj_ofs[n1]) {
      uint8_t b[64];
      int g = read_at(j->f, j->obj_ofs[n1], b, sizeof(b) - 1);
      b[g > 0 ? g : 0] = 0;
      const char *o = strstr((char *)b, "obj");
      return o ? atol(o + 3) : 0;
    }
  }
  return n1;
}

// --- content-stream text tokenizer ------------------------------

struct TextOut {
  File *out;
  uint32_t left;
  bool capped, err;
  int nl_pending;
  bool sp_pending;
  bool any;
  uint32_t emitted;
};

void to_raw(TextOut *o, const uint8_t *b, int n) {
  if (o->err || o->capped) return;
  if ((uint32_t)n > o->left) { n = (int)o->left; o->capped = true; }
  if (n <= 0) return;
  if ((int)o->out->write(b, n) != n) o->err = true;
  o->left -= (uint32_t)n;
  o->emitted += (uint32_t)n;
}
void to_flush_sep(TextOut *o) {
  if (o->nl_pending && o->any) {
    uint8_t nl[2] = {'\n', '\n'};
    to_raw(o, nl, o->nl_pending > 2 ? 2 : o->nl_pending);
  }
  o->nl_pending = 0;
  if (o->sp_pending && o->any) {
    uint8_t sp = ' ';
    to_raw(o, &sp, 1);
  }
  o->sp_pending = false;
}
void to_cp(TextOut *o, uint32_t cp) {
  if (cp == 0) return;
  if (cp == 32) { o->sp_pending = true; return; }
  if (cp == '\n' || cp == '\r') { if (o->nl_pending < 1) o->nl_pending = 1; return; }
  to_flush_sep(o);
  uint8_t u[3];
  int n;
  if (cp < 0x80) { u[0] = cp; n = 1; }
  else if (cp < 0x800) { u[0] = 0xC0 | (cp >> 6); u[1] = 0x80 | (cp & 0x3F); n = 2; }
  else { u[0] = 0xE0 | (cp >> 12); u[1] = 0x80 | ((cp >> 6) & 0x3F); u[2] = 0x80 | (cp & 0x3F); n = 3; }
  to_raw(o, u, n);
  o->any = true;
}
void to_nl(TextOut *o, int n) { if (n > o->nl_pending) o->nl_pending = n; }

// Tokenizer state
struct Tok {
  TextOut *o;
  int st;            // 0 neutral, 1 string(), 2 hexstring<>, 3 comment
  int paren_depth;
  bool esc;
  int esc_oct, esc_octn;
  char op[8];
  int oplen;
  float nums[8];
  int nn;
  bool neg;
  char numbuf[24];
  int numlen;
  int hexhi;
  float font_size;
  float last_y;
  bool have_y;
};

void tok_num_push(Tok *t) {
  if (t->numlen == 0) return;
  t->numbuf[t->numlen] = 0;
  if (t->nn < 8) t->nums[t->nn++] = atof(t->numbuf);
  t->numlen = 0;
}

void tok_string_begin(Tok *t) {
  // kerning gap from a preceding TJ number
  if (t->nn >= 1 && t->nums[t->nn - 1] <= -150.0f) t->o->sp_pending = true;
  t->nn = 0;
}

void tok_dispatch(Tok *t) {
  t->op[t->oplen] = 0;
  const char *op = t->op;
  TextOut *o = t->o;

  if (!strcmp(op, "Tf")) {
    if (t->nn >= 1) t->font_size = fabsf(t->nums[t->nn - 1]);
  } else if (!strcmp(op, "Td") || !strcmp(op, "TD")) {
    float ty = t->nn >= 2 ? t->nums[t->nn - 1] : 0;
    float tx = t->nn >= 2 ? t->nums[t->nn - 2] : 0;
    float fs = t->font_size > 1 ? t->font_size : 12;
    if (ty <= -0.1f || ty >= 0.1f) to_nl(o, (fabsf(ty) > fs * 1.6f) ? 2 : 1);
    else if (tx > fs * 0.6f) o->sp_pending = true;
  } else if (!strcmp(op, "T*")) {
    to_nl(o, 1);
  } else if (!strcmp(op, "Tm")) {
    if (t->nn >= 6) {
      float y = t->nums[t->nn - 1];
      if (t->have_y && fabsf(y - t->last_y) > 0.1f)
        to_nl(o, fabsf(y - t->last_y) > (t->font_size > 1 ? t->font_size : 12) * 1.6f ? 2 : 1);
      t->last_y = y;
      t->have_y = true;
    }
  } else if (!strcmp(op, "'")) {
    to_nl(o, 1);
  } else if (!strcmp(op, "\"")) {
    to_nl(o, 1);
  } else if (!strcmp(op, "BT")) {
    t->have_y = false;
  }
  // Tj / TJ: text already emitted as the string tokens were parsed.
  t->nn = 0;
}

void tok_feed(Tok *t, const uint8_t *buf, int n) {
  for (int i = 0; i < n; i++) {
    uint8_t c = buf[i];
    if (t->o->err) return;

    if (t->st == 3) { // comment
      if (c == '\n' || c == '\r') t->st = 0;
      continue;
    }
    if (t->st == 1) { // ( ) string
      if (t->esc) {
        if (t->esc_octn > 0 && c >= '0' && c <= '7') {
          t->esc_oct = t->esc_oct * 8 + (c - '0');
          if (++t->esc_octn > 3) {
            to_cp(t->o, winansi((uint8_t)(t->esc_oct & 0xFF)));
            t->esc = false;
            t->esc_octn = 0;
          }
          continue;
        }
        if (t->esc_octn > 0) { // octal ended early
          to_cp(t->o, winansi((uint8_t)(t->esc_oct & 0xFF)));
          t->esc = false;
          t->esc_octn = 0;
          // fall through to handle c normally in string
        } else {
          switch (c) {
            case 'n': to_cp(t->o, '\n'); break;
            case 'r': to_cp(t->o, '\n'); break;
            case 't': t->o->sp_pending = true; break;
            case 'b': break;
            case 'f': break;
            case '(': to_cp(t->o, '('); break;
            case ')': to_cp(t->o, ')'); break;
            case '\\': to_cp(t->o, '\\'); break;
            case '\r': break; // line continuation
            case '\n': break;
            default:
              if (c >= '0' && c <= '7') {
                t->esc_oct = c - '0';
                t->esc_octn = 1;
                continue;
              }
              to_cp(t->o, winansi(c));
          }
          t->esc = false;
          continue;
        }
      }
      if (c == '\\') { t->esc = true; t->esc_oct = 0; t->esc_octn = 0; continue; }
      if (c == '(') { t->paren_depth++; to_cp(t->o, '('); continue; }
      if (c == ')') {
        if (t->paren_depth == 0) { t->st = 0; continue; }
        t->paren_depth--;
        to_cp(t->o, ')');
        continue;
      }
      to_cp(t->o, winansi(c));
      continue;
    }
    if (t->st == 2) { // < hex >
      if (c == '>') {
        if (t->hexhi >= 0) to_cp(t->o, winansi((uint8_t)(t->hexhi << 4)));
        t->hexhi = -1;
        t->st = 0;
        continue;
      }
      int v = -1;
      if (c >= '0' && c <= '9') v = c - '0';
      else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
      else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
      if (v < 0) continue;
      if (t->hexhi < 0) t->hexhi = v;
      else { to_cp(t->o, winansi((uint8_t)((t->hexhi << 4) | v))); t->hexhi = -1; }
      continue;
    }

    // neutral
    if (c == '%') { t->st = 3; continue; }
    if (c == '(') {
      tok_num_push(t);
      tok_string_begin(t);
      t->st = 1;
      t->paren_depth = 0;
      continue;
    }
    if (c == '<') {
      // could be "<<" dict - treat as neutral punctuation
      if (i + 1 < n && buf[i + 1] == '<') { i++; t->nn = 0; continue; }
      tok_num_push(t);
      tok_string_begin(t);
      t->st = 2;
      t->hexhi = -1;
      continue;
    }
    if (c == '>') { if (i + 1 < n && buf[i + 1] == '>') i++; continue; }
    if (c == '[' || c == ']') { if (c == ']') tok_num_push(t); continue; }
    if (c == '/') {
      // name - skip to next delimiter/ws
      tok_num_push(t);
      i++;
      while (i < n && !is_ws(buf[i]) && !is_delim(buf[i])) i++;
      i--;
      continue;
    }
    if ((c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.') {
      if (t->oplen == 0) {
        if (t->numlen < (int)sizeof(t->numbuf) - 1) t->numbuf[t->numlen++] = (char)c;
        continue;
      }
    }
    if (is_ws(c) || is_delim(c)) {
      tok_num_push(t);
      if (t->oplen > 0) { tok_dispatch(t); t->oplen = 0; }
      continue;
    }
    // operator keyword char
    if (t->numlen > 0) tok_num_push(t);
    if (t->oplen < (int)sizeof(t->op) - 1) t->op[t->oplen++] = (char)c;
  }
}

// --- per-page content extraction --------------------------------

// Pull the page object's dict into `dict` (<=capacity), return length.
int load_dict(PdfJob *j, int objnum, char *dict, int cap) {
  if (objnum <= 0 || objnum >= kMaxObj || !j->obj_ofs[objnum]) return 0;
  uint8_t *raw = (uint8_t *)malloc(2048);
  if (!raw) return 0;
  int total = 0;
  uint32_t ofs = j->obj_ofs[objnum];
  for (int pass = 0; pass < 4 && total < cap - 1; pass++) {
    int g = read_at(j->f, ofs + pass * 2048, raw, 2048);
    if (g <= 0) break;
    for (int i = 0; i < g && total < cap - 1; i++) {
      dict[total++] = (char)raw[i];
      if (total >= 6 && !memcmp(dict + total - 6, "stream", 6)) { goto done; }
      if (total >= 6 && !memcmp(dict + total - 6, "endobj", 6)) { goto done; }
    }
  }
done:
  free(raw);
  dict[total] = 0;
  return total;
}

// Decompress content object `objnum` into temp file; then tokenize it.
bool run_content_obj(PdfJob *j, int objnum, TextOut *out, const char *tmp) {
  if (objnum <= 0 || objnum >= kMaxObj || !j->obj_ofs[objnum]) return false;
  char dict[1024];
  int dl = load_dict(j, objnum, dict, sizeof(dict));
  if (dl <= 0) return false;

  bool flate = strstr(dict, "FlateDecode") != nullptr;
  bool other_filter =
      strstr(dict, "LZWDecode") || strstr(dict, "ASCII85") ||
      strstr(dict, "ASCIIHex") || strstr(dict, "DCTDecode") ||
      strstr(dict, "RunLength") || strstr(dict, "CCITT");
  if (other_filter && !flate) return false; // can't handle - skip page

  long length = 0;
  const char *lp = strstr(dict, "/Length");
  if (lp) length = resolve_int(j, lp + 7);

  // locate "stream" then the data start
  uint32_t base = j->obj_ofs[objnum];
  uint8_t hdr[1024];
  int hn = read_at(j->f, base, hdr, sizeof(hdr));
  int sidx = -1;
  for (int i = 0; i + 6 <= hn; i++)
    if (!memcmp(hdr + i, "stream", 6)) { sidx = i + 6; break; }
  if (sidx < 0) return false;
  if (sidx < hn && hdr[sidx] == '\r') sidx++;
  if (sidx < hn && hdr[sidx] == '\n') sidx++;
  uint32_t data_ofs = base + sidx;

  // stream reader bounded by Length (or to a hard cap if Length missing)
  struct SR {
    File *f;
    uint32_t left;
  } sr;
  sr.f = &j->f;
  sr.left = length > 0 ? (uint32_t)length : 1u * 1024 * 1024;
  j->f.seek(data_ofs);

  SD.remove(tmp);
  File tf = SD.open(tmp, "w");
  if (!tf) return false;

  bool ok;
  if (flate) {
    struct WCtx {
      File *tf;
      bool err;
    } wc = {&tf, false};
    auto wr = [](void *c, const uint8_t *b, int n) -> bool {
      WCtx *w = (WCtx *)c;
      if ((int)w->tf->write(b, n) != n) { w->err = true; return false; }
      return true;
    };
    // Slurp a known-length compressed stream into RAM first so the inflate
    // doesn't seek the source file between every block of temp-file writes -
    // much gentler on a marginal SD card (see format/zip.cpp kSlurpMax).
    uint8_t *cbuf = (length > 0 && (uint32_t)length <= 160u * 1024)
                        ? (uint8_t *)malloc((size_t)length)
                        : nullptr;
    if (cbuf) {
      int rn = j->f.read(cbuf, (size_t)length);
      InflateMemSrc mr = {cbuf, rn > 0 ? (uint32_t)rn : 0u};
      ok = inflate_stream(inflate_mem_read, &mr, wr, &wc, /*zlib_header=*/true) ==
               INF_OK &&
           !wc.err;
      free(cbuf);
    } else {
      auto rd = [](void *c, uint8_t *b, int cap) -> int {
        SR *s = (SR *)c;
        if (!s->left) return 0;
        int want = cap;
        if ((uint32_t)want > s->left) want = (int)s->left;
        int n = s->f->read(b, want);
        if (n > 0) s->left -= (uint32_t)n;
        return n;
      };
      ok = inflate_stream(rd, &sr, wr, &wc, /*zlib_header=*/true) == INF_OK &&
           !wc.err;
    }
  } else {
    // raw copy up to Length / endstream
    uint8_t chunk[1024];
    uint32_t left = sr.left;
    ok = true;
    while (left) {
      int want = left < sizeof(chunk) ? (int)left : (int)sizeof(chunk);
      int n = j->f.read(chunk, want);
      if (n <= 0) break;
      // stop at endstream if Length was a guess
      if ((int)tf.write(chunk, n) != n) { ok = false; break; }
      left -= (uint32_t)n;
    }
  }
  tf.close();
  if (!ok) { SD.remove(tmp); return false; }

  // tokenize the temp file
  File rf = SD.open(tmp, "r");
  if (!rf) { SD.remove(tmp); return false; }
  Tok tk;
  memset(&tk, 0, sizeof(tk));
  tk.o = out;
  tk.font_size = 12;
  tk.hexhi = -1;
  uint8_t rb[1024];
  for (;;) {
    int n = rf.read(rb, sizeof(rb));
    if (n <= 0) break;
    tok_feed(&tk, rb, n);
    if (out->err || out->capped) break;
    yield();
  }
  rf.close();
  SD.remove(tmp);
  return true;
}

} // namespace

// ================================================================

// Extract one page object's text into `out_path` (overwritten). *wrote gets the
// byte count. BX_OK even for a no-text page (empty file); BX_ERR_SD on a write
// failure.
static BxStatus page_text(PdfJob *j, int pageobj, const char *out_path,
                          uint32_t *wrote) {
  if (wrote) *wrote = 0;

  SD.remove(out_path);
  File out = SD.open(out_path, "w");
  if (!out) {
    Serial.printf("pdf: SD.open(w) failed: %s\n", out_path);
    return BX_ERR_SD;
  }

  char dict[1024];
  int dl = load_dict(j, pageobj, dict, sizeof(dict));
  if (dl <= 0) { out.close(); return BX_OK; } // no dict -> blank page

  // /Contents: "N G R" or "[ N G R N G R ... ]"
  int cobjs[32];
  int nc = 0;
  const char *cp = strstr(dict, "/Contents");
  if (cp) {
    cp += 9;
    while (*cp == ' ') cp++;
    if (*cp == '[') {
      cp++;
      while (*cp && *cp != ']' && nc < 32) {
        while (*cp == ' ') cp++;
        if (*cp < '0' || *cp > '9') { cp++; continue; }
        long n = strtol(cp, (char **)&cp, 10);
        while (*cp == ' ') cp++;
        strtol(cp, (char **)&cp, 10); // gen
        while (*cp == ' ') cp++;
        if (*cp == 'R') { cobjs[nc++] = (int)n; cp++; }
      }
    } else if (*cp >= '0' && *cp <= '9') {
      long n = strtol(cp, (char **)&cp, 10);
      cobjs[nc++] = (int)n;
    }
  }
  if (nc == 0) { out.close(); return BX_OK; } // no content -> blank page

  TextOut to;
  memset(&to, 0, sizeof(to));
  to.out = &out;
  to.left = kPageTextCap;

  char tmp[96];
  snprintf(tmp, sizeof(tmp), "%s/ctmp", j->cache_dir);
  for (int i = 0; i < nc; i++) {
    run_content_obj(j, cobjs[i], &to, tmp);
    uint8_t sp = ' ';
    to_raw(&to, &sp, 1); // separate concatenated content streams
    if (to.err || to.capped) break;
  }
  to_flush_sep(&to);
  out.flush();
  if (wrote) *wrote = to.emitted;
  out.close();

  if (to.err) { SD.remove(out_path); return BX_ERR_SD; }
  if (to.capped) j->truncated = true;
  return BX_OK;
}

PdfJob *pdf_begin(const char *path, const char *cache_dir, BxStatus *err) {
  PdfJob *j = new (std::nothrow) PdfJob();
  if (!j) { *err = BX_ERR_MEM; return nullptr; }
  strlcpy(j->cache_dir, cache_dir, sizeof(j->cache_dir));

  j->f = SD.open(path, "r");
  if (!j->f) { *err = BX_ERR_OPEN; delete j; return nullptr; }

  uint8_t head[16];
  int hn = j->f.read(head, sizeof(head));
  if (hn < 5 || memcmp(head, "%PDF-", 5) != 0) {
    *err = BX_ERR_FORMAT;
    j->f.close();
    delete j;
    return nullptr;
  }

  // crude /Encrypt check: look in the last 4 KB (where the trailer lives)
  {
    uint32_t fs = j->f.size();
    uint8_t tail[4096];
    int tn = read_at(j->f, fs > sizeof(tail) ? fs - sizeof(tail) : 0, tail,
                     sizeof(tail));
    for (int i = 0; i + 8 <= tn; i++)
      if (!memcmp(tail + i, "/Encrypt", 8)) {
        *err = BX_ENCRYPTED;
        j->f.close();
        delete j;
        return nullptr;
      }
  }

  j->obj_ofs = (uint32_t *)calloc(kMaxObj, sizeof(uint32_t));
  j->pages = (uint32_t *)calloc(kMaxPages, sizeof(uint32_t));
  if (!j->obj_ofs || !j->pages) {
    *err = BX_ERR_MEM;
    free(j->obj_ofs);
    free(j->pages);
    j->f.close();
    delete j;
    return nullptr;
  }

  scan_objects(j);

  // title from /Info (best effort)
  // (skipped for brevity - filename is used by the caller if title stays empty)

  if (j->npages == 0) {
    *err = BX_NO_TEXT;
    pdf_free(j);
    return nullptr;
  }
  Serial.printf("pdf: %d page objects found\n", j->npages);

  // Sample the first few pages. If a text PDF has real text at all, the opening
  // pages carry some; near-nothing across all of them means scanned pages or
  // unsupported (subset/Type3) fonts and the doc is unreadable here. Sampling
  // more than page 0 tolerates a sparse title page.
  {
    char sample[96];
    snprintf(sample, sizeof(sample), "%s/psample", j->cache_dir);
    int probe = j->npages < 3 ? j->npages : 3;
    uint32_t total = 0;
    for (int i = 0; i < probe && total < (uint32_t)kMinDocChars; i++) {
      uint32_t got = 0;
      page_text(j, (int)j->pages[i], sample, &got);
      total += got;
    }
    SD.remove(sample);
    if (total < (uint32_t)kMinDocChars) {
      Serial.printf("pdf: first %d pages only %u chars -> treating as scanned\n",
                    probe, (unsigned)total);
      *err = BX_NO_TEXT;
      pdf_free(j);
      return nullptr;
    }
  }
  return j;
}

int pdf_page_count(PdfJob *j) { return j ? j->npages : 0; }

BxStatus pdf_extract_page(PdfJob *j, int idx, const char *out_path) {
  if (!j || idx < 0 || idx >= j->npages) return BX_ERR_FORMAT;
  uint32_t wrote = 0;
  BxStatus st = page_text(j, (int)j->pages[idx], out_path, &wrote);
  if (st == BX_OK)
    Serial.printf("pdf: page %d -> %u chars\n", idx, (unsigned)wrote);
  return st;
}

void pdf_get_meta(PdfJob *j, BookMeta *meta) {
  meta->chapters = (uint16_t)j->npages;
  meta->truncated = j->truncated ? 1 : 0;
  if (j->title[0]) strlcpy(meta->title, j->title, sizeof(meta->title));
}

bool pdf_reopen(PdfJob *j, const char *path) {
  if (!j) return false;
  if (j->f) j->f.close();
  j->f = SD.open(path, "r");
  if (!j->f) {
    Serial.printf("pdf: reopen SD.open failed: %s\n", path);
    return false;
  }
  return true;
}

void pdf_free(PdfJob *j) {
  if (!j) return;
  if (j->f) j->f.close();
  free(j->obj_ofs);
  free(j->pages);
  delete j;
}
