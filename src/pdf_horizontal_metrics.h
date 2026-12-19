#ifndef QUIREWISE_PDF_HORIZONTAL_METRICS_H
#define QUIREWISE_PDF_HORIZONTAL_METRICS_H

/*
 * T07 effective horizontal glyph metrics (private module).
 *
 * Resolves the horizontal displacement width w0 of one character code from
 * the document's own font data, in this order:
 *
 *   Simple font
 *     1. /Widths[code - /FirstChar]                  -> WIDTHS_SIMPLE
 *     2. /FontDescriptor /MissingWidth               -> MISSING_WIDTH
 *     3. standard-14 built-in ASCII widths           -> BASE14
 *        (Helvetica, Times-Roman, Courier/Courier-Bold/Oblique/BoldOblique;
 *         the other standard-14 styles, Symbol and ZapfDingbats are owned by
 *         T06 and fall through to the documented estimate below)
 *     4. documented estimate 500/1000 em             -> ESTIMATE
 *   Type 0 (composite) font, keyed by CID
 *     1. /W[c] or /W[cfirst clast w] entry           -> W_ARRAY
 *     2. /DW (default 1000 when absent)              -> DW
 *   Type 3 font
 *     /Widths converted from glyph space to 1/1000 em by /FontMatrix[0]
 *     (default 0.001), then the simple-font order above.
 *
 * Every result reports where the width came from (QwPdfMetricSource) so the
 * layout producer can trace it; an estimate is never reported as a PDF value.
 * The /W array is keyed by CID, not by code: pass the CID from the T04 mapping
 * engine.  When the mapping engine is unavailable (missing/broken font) the
 * caller may pass the raw code as a documented approximation.
 *
 * Font program bytes and descriptor metrics are loaded separately for ink
 * bounds (T07 owns the envelope, T11 owns painting).  T06 will replace the
 * standard-14 ASCII fallback with the complete standard-14 metrics and
 * substitute faces; T09 owns vertical metrics (W2/DW2) and T05/T06 the font
 * source policy.
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf_model.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum QwPdfMetricSource {
    QW_PDF_METRIC_NONE = 0,
    QW_PDF_METRIC_WIDTHS_SIMPLE = 1,
    QW_PDF_METRIC_W_ARRAY = 2,
    QW_PDF_METRIC_DW = 3,
    QW_PDF_METRIC_MISSING_WIDTH = 4,
    QW_PDF_METRIC_BASE14 = 5,
    QW_PDF_METRIC_ESTIMATE = 6
} QwPdfMetricSource;

typedef enum QwPdfBase14Kind {
    QW_PDF_BASE14_NONE = 0,
    QW_PDF_BASE14_HELVETICA = 1,
    QW_PDF_BASE14_TIMES_ROMAN = 2,
    QW_PDF_BASE14_COURIER = 3,
    QW_PDF_BASE14_HELVETICA_OTHER = 4,
    QW_PDF_BASE14_TIMES_OTHER = 5,
    QW_PDF_BASE14_SYMBOL = 6,
    QW_PDF_BASE14_ZAPF = 7
} QwPdfBase14Kind;

typedef enum QwPdfProgramKind {
    QW_PDF_PROGRAM_NONE = 0,
    QW_PDF_PROGRAM_TRUETYPE = 1,
    QW_PDF_PROGRAM_CFF = 2,
    QW_PDF_PROGRAM_TYPE1 = 3
} QwPdfProgramKind;

typedef struct QwPdfWEntry {
    uint32_t first;
    uint32_t last;
    double width;
} QwPdfWEntry;

typedef struct QwPdfHorizontalMetrics {
    int is_type0;
    int is_type3;
    int has_widths;
    long long first_char;
    double *widths;      /* normalized 1/1000 em, arena owned */
    size_t width_count;
    int has_missing_width;
    double missing_width; /* normalized 1/1000 em */
    QwPdfWEntry *w_entries; /* Type 0 /W, arena owned */
    size_t w_count;
    double dw;           /* Type 0 /DW or the 1000 default */
    double type3_matrix[6]; /* /FontMatrix, glyph space -> em */
    double type3_scale;  /* type3_matrix[0], or 0.001 when unusable */
    QwPdfBase14Kind base14;
    int has_program;
    QwPdfProgramKind program_kind;
    const uint8_t *program; /* arena owned, decoded font program bytes */
    size_t program_size;
    const uint8_t *cff;     /* CFF payload inside program (bare or OTTO) */
    size_t cff_size;
    uint32_t units_per_em;
    int has_bbox;
    int bbox_from_base14;   /* 1 when bbox is the built-in standard-14 box */
    double bbox[4];         /* x0, y0, x1, y1 in 1/1000 em */
    int has_ascent;
    double ascent;          /* 1/1000 em */
    int has_descent;
    double descent;         /* 1/1000 em, non-positive */
} QwPdfHorizontalMetrics;

/* Loads effective metrics for one font dictionary.  Missing optional fields
 * are normal and do not fail; only invalid arguments or allocation failure
 * return an error status.  Everything is allocated in `arena`. */
int qw_pdf_horizontal_metrics_load(QwPdfDocument *document, QwPdfObj *font_dict,
                                   QwArena *arena,
                                   QwPdfHorizontalMetrics *out,
                                   QwError *error);

/* Effective horizontal width w0 in 1/1000 em.  For Type 0 fonts `cid` selects
 * the /W entry; pass QW_PDF_LAYOUT_NO_CID when unknown.  `out_source` and
 * `out_estimate` are optional. */
double qw_pdf_horizontal_width(const QwPdfHorizontalMetrics *metrics,
                               uint32_t code, uint32_t cid,
                               QwPdfMetricSource *out_source,
                               int *out_estimate);

const char *qw_pdf_metric_source_name(QwPdfMetricSource source);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_HORIZONTAL_METRICS_H */
