/*
 * T09 vertical glyph placement.  See pdf_vertical_layout.h for the geometry
 * contract and the K1 field conventions.
 */

#include "pdf_vertical_layout.h"

#include <math.h>
#include <string.h>

static QwPdfLayoutMatrix v_concat(const QwPdfLayoutMatrix *first,
                                  const QwPdfLayoutMatrix *second) {
    QwPdfLayoutMatrix r;
    r.a = first->a * second->a + first->b * second->c;
    r.b = first->a * second->b + first->b * second->d;
    r.c = first->c * second->a + first->d * second->c;
    r.d = first->c * second->b + first->d * second->d;
    r.e = first->e * second->a + first->f * second->c + second->e;
    r.f = first->e * second->b + first->f * second->d + second->f;
    return r;
}

static QwPdfLayoutPoint v_apply(const QwPdfLayoutMatrix *m, double x,
                                double y) {
    QwPdfLayoutPoint p;
    p.x = m->a * x + m->c * y + m->e;
    p.y = m->b * x + m->d * y + m->f;
    return p;
}

void qw_pdf_vertical_place(const QwPdfTextState *state, double w0_1000,
                           int is_word_space,
                           const QwPdfVerticalGlyphMetric *metric,
                           QwPdfVerticalPlacement *out) {
    QwPdfLayoutMatrix combined;
    QwPdfLayoutMatrix scale;
    QwPdfLayoutMatrix glyph_matrix;
    QwPdfLayoutPoint pen;
    QwPdfLayoutPoint horizontal;
    QwPdfLayoutVector cross;
    double ty;
    double cell_w;
    double len;
    double baseline_x;
    double baseline_y;

    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->placement.origin.x = 0.0;
    out->placement.origin.y = 0.0;
    out->placement.baseline.dx = 0.0;
    out->placement.baseline.dy = -1.0;
    out->placement.matrix.a = 1.0;
    out->placement.matrix.d = 1.0;
    out->direction = QW_PDF_LAYOUT_DIRECTION_TTB;
    if (state == NULL || metric == NULL) {
        return;
    }
    /* combined = Tm x CTM; scale maps em glyph space to risen text space. */
    combined = v_concat(&state->text_matrix, &state->ctm);
    scale.a = state->font_size * (state->horizontal_scale / 100.0);
    scale.b = 0.0;
    scale.c = 0.0;
    scale.d = state->font_size;
    scale.e = 0.0;
    scale.f = state->rise;
    glyph_matrix = v_concat(&scale, &combined);
    /* P is the text position: the glyph's vertical origin. */
    pen = v_apply(&combined, 0.0, state->rise);
    /* H = P - L * (v / 1000) is the outline's horizontal origin. */
    horizontal.x = pen.x - (glyph_matrix.a * metric->v1x +
                            glyph_matrix.c * metric->v1y) /
                               1000.0;
    horizontal.y = pen.y - (glyph_matrix.b * metric->v1x +
                            glyph_matrix.d * metric->v1y) /
                               1000.0;

    out->placement.matrix = glyph_matrix;
    out->placement.matrix.e = horizontal.x;
    out->placement.matrix.f = horizontal.y;
    out->placement.origin = horizontal;
    out->horizontal_origin = horizontal;
    out->vertical_origin = pen;
    out->w0_1000 = w0_1000;
    out->w1y_1000 = metric->w1y;
    out->v1x_1000 = metric->v1x;
    out->v1y_1000 = metric->v1y;

    ty = qw_pdf_text_advance_vertical_text(
        metric->w1y, is_word_space, state->font_size, state->char_spacing,
        state->word_spacing);
    out->placement.advance.dx = combined.c * ty;
    out->placement.advance.dy = combined.d * ty;
    out->placement.advance_text = ty;
    if (fabs(state->font_size) > 1e-12) {
        out->placement.advance_em = ty / state->font_size;
    } else {
        out->placement.advance_em = 0.0;
    }
    out->placement.width_1000 = w0_1000;

    /* Baseline: the text-space "down" axis (negative text y) through Tm x CTM.
     * A degenerate text matrix falls back to the CTM y axis, then (0, -1). */
    baseline_x = -combined.c;
    baseline_y = -combined.d;
    len = hypot(baseline_x, baseline_y);
    if (len <= 1e-12) {
        baseline_x = -state->ctm.c;
        baseline_y = -state->ctm.d;
        len = hypot(baseline_x, baseline_y);
    }
    if (len > 1e-12) {
        out->placement.baseline.dx = baseline_x / len;
        out->placement.baseline.dy = baseline_y / len;
    } else {
        out->placement.baseline.dx = 0.0;
        out->placement.baseline.dy = -1.0;
    }
    out->direction = ty > 0.0 ? QW_PDF_LAYOUT_DIRECTION_BTT
                              : QW_PDF_LAYOUT_DIRECTION_TTB;

    /* Selection cell: width = w0 (centered on the vertical baseline), height
     * = the pen advance.  corner0 is the cell's top-left corner. */
    cell_w = fabs(w0_1000);
    if (!(cell_w > 0.0)) {
        cell_w = 1000.0;
    }
    cross.dx = glyph_matrix.a * (cell_w / 1000.0);
    cross.dy = glyph_matrix.b * (cell_w / 1000.0);
    out->placement.up = cross;
    out->placement.selection_quad.corner[0].x = pen.x - cross.dx * 0.5;
    out->placement.selection_quad.corner[0].y = pen.y - cross.dy * 0.5;
    out->placement.selection_quad.corner[1].x =
        out->placement.selection_quad.corner[0].x + out->placement.advance.dx;
    out->placement.selection_quad.corner[1].y =
        out->placement.selection_quad.corner[0].y + out->placement.advance.dy;
    out->placement.selection_quad.corner[2].x =
        out->placement.selection_quad.corner[1].x + cross.dx;
    out->placement.selection_quad.corner[2].y =
        out->placement.selection_quad.corner[1].y + cross.dy;
    out->placement.selection_quad.corner[3].x =
        out->placement.selection_quad.corner[0].x + cross.dx;
    out->placement.selection_quad.corner[3].y =
        out->placement.selection_quad.corner[0].y + cross.dy;
}
