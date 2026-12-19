#ifndef QUIREWISE_PDF_MAPPING_TABLES_H
#define QUIREWISE_PDF_MAPPING_TABLES_H

/*
 * Private T04 simple-font encoding tables (not installed).
 *
 * Hand-written tables for the three predefined PDF simple-font base
 * encodings (WinAnsiEncoding, MacRomanEncoding, StandardEncoding), the Adobe
 * Glyph List subset used to resolve /Differences names, and the "uniXXXX" /
 * "uXXXXX" conventions.  Codes not defined by the selected base encoding
 * return "undefined" so callers record an unknown mapping instead of falling
 * back to Latin-1.
 */

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum QwPdfBaseEncoding {
    QW_PDF_BASE_NONE = 0,
    QW_PDF_BASE_WINANSI = 1,
    QW_PDF_BASE_MACROMAN = 2,
    QW_PDF_BASE_STANDARD = 3
} QwPdfBaseEncoding;

/* Maps an explicit /Encoding or /BaseEncoding name to a base encoding. */
QwPdfBaseEncoding qw_pdf_base_encoding_from_name(const char *name);

/*
 * Looks up one code in a base encoding.  Returns 1 when the code is defined
 * and fills *out_unicode and *out_glyph_name (a static NUL-terminated Adobe
 * glyph name, or NULL when the Unicode scalar has no name in the table).
 * Returns 0 when the code is undefined in this encoding.
 */
int qw_pdf_base_lookup(QwPdfBaseEncoding encoding, uint32_t code,
                       uint32_t *out_unicode, const char **out_glyph_name);

/* Name of a base encoding for diagnostics; "none" for unknown. */
const char *qw_pdf_base_encoding_name(QwPdfBaseEncoding encoding);

/*
 * Resolves an Adobe glyph name (AGL subset plus uniXXXX / uXXXXX) to Unicode
 * scalars.  Returns 1 on success and fills out_scalars/out_count (1 scalar
 * for the supported subset), 0 when the name is unknown or malformed.
 */
int qw_pdf_agl_lookup(const char *name, size_t length, uint32_t *out_scalars,
                      uint32_t max_scalars, uint32_t *out_count);

/* Returns the first AGL glyph name for a Unicode scalar, or NULL. */
const char *qw_pdf_agl_name_for_unicode(uint32_t codepoint);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_MAPPING_TABLES_H */
