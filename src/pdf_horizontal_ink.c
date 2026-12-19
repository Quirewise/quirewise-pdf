/*
 * T07 glyph ink envelope for K1 (pdf_horizontal_internal.h).
 *
 * The envelope is always an axis-aligned over-approximation in page space:
 *   - embedded TrueType glyphs: bounding box of the glyf outline points
 *     (off-curve control points included; the curve stays inside their hull);
 *   - embedded CFF glyphs: bounding box of the flattened charstring points
 *     transformed by the CFF FontMatrix to em space;
 *   - embedded Type 1 glyphs: bounding box of the flattened outline in
 *     1/1000 em units;
 *   - Type 3: the /FontBBox transformed to em space by /FontMatrix;
 *   - other fonts with a /FontDescriptor /FontBBox (or the standard-14 AFM
 *     fallback box): the FontBBox transformed by the glyph matrix;
 *   - otherwise /Ascent and /Descent over [0, advance];
 *   - no usable outline or metrics: UNKNOWN.
 *
 * It is not tight ink: control-point hulls, FontBBox and the full ascent/
 * descent range over-approximate the painted shape.  T07 reports this
 * provenance (QwPdfInkSource in the trace) and leaves exact glyph ink / clip /
 * Tr-aware painting to T11; visibility is recorded separately and is not
 * folded into ink_flags (an invisible Tr 3 glyph keeps its shape envelope).
 */

#include "pdf_horizontal_internal.h"

#include <math.h>
#include <string.h>

static void ink_accumulate(QwPdfLayoutRect *rect, int *have,
                           const QwPdfLayoutPoint *p) {
    if (!*have) {
        rect->x0 = rect->x1 = p->x;
        rect->y0 = rect->y1 = p->y;
        *have = 1;
        return;
    }
    if (p->x < rect->x0) rect->x0 = p->x;
    if (p->x > rect->x1) rect->x1 = p->x;
    if (p->y < rect->y0) rect->y0 = p->y;
    if (p->y > rect->y1) rect->y1 = p->y;
}

static QwPdfLayoutPoint ink_em_point(const QwPdfLayoutMatrix *m, double ex,
                                     double ey) {
    QwPdfLayoutPoint p;
    p.x = m->a * ex + m->c * ey + m->e;
    p.y = m->b * ex + m->d * ey + m->f;
    return p;
}

static void ink_add_em_rect(const QwPdfLayoutMatrix *m, double x0, double y0,
                            double x1, double y1, QwPdfLayoutRect *rect,
                            int *have) {
    QwPdfLayoutPoint p;
    p = ink_em_point(m, x0, y0);
    ink_accumulate(rect, have, &p);
    p = ink_em_point(m, x1, y0);
    ink_accumulate(rect, have, &p);
    p = ink_em_point(m, x1, y1);
    ink_accumulate(rect, have, &p);
    p = ink_em_point(m, x0, y1);
    ink_accumulate(rect, have, &p);
}

static void ink_type3(const QwPdfHorizontalMetrics *metrics,
                      const QwPdfLayoutMatrix *matrix,
                      QwPdfLayoutRect *out_bounds, uint32_t *out_flags,
                      QwPdfInkSource *out_source) {
    const double *fm = metrics->type3_matrix;
    double gxs[2];
    double gys[2];
    int corner;
    QwPdfLayoutRect rect = {0};
    int have = 0;

    if (!metrics->has_bbox) {
        return;
    }
    /* /FontBBox is in glyph space; /FontMatrix maps glyph space to em space
     * (the K1 matrix then maps em space to the page).  Transform all four
     * corners so a sheared/rotated FontMatrix stays an envelope. */
    gxs[0] = metrics->bbox[0];
    gxs[1] = metrics->bbox[2];
    gys[0] = metrics->bbox[1];
    gys[1] = metrics->bbox[3];
    for (corner = 0; corner < 4; ++corner) {
        double gx = gxs[corner & 1];
        double gy = gys[(corner >> 1) & 1];
        double ex = fm[0] * gx + fm[2] * gy + fm[4];
        double ey = fm[1] * gx + fm[3] * gy + fm[5];
        QwPdfLayoutPoint p = ink_em_point(matrix, ex, ey);
        ink_accumulate(&rect, &have, &p);
    }
    if (have) {
        *out_bounds = rect;
        *out_flags = QW_PDF_LAYOUT_INK_VALID;
        *out_source = QW_PDF_INK_SOURCE_TYPE3_BBOX;
    }
}

