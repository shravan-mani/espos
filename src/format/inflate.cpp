#include "format/inflate.h"

#include <Arduino.h>
#include <stdlib.h>
#include <string.h>

int inflate_mem_read(void *ctx, uint8_t *buf, int cap) {
  InflateMemSrc *m = (InflateMemSrc *)ctx;
  int n = m->left < (uint32_t)cap ? (int)m->left : cap;
  if (n > 0) {
    memcpy(buf, m->p, n);
    m->p += n;
    m->left -= (uint32_t)n;
  }
  return n;
}

// Vendored miniz tinfl (lib/miniz/, MIT). We used the ESP32 boot-ROM copy first,
// but its reliability on the classic ESP32 for the streaming (HAS_MORE_INPUT)
// path is dubious, so this is the known-good implementation compiled in - a few
// KB of flash, which we have.
#include "miniz_tinfl.h"

InflateResult inflate_stream(inflate_reader rd, void *rd_ctx,
                             inflate_writer wr, void *wr_ctx, bool zlib_header) {
  tinfl_decompressor *decomp =
      (tinfl_decompressor *)malloc(sizeof(tinfl_decompressor));
  uint8_t *dict = (uint8_t *)malloc(TINFL_LZ_DICT_SIZE); // 32 KB, power of two
  const int kInCap = 2048;
  uint8_t *in = (uint8_t *)malloc(kInCap);
  if (!decomp || !dict || !in) {
    free(decomp);
    free(dict);
    free(in);
    return INF_ERR_MEM;
  }
  tinfl_init(decomp);

  size_t in_have = 0, in_pos = 0;
  size_t dict_ofs = 0;
  bool in_eof = false;
  unsigned since_yield = 0;
  size_t total_out = 0;
  InflateResult ret = INF_ERR_DATA;

  for (;;) {
    if (in_pos == in_have && !in_eof) {
      int n = rd(rd_ctx, in, kInCap);
      if (n < 0) { ret = INF_ERR_IO; break; }
      if (n == 0) in_eof = true;
      in_have = (size_t)(n < 0 ? 0 : n);
      in_pos = 0;
    }

    size_t in_bytes = in_have - in_pos;
    size_t out_bytes = TINFL_LZ_DICT_SIZE - dict_ofs; // never wrap within a call
    mz_uint32 flags = 0;
    if (zlib_header) flags |= TINFL_FLAG_PARSE_ZLIB_HEADER;
    if (!in_eof) flags |= TINFL_FLAG_HAS_MORE_INPUT;

    tinfl_status st =
        tinfl_decompress(decomp, in + in_pos, &in_bytes, dict, dict + dict_ofs,
                         &out_bytes, flags);
    in_pos += in_bytes;

    if (out_bytes) {
      if (!wr(wr_ctx, dict + dict_ofs, (int)out_bytes)) { ret = INF_ABORT; break; }
      dict_ofs = (dict_ofs + out_bytes) & (TINFL_LZ_DICT_SIZE - 1);
      total_out += out_bytes;
      if ((since_yield += out_bytes) >= 16384) { since_yield = 0; yield(); }
    }

    if (st == TINFL_STATUS_DONE) { ret = INF_OK; break; }
    if (st < TINFL_STATUS_DONE) { // BAD_PARAM / ADLER32 / FAILED / CANNOT_PROGRESS
      Serial.printf("inflate: tinfl status %d after %u bytes out\n", (int)st,
                    (unsigned)total_out);
      ret = INF_ERR_DATA;
      break;
    }
    if (st == TINFL_STATUS_NEEDS_MORE_INPUT && in_eof) {
      Serial.printf("inflate: truncated stream (%u bytes out)\n",
                    (unsigned)total_out);
      ret = INF_ERR_EOF;
      break;
    }
    // NEEDS_MORE_INPUT (more available) or HAS_MORE_OUTPUT -> keep going
  }

  free(decomp);
  free(dict);
  free(in);
  return ret;
}
