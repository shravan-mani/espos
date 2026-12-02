#include "format/html_text.h"

#include <Arduino.h>
#include <stdlib.h>
#include <string.h>

namespace {

enum Mode {
  M_TEXT,    // between tags
  M_TAGNAME, // just saw '<', reading the element name
  M_TAGREST, // in a tag past the name, skipping attributes to '>'
  M_DECL,    // <! ... > (comment or doctype)
  M_PROCINS,      // <? ... ?>
  M_ENTITY,  // in &...;
};

struct Ent {
  const char *name;
  uint32_t cp; // 0 => emit nothing
};

// Punctuation EPUBs lean on constantly, plus the XML five, plus a handful of
// common accented letters. Everything else numeric via &#...;. Unknown named
// entities are passed through literally.
const Ent kEnt[] = {
    {"amp", 38},     {"lt", 60},      {"gt", 62},     {"quot", 34},
    {"apos", 39},    {"nbsp", 32},    {"#160", 32},   {"shy", 0},
    {"mdash", 0x2014}, {"ndash", 0x2013}, {"hellip", 0x2026},
    {"lsquo", 0x2018}, {"rsquo", 0x2019}, {"ldquo", 0x201C}, {"rdquo", 0x201D},
    {"sbquo", 0x201A}, {"bdquo", 0x201E}, {"prime", 0x2032}, {"Prime", 0x2033},
    {"lsaquo", 0x2039}, {"rsaquo", 0x203A}, {"laquo", 0xAB}, {"raquo", 0xBB},
    {"copy", 0xA9},  {"reg", 0xAE},   {"trade", 0x2122}, {"deg", 0xB0},
    {"middot", 0xB7}, {"bull", 0x2022}, {"dagger", 0x2020}, {"Dagger", 0x2021},
    {"sect", 0xA7},  {"para", 0xB6},  {"euro", 0x20AC}, {"pound", 0xA3},
    {"cent", 0xA2},  {"yen", 0xA5},   {"times", 0xD7}, {"divide", 0xF7},
    {"frac12", 0xBD}, {"frac14", 0xBC}, {"frac34", 0xBE}, {"plusmn", 0xB1},
    {"iexcl", 0xA1}, {"iquest", 0xBF}, {"ensp", 32}, {"emsp", 32},
    {"thinsp", 32},  {"hairsp", 32},  {"nbsp;", 32},
    {"eacute", 0xE9}, {"egrave", 0xE8}, {"ecirc", 0xEA}, {"euml", 0xEB},
    {"agrave", 0xE0}, {"aacute", 0xE1}, {"acirc", 0xE2}, {"auml", 0xE4},
    {"aring", 0xE5}, {"ccedil", 0xE7}, {"iacute", 0xED}, {"icirc", 0xEE},
    {"ntilde", 0xF1}, {"oacute", 0xF3}, {"ocirc", 0xF4}, {"ouml", 0xF6},
    {"oslash", 0xF8}, {"uacute", 0xFA}, {"ucirc", 0xFB}, {"uuml", 0xFC},
    {"szlig", 0xDF}, {"AElig", 0xC6}, {"aelig", 0xE6}, {"OElig", 0x152},
    {"oelig", 0x153},
};

bool name_in(const char *n, const char *const *set, int cnt) {
  for (int i = 0; i < cnt; i++)
    if (strcmp(n, set[i]) == 0) return true;
  return false;
}

const char *const kBlock[] = {
    "p",     "div",   "li",       "blockquote", "tr",      "td",
    "th",    "dd",    "dt",       "dl",         "ul",      "ol",
    "table", "thead", "tbody",    "tfoot",      "section", "article",
    "aside", "nav",   "header",   "footer",     "figure",  "figcaption",
    "main",  "hr",    "caption",  "address",    "pre",     "hgroup",
    "details", "summary", "form",
};
const char *const kHeading[] = {"h1", "h2", "h3", "h4", "h5", "h6"};
const char *const kSkip[] = {"script", "style", "head", "title"};

} // namespace

struct HtmlText {
  inflate_writer sink;
  void *ctx;
  bool failed;

  Mode mode;
  char tag[24];
  int taglen;
  bool tag_close;
  char decl[4];
  int decllen;
  char ent[16];
  int entlen;

  char skip[16]; // element whose text we're dropping
  int skip_depth;

  int nl_pending;   // 0..2 newlines owed before the next glyph
  bool sp_pending;  // a collapsed space owed before the next glyph
  bool any;         // emitted at least one glyph (suppresses leading newlines)

  uint8_t out[192];
  int outlen;
};

// --- output ---------------------------------------------------------

