#ifndef QUIREWISE_PDF_VERTICAL_METRICS_H
#define QUIREWISE_PDF_VERTICAL_METRICS_H

/*
 * T09 vertical-writing metrics for CIDFonts (WMode 1, PDF 32000-1 9.7.4.3).
 *
 * A composite font selected by a vertical CMap (Identity-V, an embedded CMap
 * with /WMode 1, or a predefined -V CMap) positions each glyph on a vertical
 * baseline.  The descendant CIDFont supplies:
 *
 *   /DW2 [v_y w1y]        default vertical metrics, default [880 -1000]
 *   /W2  [c [w1y v1x v1y ...]]      consecutive CIDs, triples
 *        [cfirst clast w1y v1x v1y] range form
 *
 * where in 1/1000 em:
 *   w1y   vertical displacement of the glyph (the pen advances by it; usually
 *         negative, moving down the page);
 *   (v1x, v1y)  position vector from the glyph's horizontal origin (the
 *         origin of the glyph outline) to its vertical origin (the text
 *         position / pen).  When /W2 does not give a vector, v1y defaults to
 *         /DW2[0] and v1x defaults to w0 / 2 (half the glyph's horizontal
 *         width, centering a full-width glyph on the column).
 *
 * The horizontal width w0 (from /W and /DW) is owned by T07's
 * pdf_horizontal_metrics.h; the caller passes it to
 * qw_pdf_vertical_metric_lookup() so the default v1x can be derived.  The
 * horizontal width is not the vertical pen advance; w1y is.
 *
 * The metrics only describe the PDF's own data.  Missing /W2 entries, missing
 * /DW2 and missing /W2 and /DW2 all fall back to the PDF-defined defaults
 * ([880 -1000] and w0/2); the returned source says whether the displacement
 * came from /W2 or the /DW2 default.  A non-composite font reports
 * fallback_defaults so the caller can warn; vertical writing itself is only
 * defined for composite fonts.  The module does not choose glyphs, rotate
 * them or synthesise vertical punctuation forms (T04/T06/T11 own glyph
 * selection and painting).
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf_model.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum QwPdfVerticalMetricSource {
    QW_PDF_VERTICAL_METRIC_NONE = 0,
    QW_PDF_VERTICAL_METRIC_W2_ARRAY = 1,
    QW_PDF_VERTICAL_METRIC_DW2 = 2
} QwPdfVerticalMetricSource;

#ifdef QUIREWISE_PDF_USE_LAYOUT
#include "quirewise/layout/layout.h"
typedef QwLayoutVerticalEntry QwPdfW2Entry;
#else
typedef struct QwPdfW2Entry {
    uint32_t first;
    uint32_t last;
    double w1y; /* vertical displacement, 1/1000 em */
    double v1x; /* position vector x, 1/1000 em */
    double v1y; /* position vector y, 1/1000 em */
} QwPdfW2Entry;
#endif

typedef struct QwPdfVerticalMetrics {
    int is_type0;
    int has_dw2;          /* an explicit, usable /DW2 array was present */
    int fallback_defaults; /* font is not a composite font (or no CIDFont) */
    double dw2_v1y;       /* /DW2[0], default 880 */
    double dw2_w1y;       /* /DW2[1], default -1000 */
    QwPdfW2Entry *w2_entries; /* arena owned */
    size_t w2_count;
} QwPdfVerticalMetrics;

typedef struct QwPdfVerticalGlyphMetric {
    double w1y;             /* vertical displacement, 1/1000 em */
    double v1x;             /* position vector x, 1/1000 em */
    double v1y;             /* position vector y, 1/1000 em */
    int v1x_from_width;     /* 1 when v1x was derived as w0/2 */
    QwPdfVerticalMetricSource source;
} QwPdfVerticalGlyphMetric;

/* Loads vertical metrics for one font dictionary.  Invalid arguments and
 * allocation failure return an error status; missing optional entries are
 * normal and use the PDF defaults.  Everything is allocated in `arena`. */
int qw_pdf_vertical_metrics_load(QwPdfDocument *document, QwPdfObj *font_dict,
                                 QwArena *arena, QwPdfVerticalMetrics *out,
                                 QwError *error);

/* Resolves the vertical metrics for one character code.  `cid` selects the
 * /W2 entry; QW_PDF_LAYOUT_NO_CID falls back to the raw `code` (Identity-V
 * has cid == code).  `width_1000` is the glyph's effective horizontal width
 * w0 from T07's pdf_horizontal_metrics.h; it is used only when v1x defaults
 * to w0/2. */
void qw_pdf_vertical_metric_lookup(const QwPdfVerticalMetrics *metrics,
                                   uint32_t cid, uint32_t code,
                                   double width_1000,
                                   QwPdfVerticalGlyphMetric *out);

const char *qw_pdf_vertical_metric_source_name(
    QwPdfVerticalMetricSource source);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_VERTICAL_METRICS_H */
