// Minimal read-only ZIP reader over an open SD File. Just enough for EPUB:
// find the end-of-central-directory record, walk the central directory to
// locate an entry by exact name, then stream that entry's decompressed bytes
// (stored or DEFLATE) to a sink.
//
// No Zip64, no encryption, no streaming data descriptors relied on (sizes are
// taken from the central directory, which always has them).
#pragma once

#include <SD.h>
#include <stdint.h>
#include "format/inflate.h" // inflate_writer == the byte-sink signature

struct Zip {
  File *f;
  uint32_t cd_ofs;
  uint32_t cd_size;
  uint16_t n_entries;
};

struct ZipEntry {
  uint32_t data_ofs;   // absolute offset of the compressed data in the file
  uint32_t comp_size;
  uint32_t uncomp_size;
  uint16_t method;     // 0 = stored, 8 = deflate
  bool encrypted;
};

// Reads + validates the EOCD. `f` must stay open and owned by the caller for
// the lifetime of every other zip_* call. false = not a usable ZIP.
bool zip_open(Zip *z, File *f);

// Exact, case-sensitive path match ("OEBPS/ch01.xhtml"). false = not present.
bool zip_locate(Zip *z, const char *name, ZipEntry *e);
bool zip_has(Zip *z, const char *name);

// Stream the entry's *decompressed* content to `sink`. Returns false on a
// corrupt stream, an unsupported method, an I/O error, or a sink abort.
bool zip_extract(Zip *z, const ZipEntry *e, inflate_writer sink, void *ctx);