static int ink_ttf_outline(const QwPdfHorizontalMetrics *metrics, uint32_t gid,
                           const QwPdfLayoutMatrix *matrix,
                           QwPdfLayoutRect *out_bounds, int *out_empty) {
    QwPdfGlyphOutline outline;
    double upem;
    size_t index;
    QwPdfLayoutRect rect = {0};
    int have = 0;

    memset(&outline, 0, sizeof(outline));
    if (!qw_pdf_glyph_outline(metrics->program, metrics->program_size, gid,
                              &outline)) {
        return 0;
    }
    upem = metrics->units_per_em != 0u
               ? (double)metrics->units_per_em
               : (double)qw_pdf_glyph_units_per_em(metrics->program,
                                                   metrics->program_size);
    if (upem <= 0.0) {
        upem = 1000.0;
    }
    for (index = 0u; index < outline.count; ++index) {
        QwPdfLayoutPoint p = ink_em_point(matrix, outline.x[index] / upem,
                                          outline.y[index] / upem);
        ink_accumulate(&rect, &have, &p);
    }
    qw_pdf_glyph_outline_free(&outline);
    if (!have) {
        *out_empty = 1;
        return 1;
    }
    *out_bounds = rect;
    return 1;
}

static int ink_cff_outline(const QwPdfHorizontalMetrics *metrics, uint32_t gid,
                           const QwPdfLayoutMatrix *matrix,
                           QwPdfLayoutRect *out_bounds, int *out_empty) {
    QwPdfCffGlyph glyph;
    double fm[6];
    size_t index;
    QwPdfLayoutRect rect = {0};
    int have = 0;

    if (metrics->cff == NULL || metrics->cff_size == 0u) {
        return 0;
    }
    memset(&glyph, 0, sizeof(glyph));
    if (!qw_pdf_cff_glyph_outline(metrics->cff, metrics->cff_size, gid,
                                  &glyph)) {
        return 0;
    }
    qw_pdf_cff_font_transform(metrics->cff, metrics->cff_size, fm);
    for (index = 0u; index < glyph.count; ++index) {
        double ex = glyph.x[index] * fm[0] + glyph.y[index] * fm[2] + fm[4];
        double ey = glyph.x[index] * fm[1] + glyph.y[index] * fm[3] + fm[5];
        QwPdfLayoutPoint p = ink_em_point(matrix, ex, ey);
        ink_accumulate(&rect, &have, &p);
    }
    qw_pdf_cff_glyph_free(&glyph);
    if (!have) {
        *out_empty = 1;
        return 1;
    }
    *out_bounds = rect;
    return 1;
}

static int ink_type1_outline(const QwPdfHorizontalMetrics *metrics,
                             uint32_t gid, const QwPdfLayoutMatrix *matrix,
                             QwPdfLayoutRect *out_bounds, int *out_empty) {
    QwPdfType1Glyph glyph;
    size_t index;
    QwPdfLayoutRect rect = {0};
    int have = 0;

    memset(&glyph, 0, sizeof(glyph));
    if (!qw_pdf_type1_glyph_outline(metrics->program, metrics->program_size,
                                    gid, &glyph)) {
        return 0;
    }
    for (index = 0u; index < glyph.count; ++index) {
        QwPdfLayoutPoint p = ink_em_point(matrix, glyph.x[index] / 1000.0,
                                          glyph.y[index] / 1000.0);
        ink_accumulate(&rect, &have, &p);
    }
    qw_pdf_type1_glyph_free(&glyph);
    if (!have) {
        *out_empty = 1;
        return 1;
    }
    *out_bounds = rect;
    return 1;
}

static void ink_metric_envelope(const QwPdfHorizontalMetrics *metrics,
                                const QwPdfLayoutMatrix *matrix,
                                double width_1000,
                                QwPdfLayoutRect *out_bounds,
                                uint32_t *out_flags,
                                QwPdfInkSource *out_source) {
    QwPdfLayoutRect rect = {0};
    int have = 0;

    if (metrics->has_bbox) {
        ink_add_em_rect(matrix, metrics->bbox[0] / 1000.0,
                        metrics->bbox[1] / 1000.0, metrics->bbox[2] / 1000.0,
                        metrics->bbox[3] / 1000.0, &rect, &have);
        if (have) {
            *out_bounds = rect;
            *out_flags = QW_PDF_LAYOUT_INK_VALID;
            *out_source = metrics->bbox_from_base14
                              ? QW_PDF_INK_SOURCE_BASE14_BBOX
                              : QW_PDF_INK_SOURCE_FONT_BBOX;
        }
        return;
    }
    if (metrics->has_ascent && metrics->has_descent) {
        double x0 = 0.0;
        double x1 = width_1000 / 1000.0;
        if (x1 < x0) {
            double t = x0;
            x0 = x1;
            x1 = t;
        }
        ink_add_em_rect(matrix, x0, metrics->descent / 1000.0, x1,
                        metrics->ascent / 1000.0, &rect, &have);
        if (have) {
            *out_bounds = rect;
            *out_flags = QW_PDF_LAYOUT_INK_VALID;
            *out_source = QW_PDF_INK_SOURCE_ASCENT_DESCENT;
        }
    }
}

