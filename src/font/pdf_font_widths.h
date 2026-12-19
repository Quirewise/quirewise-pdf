#ifndef QUIREWISE_PDF_FONT_WIDTHS_H
#define QUIREWISE_PDF_FONT_WIDTHS_H

/*
 * T06 advance-width precedence (internal to quirewise-pdf, not installed).
 *
 * The original PDF advance always wins: an explicit /Widths entry is used
 * as-is; for a non-embedded standard-14 text font without /Widths the
 * built-in AFM width is used; only when neither exists does the selected
 * replacement face advance become an estimate.  A replacement face metric is
 * never allowed to rewrite the original PDF width or position (T07 consumes
 * `original_advance` for pen movement; `replacement_advance` is informational
 * for painting/diagnostics only).
 *
 * Type0 /W and /DW arrays, Type3 font matrices and Tc/Tw/Tz/Ts/TJ belong to
 * T07; this module covers explicit simple-font /Widths plus the standard-14
 * AFM tables and the final precedence rule.
 */
#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/base.h"
#include "quirewise/pdf/pdf_model.h"
#include "pdf_font_standard14.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum QwPdfFontWidthSource {
    QW_PDF_WIDTH_SOURCE_NONE = 0,
    QW_PDF_WIDTH_SOURCE_PDF = 1,           /* explicit /Widths entry */
    QW_PDF_WIDTH_SOURCE_STANDARD14_AFM = 2,/* built-in standard-14 AFM */
    QW_PDF_WIDTH_SOURCE_REPLACEMENT = 3,   /* selected face (estimate) */
    QW_PDF_WIDTH_SOURCE_DEFAULT = 4        /* last-resort 500 estimate */
} QwPdfFontWidthSource;

typedef struct QwPdfFontWidthInput {
    size_t struct_size;
    QwPdfStd14Font standard14;   /* QW_PDF_STD14_NONE when not a standard-14 font */
    int has_pdf_width;           /* 1 when pdf_width came from the PDF itself */
    double pdf_width;            /* 1/1000 em */
    uint32_t code;               /* raw PDF code (Symbol/ZapfDingbats lookup) */
    int replacement_known;       /* 1 when replacement_advance is valid */
    double replacement_advance;  /* 1/1000 em from the selected face */
    int embedded;                /* 1 when the document font program is used */
} QwPdfFontWidthInput;

typedef struct QwPdfFontWidth {
    size_t struct_size;
    double original_advance;    /* advance used for PDF positioning, 1/1000 em */
    double replacement_advance; /* selected face advance, 0 when unknown */
    QwPdfFontWidthSource source;
    int width_is_estimate;      /* 1 when original_advance is an estimate */
} QwPdfFontWidth;

void qw_pdf_font_width_input_init(QwPdfFontWidthInput *input);

/*
 * Applies the precedence: PDF /Widths -> standard-14 AFM (only for a
 * non-embedded standard-14 font) -> replacement face advance -> 500 default.
 * Returns 1 on success (always unless arguments are NULL), 0 on invalid input.
 */
int qw_pdf_font_width_resolve(const QwPdfFontWidthInput *input,
                              QwPdfFontWidth *out);

/*
 * Reads an explicit /Widths entry for a simple font dictionary.  Handles
 * /FirstChar (default 0), /LastChar and the /Widths array; Type0 fonts are
 * skipped (return 0) because their /W and /DW arrays belong to T07.
 * Returns 1 when the font dictionary provides a width for `code`.
 */
int qw_pdf_font_width_from_dict(QwPdfDocument *document, QwPdfObj *font_dict,
                                uint32_t code, double *out_width);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_FONT_WIDTHS_H */