static void raw_flush(HtmlText *h) {
  if (h->outlen && !h->failed) {
    if (!h->sink(h->ctx, h->out, h->outlen)) h->failed = true;
  }
  h->outlen = 0;
}
static void raw_byte(HtmlText *h, uint8_t b) {
  h->out[h->outlen++] = b;
  if (h->outlen == (int)sizeof(h->out)) raw_flush(h);
}

// Emit the queued paragraph/space separators, then some visible bytes.
static void put_glyphs(HtmlText *h, const uint8_t *b, int n) {
  if (n <= 0) return;
  if (h->nl_pending) {
    if (h->any) {
      int k = h->nl_pending > 2 ? 2 : h->nl_pending;
      while (k--) raw_byte(h, '\n');
    }
    h->nl_pending = 0;
    h->sp_pending = false;
  }
  if (h->sp_pending) {
    if (h->any) raw_byte(h, ' ');
    h->sp_pending = false;
  }
  for (int i = 0; i < n; i++) raw_byte(h, b[i]);
  h->any = true;
}

static void put_cp(HtmlText *h, uint32_t cp) {
  if (cp == 0 || cp == 0xAD || cp == 0xFEFF) return; // shy / BOM / nothing
  if (cp == 32) { h->sp_pending = true; return; }
  uint8_t u[4];
  int n;
  if (cp < 0x80) { u[0] = cp; n = 1; }
  else if (cp < 0x800) {
    u[0] = 0xC0 | (cp >> 6);
    u[1] = 0x80 | (cp & 0x3F);
    n = 2;
  } else if (cp < 0x10000) {
    u[0] = 0xE0 | (cp >> 12);
    u[1] = 0x80 | ((cp >> 6) & 0x3F);
    u[2] = 0x80 | (cp & 0x3F);
    n = 3;
  } else {
    u[0] = 0xF0 | (cp >> 18);
    u[1] = 0x80 | ((cp >> 12) & 0x3F);
    u[2] = 0x80 | ((cp >> 6) & 0x3F);
    u[3] = 0x80 | (cp & 0x3F);
    n = 4;
  }
  put_glyphs(h, u, n);
}

static void want_break(HtmlText *h, int n) {
  if (n > h->nl_pending) h->nl_pending = n;
}

// --- entity ---------------------------------------------------------

static void resolve_entity(HtmlText *h) {
  h->ent[h->entlen] = '\0';
  const char *s = h->ent;

  if (s[0] == '#') {
    uint32_t cp = 0;
    if (s[1] == 'x' || s[1] == 'X') {
      for (const char *p = s + 2; *p; p++) {
        cp <<= 4;
        if (*p >= '0' && *p <= '9') cp |= *p - '0';
        else if (*p >= 'a' && *p <= 'f') cp |= *p - 'a' + 10;
        else if (*p >= 'A' && *p <= 'F') cp |= *p - 'A' + 10;
        else { cp = 0; break; }
      }
    } else {
      for (const char *p = s + 1; *p; p++) {
        if (*p < '0' || *p > '9') { cp = 0; break; }
        cp = cp * 10 + (*p - '0');
      }
    }
    if (cp && cp <= 0x10FFFF) { put_cp(h, cp); return; }
  } else {
    for (const Ent &e : kEnt) {
      if (strcmp(s, e.name) == 0) {
        put_cp(h, e.cp); // put_cp: 0 => nothing, 32 => space, else glyph
        return;
      }
    }
  }

  // Unknown: pass through literally so nothing is silently lost.
  put_glyphs(h, (const uint8_t *)"&", 1);
  put_glyphs(h, (const uint8_t *)h->ent, h->entlen);
  put_glyphs(h, (const uint8_t *)";", 1);
}

// --- tag ------------------------------------------------------------

static void handle_tag(HtmlText *h) {
  h->tag[h->taglen] = '\0';
  for (int i = 0; i < h->taglen; i++) {
    char c = h->tag[i];
    if (c >= 'A' && c <= 'Z') h->tag[i] = c - 'A' + 'a';
  }
  const char *n = h->tag;
  if (!n[0]) return;

  if (h->skip_depth > 0) {
    if (strcmp(n, h->skip) == 0) {
      if (h->tag_close) { if (--h->skip_depth < 0) h->skip_depth = 0; }
      else h->skip_depth++;
    }
    return;
  }

  if (!h->tag_close && name_in(n, kSkip, 4)) {
    strncpy(h->skip, n, sizeof(h->skip) - 1);
    h->skip[sizeof(h->skip) - 1] = '\0';
    h->skip_depth = 1;
    return;
  }

  if (strcmp(n, "img") == 0 || strcmp(n, "image") == 0) {
    if (!h->tag_close) {
      put_glyphs(h, (const uint8_t *)"[image]", 7);
      h->sp_pending = true;
    }
    return;
  }
  if (strcmp(n, "svg") == 0) {
    if (!h->tag_close) {
      put_glyphs(h, (const uint8_t *)"[image]", 7);
      h->sp_pending = true;
      strcpy(h->skip, "svg");
      h->skip_depth = 1;
    }
    return;
  }
  if (strcmp(n, "br") == 0) { want_break(h, 1); return; }
  if (name_in(n, kHeading, 6)) { want_break(h, 2); return; }
  if (name_in(n, kBlock, (int)(sizeof(kBlock) / sizeof(kBlock[0])))) {
    want_break(h, 2);
    return;
  }
  // inline element (span, a, em, strong, b, i, ...) -> no effect
}