void qw_pdf_horizontal_ink(const QwPdfHorizontalMetrics *metrics,
                           uint32_t gid, const QwPdfLayoutMatrix *matrix,
                           int is_whitespace, uint32_t visibility,
                           double width_1000, QwPdfLayoutRect *out_bounds,
                           uint32_t *out_flags, QwPdfInkSource *out_source) {
    QwPdfInkSource source = QW_PDF_INK_SOURCE_NONE;
    uint32_t flags = QW_PDF_LAYOUT_INK_UNKNOWN;
    QwPdfLayoutRect bounds;
    int empty = 0;

    memset(&bounds, 0, sizeof(bounds));
    (void)visibility;
    if (out_bounds == NULL || out_flags == NULL) {
        return;
    }
    if (is_whitespace) {
        *out_bounds = bounds;
        *out_flags = QW_PDF_LAYOUT_INK_EMPTY;
        if (out_source != NULL) {
            *out_source = QW_PDF_INK_SOURCE_EMPTY;
        }
        return;
    }
    if (metrics != NULL && !metrics->is_type3) {
        if (metrics->program_kind == QW_PDF_PROGRAM_TRUETYPE && gid !=
                QW_PDF_LAYOUT_NO_GID &&
            ink_ttf_outline(metrics, gid, matrix, &bounds, &empty)) {
            flags = empty ? QW_PDF_LAYOUT_INK_EMPTY
                          : QW_PDF_LAYOUT_INK_VALID;
            source = empty ? QW_PDF_INK_SOURCE_EMPTY
                           : QW_PDF_INK_SOURCE_TTF_OUTLINE;
        } else if (metrics->program_kind == QW_PDF_PROGRAM_CFF &&
                   gid != QW_PDF_LAYOUT_NO_GID &&
                   ink_cff_outline(metrics, gid, matrix, &bounds, &empty)) {
            flags = empty ? QW_PDF_LAYOUT_INK_EMPTY
                          : QW_PDF_LAYOUT_INK_VALID;
            source = empty ? QW_PDF_INK_SOURCE_EMPTY
                           : QW_PDF_INK_SOURCE_CFF_OUTLINE;
        } else if (metrics->program_kind == QW_PDF_PROGRAM_TYPE1 &&
                   gid != QW_PDF_LAYOUT_NO_GID &&
                   ink_type1_outline(metrics, gid, matrix, &bounds, &empty)) {
            flags = empty ? QW_PDF_LAYOUT_INK_EMPTY
                          : QW_PDF_LAYOUT_INK_VALID;
            source = empty ? QW_PDF_INK_SOURCE_EMPTY
                           : QW_PDF_INK_SOURCE_TYPE1_OUTLINE;
        } else {
            ink_metric_envelope(metrics, matrix, width_1000, &bounds, &flags,
                                &source);
        }
        if (flags == QW_PDF_LAYOUT_INK_EMPTY) {
            memset(&bounds, 0, sizeof(bounds));
        }
    } else if (metrics != NULL && metrics->is_type3) {
        ink_type3(metrics, matrix, &bounds, &flags, &source);
    }
    *out_bounds = bounds;
    *out_flags = flags;
    if (out_source != NULL) {
        *out_source = source;
    }
}

const char *qw_pdf_ink_source_name(QwPdfInkSource source) {
    switch (source) {
    case QW_PDF_INK_SOURCE_EMPTY:
        return "empty";
    case QW_PDF_INK_SOURCE_TTF_OUTLINE:
        return "ttf_outline";
    case QW_PDF_INK_SOURCE_CFF_OUTLINE:
        return "cff_outline";
    case QW_PDF_INK_SOURCE_TYPE1_OUTLINE:
        return "type1_outline";
    case QW_PDF_INK_SOURCE_FONT_BBOX:
        return "font_bbox";
    case QW_PDF_INK_SOURCE_BASE14_BBOX:
        return "base14_bbox";
    case QW_PDF_INK_SOURCE_ASCENT_DESCENT:
        return "ascent_descent";
    case QW_PDF_INK_SOURCE_TYPE3_BBOX:
        return "type3_bbox";
    case QW_PDF_INK_SOURCE_NONE:
    default:
        return "none";
    }
}
