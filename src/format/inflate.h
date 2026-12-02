// Streaming raw-DEFLATE / zlib inflate, used by the epub ZIP reader and the
// pdf FlateDecode path.
//
// Wraps the ESP32 boot-ROM's `tinfl_decompress` (miniz) - it costs zero flash
// (already in ROM) and is well proven. The ~11 KB decompressor state plus the
// mandatory 32 KB LZ window are malloc'd for the duration of one call and
// freed before returning, matching this project's "no big .bss, spike then
// release" rule (see touch_calibrate.cpp's CalState).
#pragma once

#include <stddef.h>
#include <stdint.h>

// Pull up to `cap` compressed bytes into `buf`; return the count, or 0 at EOF,
// or -1 on a read error.
typedef int (*inflate_reader)(void *ctx, uint8_t *buf, int cap);

// A ready-made `inflate_reader` over an in-RAM buffer. Slurping the compressed
// data first and inflating from RAM avoids interleaving source reads with sink
// writes on the shared SPI bus - much gentler on a marginal SD card.
struct InflateMemSrc {
  const uint8_t *p;
  uint32_t left;
};
int inflate_mem_read(void *ctx, uint8_t *buf, int cap);

// Push `len` decompressed bytes. Return false to abort the inflate (e.g. an
// output size cap was hit) - inflate_stream then returns INF_ABORT.
typedef bool (*inflate_writer)(void *ctx, const uint8_t *buf, int len);

enum InflateResult {
  INF_OK = 0,   // stream ended cleanly
  INF_ABORT,    // writer asked to stop
  INF_ERR_MEM,  // could not allocate the work buffers
  INF_ERR_DATA, // corrupt compressed data
  INF_ERR_IO,   // reader returned -1
  INF_ERR_EOF,  // ran out of input mid-stream
};

// `zlib_header` true  -> expect a 2-byte zlib header + adler32 footer
//                        (PDF /FlateDecode streams).
// `zlib_header` false -> raw DEFLATE with no framing (ZIP entries).
InflateResult inflate_stream(inflate_reader rd, void *rd_ctx,
                             inflate_writer wr, void *wr_ctx, bool zlib_header);