// --- feed ---------------------------------------------------------

static void feed_byte(HtmlText *h, uint8_t c) {
  switch (h->mode) {
    case M_TEXT:
      if (c == '<') {
        h->mode = M_TAGNAME;
        h->taglen = 0;
        h->tag_close = false;
        h->decllen = 0;
      } else if (c == '&' && h->skip_depth == 0) {
        h->mode = M_ENTITY;
        h->entlen = 0;
      } else if (h->skip_depth == 0) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f') {
          h->sp_pending = true;
        } else {
          uint8_t b = c;
          put_glyphs(h, &b, 1);
        }
      }
      break;

    case M_TAGNAME:
      if (h->taglen == 0 && c == '/') { h->tag_close = true; break; }
      if (h->taglen == 0 && c == '!') {
        h->mode = M_DECL;
        h->decllen = 0;
        h->entlen = 0; // doubles as the trailing-dash counter for "-->"
        break;
      }
      if (h->taglen == 0 && c == '?') { h->mode = M_PROCINS; break; }
      if (c == '>' || c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
          c == '/' || c == '\f') {
        handle_tag(h);
        h->mode = (c == '>') ? M_TEXT : M_TAGREST;
      } else if (h->taglen < (int)sizeof(h->tag) - 1) {
        h->tag[h->taglen++] = c;
      }
      break;

    case M_TAGREST:
      if (c == '>') {
        // a name we care about that also self-closes was already handled
        h->mode = M_TEXT;
      }
      break;

    case M_DECL:
      if (h->decllen < 2) h->decl[h->decllen++] = (char)c;
      if (h->decllen >= 2 && h->decl[0] == '-' && h->decl[1] == '-') {
        // comment "<!-- ... -->": end when we've seen ">=2 dashes" then '>'
        if (c == '-') { if (h->entlen < 2) h->entlen++; }
        else if (c == '>' && h->entlen >= 2) { h->mode = M_TEXT; h->entlen = 0; }
        else h->entlen = 0;
      } else if (c == '>') {
        h->mode = M_TEXT; // <!DOCTYPE ...>, <![CDATA[...]]> etc.
      }
      break;

    case M_PROCINS:
      if (c == '>') h->mode = M_TEXT;
      break;

    case M_ENTITY:
      if (c == ';') {
        resolve_entity(h);
        h->mode = M_TEXT;
      } else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '#') {
        if (h->entlen < (int)sizeof(h->ent) - 1) h->ent[h->entlen++] = c;
        else {
          // too long to be an entity - flush literally and restart
          put_glyphs(h, (const uint8_t *)"&", 1);
          put_glyphs(h, (const uint8_t *)h->ent, h->entlen);
          h->mode = M_TEXT;
          feed_byte(h, c);
        }
      } else {
        put_glyphs(h, (const uint8_t *)"&", 1);
        put_glyphs(h, (const uint8_t *)h->ent, h->entlen);
        h->mode = M_TEXT;
        feed_byte(h, c); // reprocess (could be '<', '&', whitespace, glyph)
      }
      break;
  }
}

// --- public -----------------------------------------------------

HtmlText *htext_begin(inflate_writer sink, void *ctx) {
  HtmlText *h = (HtmlText *)calloc(1, sizeof(HtmlText));
  if (!h) return nullptr;
  h->sink = sink;
  h->ctx = ctx;
  h->mode = M_TEXT;
  return h;
}

bool htext_feed(HtmlText *h, const uint8_t *buf, int len) {
  if (!h || h->failed) return false;
  for (int i = 0; i < len; i++) {
    feed_byte(h, buf[i]);
    if (h->failed) return false;
  }
  return true;
}

bool htext_end(HtmlText *h) {
  if (!h) return false;
  bool ok = !h->failed;
  raw_flush(h);
  ok = ok && !h->failed;
  free(h);
  return ok;
}
