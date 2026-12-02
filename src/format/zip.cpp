#include "format/zip.h"

#include <Arduino.h>
#include <stdlib.h>
#include <string.h>

namespace {

uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
uint32_t rd32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

const uint32_t SIG_EOCD = 0x06054b50;
const uint32_t SIG_CD = 0x02014b50;
const uint32_t SIG_LOCAL = 0x04034b50;

const int kNameMax = 320; // longest entry path we'll compare

// Read exactly n bytes at absolute offset; false if short.
bool read_at(File *f, uint32_t ofs, void *buf, int n) {
  if (!f->seek(ofs)) return false;
  int got = f->read((uint8_t *)buf, n);
  return got == n;
}

// Walk the central directory; if `want` != nullptr, stop at the first exact
// name match and fill `e`. Returns true on a match (or, when want==nullptr,
// never - that mode is unused).
bool cd_find(Zip *z, const char *want, ZipEntry *e) {
  uint32_t pos = z->cd_ofs;
  uint8_t hdr[46];
  char name[kNameMax + 1];
  size_t want_len = want ? strlen(want) : 0;

  for (uint16_t i = 0; i < z->n_entries; i++) {
    if (!read_at(z->f, pos, hdr, sizeof(hdr))) {
      Serial.printf("zip: CD read failed at entry %u/%u (ofs %u)\n", i,
                    z->n_entries, (unsigned)pos);
      return false;
    }
    if (rd32(hdr) != SIG_CD) {
      Serial.printf("zip: bad CD signature at entry %u (ofs %u): %02x %02x %02x %02x\n",
                    i, (unsigned)pos, hdr[0], hdr[1], hdr[2], hdr[3]);
      return false;
    }

    uint16_t flag = rd16(hdr + 8);
    uint16_t method = rd16(hdr + 10);
    uint32_t comp = rd32(hdr + 20);
    uint32_t uncomp = rd32(hdr + 24);
    uint16_t nlen = rd16(hdr + 28);
    uint16_t elen = rd16(hdr + 30);
    uint16_t clen = rd16(hdr + 32);
    uint32_t lho = rd32(hdr + 42);

    bool match = false;
    if (want && nlen == want_len && nlen <= kNameMax) {
      if (read_at(z->f, pos + 46, name, nlen)) {
        name[nlen] = '\0';
        match = (memcmp(name, want, nlen) == 0);
      }
    }

    if (match) {
      uint8_t lh[30];
      if (!read_at(z->f, lho, lh, sizeof(lh))) return false;
      if (rd32(lh) != SIG_LOCAL) return false;
      uint16_t lnlen = rd16(lh + 26);
      uint16_t lelen = rd16(lh + 28);
      e->data_ofs = lho + 30 + lnlen + lelen;
      e->comp_size = comp;
      e->uncomp_size = uncomp;
      e->method = method;
      e->encrypted = (flag & 0x0001) != 0;
      return true;
    }
    pos += 46u + nlen + elen + clen;
  }
  return false;
}

// --- entry streaming ------------------------------------------------

struct BoundedRd {
  File *f;
  uint32_t left;
};
int bounded_read(void *c, uint8_t *buf, int cap) {
  BoundedRd *b = (BoundedRd *)c;
  if (b->left == 0) return 0;
  int want = cap;
  if ((uint32_t)want > b->left) want = (int)b->left;
  int n = b->f->read(buf, want);
  if (n < 0) return -1;
  b->left -= (uint32_t)n;
  return n;
}

// Compressed entries at or below this get slurped into RAM before inflating
// (via inflate_mem_read - no source seeks while the sink writes, gentle on a
// marginal SD card); larger ones fall back to streaming so a pathological
// single-file EPUB can't blow the heap.
const uint32_t kSlurpMax = 160u * 1024;

} // namespace

bool zip_open(Zip *z, File *f) {
  z->f = f;
  z->cd_ofs = z->cd_size = 0;
  z->n_entries = 0;

  uint32_t fsize = f->size();
  if (fsize < 22) {
    Serial.printf("zip: file too small (%u)\n", (unsigned)fsize);
    return false;
  }

  // Scan the tail for the EOCD signature. Usually it's the last ~22 bytes;
  // scan 4 KB first, then the whole legal max (64 KB comment + record) if a
  // repackaging tool left a comment.
  int found = -1;
  const uint8_t *e = nullptr;
  uint8_t *buf = nullptr;
  for (int pass = 0; pass < 2 && found < 0; pass++) {
    free(buf);
    uint32_t want = pass == 0 ? 4096u : 65600u;
    if (want > fsize) want = fsize;
    buf = (uint8_t *)malloc(want);
    if (!buf) return false;
    if (!f->seek(fsize - want)) { free(buf); return false; }
    int got = f->read(buf, want);
    if (got < 22) { free(buf); return false; }
    for (int i = got - 22; i >= 0; i--)
      if (rd32(buf + i) == SIG_EOCD) { found = i; break; }
    if (pass == 0 && (uint32_t)want == fsize) break; // already scanned it all
  }
  if (found < 0) {
    Serial.println("zip: no end-of-central-directory record found");
    free(buf);
    return false;
  }

  e = buf + found;
  z->n_entries = rd16(e + 10);
  z->cd_size = rd32(e + 12);
  z->cd_ofs = rd32(e + 16);
  free(buf);

  if (z->n_entries == 0xFFFF || z->cd_ofs == 0xFFFFFFFFu) {
    Serial.println("zip: looks like Zip64 - unsupported");
    return false;
  }
  if ((uint64_t)z->cd_ofs + z->cd_size > fsize) {
    Serial.printf("zip: central dir out of range (ofs %u + size %u > %u)\n",
                  (unsigned)z->cd_ofs, (unsigned)z->cd_size, (unsigned)fsize);
    return false;
  }
  return true;
}

bool zip_locate(Zip *z, const char *name, ZipEntry *e) {
  return cd_find(z, name, e);
}

bool zip_has(Zip *z, const char *name) {
  ZipEntry tmp;
  return cd_find(z, name, &tmp);
}

bool zip_extract(Zip *z, const ZipEntry *e, inflate_writer sink, void *ctx) {
  if (e->encrypted) return false;
  if (!z->f->seek(e->data_ofs)) return false;

  if (e->method == 0) { // stored
    uint32_t left = e->comp_size;
    uint8_t chunk[1024];
    unsigned since_yield = 0;
    while (left) {
      int want = left < sizeof(chunk) ? (int)left : (int)sizeof(chunk);
      int n = z->f->read(chunk, want);
      if (n <= 0) return false;
      if (!sink(ctx, chunk, n)) return false;
      left -= (uint32_t)n;
      if ((since_yield += n) >= 16384) { since_yield = 0; yield(); }
    }
    return true;
  }

  if (e->method == 8) { // deflate
    if (e->comp_size > 0 && e->comp_size <= kSlurpMax) {
      uint8_t *cbuf = (uint8_t *)malloc(e->comp_size);
      if (cbuf) {
        bool got = z->f->read(cbuf, e->comp_size) == (int)e->comp_size;
        if (!got) { free(cbuf); return false; }
        InflateMemSrc mr = {cbuf, e->comp_size};
        InflateResult r = inflate_stream(inflate_mem_read, &mr, sink, ctx,
                                         /*zlib_header=*/false);
        free(cbuf);
        return r == INF_OK;
      }
      // malloc failed - fall through to the streaming path
    }
    BoundedRd br = {z->f, e->comp_size};
    return inflate_stream(bounded_read, &br, sink, ctx, /*zlib_header=*/false) ==
           INF_OK;
  }

  return false; // unsupported compression method
}
