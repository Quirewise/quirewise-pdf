#ifndef QUIREWISE_PDF_STRING_SOURCE_H
#define QUIREWISE_PDF_STRING_SOURCE_H

/*
 * Private T04 PDF string-token decoder (not installed).
 *
 * Decodes one complete literal `(...)` or hex `<...>` string token into code
 * bytes while keeping, for every decoded byte, the raw interval in the token
 * that produced it.  The mapping engine combines these raw intervals into the
 * K1 source record's `offset`/`span`:
 *   - plain literal byte: one raw byte (span 1);
 *   - octal/escape sequence: the whole escape (e.g. `\102` spans 4 bytes);
 *   - line continuation (`\` + EOL): produces no byte;
 *   - hex pair: the two hex digits; an odd final digit is padded with 0 and
 *     spans the single trailing digit (whitespace inside `<...>` is ignored).
 * Delimiters are not part of any byte's interval.  Offsets are relative to
 * the token's first byte (the opening delimiter); the caller adds the content
 * stream offset of the token.
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/base.h"
#include "quirewise/types/status.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct QwPdfStringSource {
    uint8_t *bytes;        /* decoded string bytes (code bytes before CMap) */
    uint32_t *raw_offsets; /* per decoded byte: raw offset from token start */
    uint16_t *raw_spans;   /* per decoded byte: raw bytes covering it (>= 1) */
    size_t count;
} QwPdfStringSource;

/*
 * Decodes raw[0..raw_size) which must start with '(' or '<'.  On failure
 * *out is zeroed, no partial output is returned, and `error` carries
 * QW_PDF_MAPPING_ERROR_TRUNCATED (unterminated token) or
 * QW_PDF_MAPPING_ERROR_STRING (not a string token).
 */
int qw_pdf_source_string_decode(QwArena *arena, const uint8_t *raw,
                                size_t raw_size, QwPdfStringSource *out,
                                QwError *error);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_STRING_SOURCE_H */
