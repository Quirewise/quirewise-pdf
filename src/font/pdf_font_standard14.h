#ifndef QUIREWISE_PDF_FONT_STANDARD14_H
#define QUIREWISE_PDF_FONT_STANDARD14_H

/*
 * T06 standard-14 font metadata (internal to quirewise-pdf, not installed).
 *
 * Identifies the 14 standard PDF fonts from a /BaseFont name (subset prefix
 * tolerated) or a built-in encoding name, exposes their style/description
 * (family, weight, italic, monospace, serif, symbolic), the built-in AFM
 * advance widths (1/1000 em) and the Symbol/ZapfDingbats built-in encodings
 * (code -> Unicode scalar + glyph name).  Standard-14 encodings are never
 * treated as Latin text: a Symbol code such as 0x61 maps to U+03B1 (alpha),
 * not to the ASCII letter "a".
 *
 * AFM widths cover ASCII 32..126 for the 12 text faces and codes 32..255 for
 * Symbol/ZapfDingbats.  A zero return means the code has no built-in metric
 * (the caller then falls back to the PDF /Widths or the replacement face; the
 * original PDF width/position always wins over any substitute metric).
 * Latin-1/other extended metrics are deliberately left to the PDF's own
 * /Widths until an extension round registers them.
 */
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum QwPdfStd14Font {
    QW_PDF_STD14_NONE = 0,
    QW_PDF_STD14_HELVETICA,
    QW_PDF_STD14_HELVETICA_BOLD,
    QW_PDF_STD14_HELVETICA_OBLIQUE,
    QW_PDF_STD14_HELVETICA_BOLD_OBLIQUE,
    QW_PDF_STD14_TIMES_ROMAN,
    QW_PDF_STD14_TIMES_BOLD,
    QW_PDF_STD14_TIMES_ITALIC,
    QW_PDF_STD14_TIMES_BOLD_ITALIC,
    QW_PDF_STD14_COURIER,
    QW_PDF_STD14_COURIER_BOLD,
    QW_PDF_STD14_COURIER_OBLIQUE,
    QW_PDF_STD14_COURIER_BOLD_OBLIQUE,
    QW_PDF_STD14_SYMBOL,
    QW_PDF_STD14_ZAPF_DINGBATS
} QwPdfStd14Font;

#define QW_PDF_STD14_COUNT 15
#define QW_PDF_STD14_ASCII_FIRST 32u
#define QW_PDF_STD14_ASCII_LAST 126u
#define QW_PDF_STD14_SYMBOL_FIRST 32u
#define QW_PDF_STD14_SYMBOL_LAST 255u

/* Identifies a standard-14 font from /BaseFont (subset prefix and separators
 * tolerated; "times" is accepted as Times-Roman) or a built-in encoding name
 * (/Encoding /Symbol or /ZapfDingbats).  Returns QW_PDF_STD14_NONE when the
 * name is not one of the 14 standard faces. */
QwPdfStd14Font qw_pdf_standard14_identify(const char *base_font,
                                          const char *encoding_name);

const char *qw_pdf_standard14_canonical_name(QwPdfStd14Font font);
const char *qw_pdf_standard14_family(QwPdfStd14Font font);
int qw_pdf_standard14_is_symbolic(QwPdfStd14Font font);
int qw_pdf_standard14_is_text(QwPdfStd14Font font);
int qw_pdf_standard14_weight(QwPdfStd14Font font);
int qw_pdf_standard14_italic(QwPdfStd14Font font);
int qw_pdf_standard14_monospace(QwPdfStd14Font font);
int qw_pdf_standard14_serif(QwPdfStd14Font font);
/* Built-in asset id preferred for replacement ("noto-sans") or NULL. */
const char *qw_pdf_standard14_replacement_builtin(QwPdfStd14Font font);
/* Preferred host family for style matching, index 0..2, NULL when exhausted. */
const char *qw_pdf_standard14_host_family(QwPdfStd14Font font, size_t index);

/* Built-in AFM advance width in 1/1000 em; 0 when no built-in metric exists. */
uint16_t qw_pdf_standard14_afm_width(QwPdfStd14Font font, uint32_t code);

/* Symbol/ZapfDingbats built-in encoding: 1 when `code` (32..255) has a
 * standard mapping; *out_unicode receives the scalar. */
int qw_pdf_standard14_symbol_unicode(QwPdfStd14Font font, uint32_t code,
                                     uint32_t *out_unicode);
/* Standard glyph name for a Symbol/ZapfDingbats code ("alpha", "a19", ...). */
const char *qw_pdf_standard14_symbol_name(QwPdfStd14Font font, uint32_t code);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_FONT_STANDARD14_H */
