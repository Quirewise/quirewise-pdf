#ifndef QUIREWISE_PDF_ENCODING_H
#define QUIREWISE_PDF_ENCODING_H

/*
 * Private PDF text-encoding helpers (not installed):
 *
 *  - simple-font encodings: StandardEncoding, WinAnsiEncoding, MacRomanEncoding,
 *    plus an optional /Differences array of glyph names;
 *  - PDFDocEncoding for metadata strings;
 *  - Type0 ToUnicode CMaps (bfchar/bfrange, codespace ranges);
 *  - Adobe glyph name to Unicode for the common Latin/typographic set.
 *
 * All memory is arena allocated. Decoders append UTF-8.
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/base.h"
#include "quirewise/types/status.h"

typedef struct QwPdfEncoding QwPdfEncoding;
typedef struct QwPdfCMap QwPdfCMap;

/*
 * Builds a simple-font encoding from a base encoding name ("WinAnsiEncoding",
 * "MacRomanEncoding", "StandardEncoding"; NULL/unknown means WinAnsi) and an
 * optional differences array: entry i overrides code `first_code + i` with the
 * glyph name (`NULL` or "" leaves the base mapping). Codes are single bytes.
 */
int qw_pdf_encoding_create(QwArena *arena, const char *base_name,
                           int first_code, const char *const *glyph_names,
                           size_t glyph_count, QwPdfEncoding **out);

/* Decodes single-byte string bytes to UTF-8 using the encoding. */
int qw_pdf_encoding_decode(const QwPdfEncoding *encoding, const uint8_t *data,
                           size_t size, QwBuffer *out);

/* Decodes a PDFDocEncoding string (metadata info dictionary). */
int qw_pdf_decode_pdfdoc(const uint8_t *data, size_t size, QwBuffer *out);

/* Decodes an Adobe glyph name (e.g. "eacute", "quotesingle", "uni4E2D"). */
int qw_pdf_glyph_to_utf8(const char *name, size_t length, QwBuffer *out);

/* Parses a ToUnicode CMap stream. */
int qw_pdf_cmap_parse(QwArena *arena, const uint8_t *data, size_t size,
                      QwPdfCMap **out);

/* Default number of bytes per code (from codespacerange; 2 when absent). */
size_t qw_pdf_cmap_code_length(const QwPdfCMap *cmap);

/*
 * Decodes a Type0 string into UTF-8: every code is looked up in bfchar/bfrange;
 * unmapped codes become U+FFFD. Returns QW_STATUS_OK even when nothing mapped.
 */
int qw_pdf_cmap_decode(const QwPdfCMap *cmap, const uint8_t *data, size_t size,
                       QwBuffer *out);

#endif /* QUIREWISE_PDF_ENCODING_H */
