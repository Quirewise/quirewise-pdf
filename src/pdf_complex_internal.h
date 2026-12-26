#ifndef QUIREWISE_PDF_COMPLEX_INTERNAL_H
#define QUIREWISE_PDF_COMPLEX_INTERNAL_H

/*
 * Shared internals of the T10 complex-text producer.  Package-private, not
 * installed.  The public-private entry points live in pdf_complex_text.h.
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf_layout.h"
#include "quirewise/pdf/pdf_model.h"
#include "pdf_complex_text.h"

/* Subset of the UAX #9 bidirectional character types used by T10.  All
 * combining marks and format joiners are folded into the cluster they belong
 * to; NSM therefore appears only at scalar level. */
typedef enum QwComplexBidiClass {
    QW_COMPLEX_BIDI_L = 1,
    QW_COMPLEX_BIDI_R = 2,
    QW_COMPLEX_BIDI_EN = 3,
    QW_COMPLEX_BIDI_AN = 4,
    QW_COMPLEX_BIDI_WS = 5,
    QW_COMPLEX_BIDI_ON = 6
} QwComplexBidiClass;

/* ---- pdf_complex_unicode.c (self-authored classification tables) -------- */

int qw_pdf_complex_is_whitespace(uint32_t scalar);
int qw_pdf_complex_is_combining(uint32_t scalar);
int qw_pdf_complex_is_indic(uint32_t scalar);
int qw_pdf_complex_is_prebase_matra(uint32_t scalar);
int qw_pdf_complex_is_indic_base(uint32_t scalar);
int qw_pdf_complex_bidi_class(uint32_t scalar);
int qw_pdf_complex_bidi_bracket(uint32_t scalar, uint32_t *paired_scalar);

/* U+FB00..U+FB06 -> f/fi/ffi/fl/ffl/st; returns 1 when `scalar` is one of
 * the Latin ligature presentation forms. */
int qw_pdf_complex_expand_latin_ligature(uint32_t scalar,
                                         const uint32_t **out_scalars,
                                         uint32_t *out_count);
/* Exact Latin ligature sequences accepted for multi-scalar ToUnicode:
 * ff, fi, fl, ffi, ffl, st. */
int qw_pdf_complex_is_latin_ligature_seq(const uint32_t *scalars,
                                         uint32_t count);
/* Arabic lam-alef ligature sequences (lam + alef / alef-hamza / alef-madda /
 * alef-maqsura). */
int qw_pdf_complex_is_arabic_ligature_seq(const uint32_t *scalars,
                                          uint32_t count);

/* ---- pdf_complex_marked.c (marked content / /ActualText) ---------------- */

typedef struct QwComplexSpan {
    uint32_t scope;    /* K1 scope index */
    uint64_t start;    /* offset of the BDC/BMC operator token in scope content */
    uint64_t end;      /* offset of the matching EMC operator token, or end */
    uint32_t depth;    /* marked-content nesting depth (0 = outermost) */
    uint32_t state;    /* 0 = no /ActualText, 1 = valid, 2 = invalid */
    uint32_t *scalars; /* /ActualText scalars when state == 1 */
    uint32_t scalar_count;
    const char *tag;   /* borrowed from the call arena; MC tag for diagnostics */
} QwComplexSpan;

typedef struct QwComplexSpanList {
    QwComplexSpan *items;
    size_t count;
    size_t capacity;
} QwComplexSpanList;

/* Scans the decoded content of every K1 scope for BDC/BMC/EMC and
 * /ActualText (inline property dictionaries and /Properties named lists).
 * Invalid text strings are reported with QW_PDF_COMPLEX_WARN_ACTUAL_TEXT_INVALID
 * and recorded as state 2.  Returns 1 on success, 0 on OOM/error. */
int qw_pdf_complex_scan_spans(QwArena *arena, QwPdfDocument *document,
                              const QwPdfPage *page,
                              const QwPdfLayoutSnapshot *base,
                              QwReport *report, QwComplexSpanList *out,
                              QwError *error);

/* Decodes a PDF text string (ASCII or UTF-16BE with a BOM) into Unicode
 * scalars.  Returns 1 on success, 0 when the string is not valid text
 * (odd UTF-16 length, unpaired surrogate, NUL, non-ASCII PDFDocEncoding). */
int qw_pdf_complex_decode_text(const uint8_t *bytes, size_t size,
                               QwArena *arena, uint32_t **out_scalars,
                               uint32_t *out_count);

/* ---- pdf_complex_order.c (run segmentation, bidi, Indic reorder) -------- */

typedef struct QwComplexOrderCluster {
    const uint32_t *scalars;
    uint32_t scalar_count;
    QwPdfLayoutPoint origin;
    QwPdfLayoutVector baseline;
    QwPdfLayoutVector advance;
    QwPdfLayoutVector up; /* selection quad corner[3] - corner[0] */
    int is_whitespace;
} QwComplexOrderCluster;

/*
 * Segments the paint-order clusters into line runs and computes the reading
 * order inside each run.  Outputs:
 *   out_logical[i]      cluster index at reading position i
 *   out_direction[c]    QwPdfLayoutDirection of cluster c (LTR or RTL)
 *   out_rtl_flag[c]     1 when cluster c is part of an RTL run/level
 * Warnings: QW_PDF_COMPLEX_WARN_REORDER_UNRESOLVED,
 * QW_PDF_COMPLEX_WARN_MIXED_REORDER.  Returns 1 on success, 0 on OOM.
 */
int qw_pdf_complex_order_runs(QwArena *arena, QwReport *report,
                              const QwComplexOrderCluster *clusters,
                              size_t count, uint32_t *out_logical,
                              QwPdfLayoutDirection *out_direction,
                              uint8_t *out_rtl_flag, QwError *error);

#endif /* QUIREWISE_PDF_COMPLEX_INTERNAL_H */
