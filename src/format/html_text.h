// Streaming (X)HTML -> plain text. Fed the raw bytes of one XHTML spine item a
// chunk at a time; emits render-ready UTF-8 to a sink:
//   * tags stripped, attributes dropped
//   * runs of whitespace collapsed to one space
//   * block elements (p, div, li, h1-6, blockquote, table rows, ...) -> a blank
//     line ("\n\n"); <br> -> a single "\n"; never more than two "\n" in a row,
//     never a leading newline
//   * <img>/<svg> -> the literal text "[image]"
//   * <script>/<style>/<head>/<title> content discarded
//   * &entities; resolved (named punctuation table + numeric &#...;)
//
// No DOM, ~1 KB of heap state. Good enough for reflowed reading; it is not a
// conforming HTML parser (e.g. it doesn't honour <pre>, and an unquoted '>'
// inside an attribute would end the tag early).
#pragma once

#include <stdint.h>
#include "format/inflate.h" // inflate_writer == the byte-sink signature

struct HtmlText;

// `sink` returning false (e.g. a size cap was hit) makes htext_feed return
// false; the caller should stop feeding and call htext_end to free.
HtmlText *htext_begin(inflate_writer sink, void *ctx);
bool htext_feed(HtmlText *h, const uint8_t *buf, int len);
bool htext_end(HtmlText *h); // flushes remaining output, frees h
