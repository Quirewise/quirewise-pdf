/*
 * T09 vertical glyph placement.  See pdf_vertical_layout.h for the geometry
 * contract and the K1 field conventions.
 */

#include "pdf_vertical_layout.h"

#include <math.h>
#include <string.h>

#ifndef QUIREWISE_PDF_USE_LAYOUT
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
#endif

void qw_pdf_vertical_place(const QwPdfTextState *state, double w0_1000,
                           int is_word_space,
                           const QwPdfVerticalGlyphMetric *metric,
                           QwPdfVerticalPlacement *out) {
#ifdef QUIREWISE_PDF_USE_LAYOUT
    QwlVerticalState independent;
    QwLayoutVerticalMetric independent_metric;
    QwlVerticalPlacement result;
    int i, valid = state != NULL && metric != NULL;
    if (out == NULL) return;
    if (valid) {
        independent.ctm.a = state->ctm.a; independent.ctm.b = state->ctm.b;
        independent.ctm.c = state->ctm.c; independent.ctm.d = state->ctm.d;
        independent.ctm.e = state->ctm.e; independent.ctm.f = state->ctm.f;
        independent.text_matrix.a = state->text_matrix.a;
        independent.text_matrix.b = state->text_matrix.b;
        independent.text_matrix.c = state->text_matrix.c;
        independent.text_matrix.d = state->text_matrix.d;
        independent.text_matrix.e = state->text_matrix.e;
        independent.text_matrix.f = state->text_matrix.f;
        independent.font_size = state->font_size;
        independent.char_spacing = state->char_spacing;
        independent.word_spacing = state->word_spacing;
        independent.horizontal_scale = state->horizontal_scale;
        independent.rise = state->rise;
        independent_metric.w1y = metric->w1y;
        independent_metric.v1x = metric->v1x;
        independent_metric.v1y = metric->v1y;
        independent_metric.v1x_from_width = metric->v1x_from_width;
        independent_metric.source = (QwLayoutVerticalSource)metric->source;
    }
    qwl_vertical_place(valid ? &independent : NULL, w0_1000, is_word_space,
                       valid ? &independent_metric : NULL, &result);
    memset(out, 0, sizeof(*out));
    out->placement.matrix.a = result.placement.matrix.a;
    out->placement.matrix.b = result.placement.matrix.b;
    out->placement.matrix.c = result.placement.matrix.c;
    out->placement.matrix.d = result.placement.matrix.d;
    out->placement.matrix.e = result.placement.matrix.e;
    out->placement.matrix.f = result.placement.matrix.f;
    out->placement.origin.x = result.placement.origin.x;
    out->placement.origin.y = result.placement.origin.y;
    out->placement.baseline.dx = result.placement.baseline.dx;
    out->placement.baseline.dy = result.placement.baseline.dy;
    out->placement.advance.dx = result.placement.advance.dx;
    out->placement.advance.dy = result.placement.advance.dy;
    out->placement.up.dx = result.placement.up.dx;
    out->placement.up.dy = result.placement.up.dy;
    for (i = 0; i < 4; i++) {
        out->placement.selection_quad.corner[i].x =
            result.placement.selection_quad.corner[i].x;
        out->placement.selection_quad.corner[i].y =
            result.placement.selection_quad.corner[i].y;
    }
    out->placement.advance_text = result.placement.advance_text;
    out->placement.advance_em = result.placement.advance_em;
    out->placement.width_1000 = result.placement.width_1000;
    out->vertical_origin.x = result.vertical_origin.x;
    out->vertical_origin.y = result.vertical_origin.y;
    out->horizontal_origin.x = result.horizontal_origin.x;
    out->horizontal_origin.y = result.horizontal_origin.y;
    out->w0_1000 = result.w0_1000;
    out->w1y_1000 = result.w1y_1000;
    out->v1x_1000 = result.v1x_1000;
    out->v1y_1000 = result.v1y_1000;
    out->direction = (QwPdfLayoutDirection)result.direction;
    return;
#else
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
#endif
}
