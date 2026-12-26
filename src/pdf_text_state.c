/*
 * K3 text state and placement (T07 horizontal, T09 vertical pen displacement).
 * See pdf_text_state.h for the displacement model and ownership.  Every pen
 * displacement in the PDF package is computed here; callers advance the text
 * matrix once per code with qw_pdf_text_state_advance() or
 * qw_pdf_text_state_advance_vertical().
 */

#include "pdf_text_state.h"

#include <math.h>
#include <string.h>

#ifdef QUIREWISE_PDF_USE_LAYOUT
#include "quirewise/layout/layout.h"
#endif

static QwPdfLayoutMatrix text_identity(void) {
    QwPdfLayoutMatrix m;
    m.a = 1.0;
    m.b = 0.0;
    m.c = 0.0;
    m.d = 1.0;
    m.e = 0.0;
    m.f = 0.0;
    return m;
}

/* Row-vector composition: applies first, then second. */
static QwPdfLayoutMatrix text_concat(const QwPdfLayoutMatrix *first,
                                     const QwPdfLayoutMatrix *second) {
#ifdef QUIREWISE_PDF_USE_LAYOUT
    QwlMatrix independent_first, independent_second, result;
    QwPdfLayoutMatrix out;
    independent_first.a = first->a; independent_first.b = first->b;
    independent_first.c = first->c; independent_first.d = first->d;
    independent_first.e = first->e; independent_first.f = first->f;
    independent_second.a = second->a; independent_second.b = second->b;
    independent_second.c = second->c; independent_second.d = second->d;
    independent_second.e = second->e; independent_second.f = second->f;
    qwl_matrix_concat(&independent_first, &independent_second, &result);
    out.a = result.a; out.b = result.b; out.c = result.c;
    out.d = result.d; out.e = result.e; out.f = result.f;
    return out;
#else
    QwPdfLayoutMatrix r;
    r.a = first->a * second->a + first->b * second->c;
    r.b = first->a * second->b + first->b * second->d;
    r.c = first->c * second->a + first->d * second->c;
    r.d = first->c * second->b + first->d * second->d;
    r.e = first->e * second->a + first->f * second->c + second->e;
    r.f = first->e * second->b + first->f * second->d + second->f;
    return r;
#endif
}

/* Pre-multiplies a text-space translation: Tm = translate(tx, ty) x Tm. */
static void text_translate(QwPdfLayoutMatrix *m, double tx, double ty) {
#ifdef QUIREWISE_PDF_USE_LAYOUT
    QwlMatrix independent;
    independent.a = m->a; independent.b = m->b;
    independent.c = m->c; independent.d = m->d;
    independent.e = m->e; independent.f = m->f;
    qwl_text_translate_matrix(&independent, tx, ty);
    m->e = independent.e;
    m->f = independent.f;
#else
    m->e += tx * m->a + ty * m->c;
    m->f += tx * m->b + ty * m->d;
#endif
}

#ifndef QUIREWISE_PDF_USE_LAYOUT
static QwPdfLayoutPoint text_apply(const QwPdfLayoutMatrix *m, double x,
                                   double y) {
    QwPdfLayoutPoint p;
    p.x = m->a * x + m->c * y + m->e;
    p.y = m->b * x + m->d * y + m->f;
    return p;
}
#endif

void qw_pdf_text_state_init(QwPdfTextState *state) {
    if (state == NULL) {
        return;
    }
    memset(state, 0, sizeof(*state));
    state->ctm = text_identity();
    state->text_matrix = text_identity();
    state->line_matrix = text_identity();
    state->horizontal_scale = 100.0;
}

void qw_pdf_text_state_save(const QwPdfTextState *state, QwPdfTextState *out) {
    if (state == NULL || out == NULL) {
        return;
    }
    *out = *state;
}

void qw_pdf_text_state_restore(QwPdfTextState *state,
                               const QwPdfTextState *saved) {
    if (state == NULL || saved == NULL) {
        return;
    }
    *state = *saved;
}

void qw_pdf_text_state_begin_text(QwPdfTextState *state) {
    if (state == NULL) {
        return;
    }
    state->text_matrix = text_identity();
    state->line_matrix = text_identity();
}

void qw_pdf_text_state_concat_ctm(QwPdfTextState *state,
                                  const QwPdfLayoutMatrix *m) {
    if (state == NULL || m == NULL) {
        return;
    }
    state->ctm = text_concat(m, &state->ctm);
}

void qw_pdf_text_state_set_matrix(QwPdfTextState *state,
                                  const QwPdfLayoutMatrix *m) {
    if (state == NULL || m == NULL) {
        return;
    }
    state->text_matrix = *m;
    state->line_matrix = *m;
}

void qw_pdf_text_state_move_line(QwPdfTextState *state, double tx, double ty) {
    if (state == NULL) {
        return;
    }
    text_translate(&state->line_matrix, tx, ty);
    state->text_matrix = state->line_matrix;
}

void qw_pdf_text_state_next_line(QwPdfTextState *state) {
    if (state == NULL) {
        return;
    }
#ifdef QUIREWISE_PDF_USE_LAYOUT
    {
        QwlMatrix line, text;
        line.a = state->line_matrix.a; line.b = state->line_matrix.b;
        line.c = state->line_matrix.c; line.d = state->line_matrix.d;
        line.e = state->line_matrix.e; line.f = state->line_matrix.f;
        qwl_text_next_line_matrix(&line, &text, state->leading);
        state->line_matrix.e = line.e; state->line_matrix.f = line.f;
        state->text_matrix = state->line_matrix;
    }
#else
    text_translate(&state->line_matrix, 0.0, -state->leading);
    state->text_matrix = state->line_matrix;
#endif
}

void qw_pdf_text_state_advance(QwPdfTextState *state, double tx) {
    if (state == NULL) {
        return;
    }
    text_translate(&state->text_matrix, tx, 0.0);
}

void qw_pdf_text_state_advance_vertical(QwPdfTextState *state, double ty) {
    if (state == NULL) {
        return;
    }
    text_translate(&state->text_matrix, 0.0, ty);
}

double qw_pdf_text_advance_text(double width_1000, int is_word_space,
                                double font_size, double char_spacing,
                                double word_spacing, double horizontal_scale) {
#ifdef QUIREWISE_PDF_USE_LAYOUT
    return qwl_text_advance_horizontal(width_1000, is_word_space, font_size,
                                       char_spacing, word_spacing,
                                       horizontal_scale);
#else
    double tx;
    if (width_1000 == 0.0 && char_spacing == 0.0 &&
        (!is_word_space || word_spacing == 0.0)) {
        return 0.0;
    }
    tx = (width_1000 / 1000.0) * font_size + char_spacing;
    if (is_word_space) {
        tx += word_spacing;
    }
    return tx * (horizontal_scale / 100.0);
#endif
}

double qw_pdf_text_tj_adjust_text(double number, double font_size,
                                  double horizontal_scale) {
#ifdef QUIREWISE_PDF_USE_LAYOUT
    return qwl_text_tj_adjust_horizontal(number, font_size, horizontal_scale);
#else
    return -(number / 1000.0) * font_size * (horizontal_scale / 100.0);
#endif
}

double qw_pdf_text_advance_vertical_text(double w1y, int is_word_space,
                                         double font_size, double char_spacing,
                                         double word_spacing) {
#ifdef QUIREWISE_PDF_USE_LAYOUT
    return qwl_text_advance_vertical(w1y, is_word_space, font_size,
                                     char_spacing, word_spacing);
#else
    double ty;
    if (w1y == 0.0 && char_spacing == 0.0 &&
        (!is_word_space || word_spacing == 0.0)) {
        return 0.0;
    }
    ty = (w1y / 1000.0) * font_size + char_spacing;
    if (is_word_space) {
        ty += word_spacing;
    }
    return ty;
#endif
}

double qw_pdf_text_tj_adjust_vertical_text(double number, double font_size) {
#ifdef QUIREWISE_PDF_USE_LAYOUT
    return qwl_text_tj_adjust_vertical(number, font_size);
#else
    return -(number / 1000.0) * font_size;
#endif
}

void qw_pdf_text_place_parts(const QwPdfLayoutMatrix *tm,
                             const QwPdfLayoutMatrix *ctm, double font_size,
                             double horizontal_scale, double rise,
                             double advance_text, double width_1000,
                             QwPdfTextPlacement *out) {
#ifdef QUIREWISE_PDF_USE_LAYOUT
    QwlMatrix independent_tm, independent_ctm;
    QwlTextPlacement result;
    int i;
    if (out == NULL) return;
    if (tm != NULL) {
        independent_tm.a = tm->a; independent_tm.b = tm->b;
        independent_tm.c = tm->c; independent_tm.d = tm->d;
        independent_tm.e = tm->e; independent_tm.f = tm->f;
    }
    if (ctm != NULL) {
        independent_ctm.a = ctm->a; independent_ctm.b = ctm->b;
        independent_ctm.c = ctm->c; independent_ctm.d = ctm->d;
        independent_ctm.e = ctm->e; independent_ctm.f = ctm->f;
    }
    qwl_horizontal_place_parts(tm != NULL ? &independent_tm : NULL,
                               ctm != NULL ? &independent_ctm : NULL,
                               font_size, horizontal_scale, rise,
                               advance_text, width_1000, &result);
    out->matrix.a = result.matrix.a; out->matrix.b = result.matrix.b;
    out->matrix.c = result.matrix.c; out->matrix.d = result.matrix.d;
    out->matrix.e = result.matrix.e; out->matrix.f = result.matrix.f;
    out->origin.x = result.origin.x; out->origin.y = result.origin.y;
    out->baseline.dx = result.baseline.dx; out->baseline.dy = result.baseline.dy;
    out->advance.dx = result.advance.dx; out->advance.dy = result.advance.dy;
    out->up.dx = result.up.dx; out->up.dy = result.up.dy;
    for (i = 0; i < 4; i++) {
        out->selection_quad.corner[i].x = result.selection_quad.corner[i].x;
        out->selection_quad.corner[i].y = result.selection_quad.corner[i].y;
    }
    out->advance_text = result.advance_text;
    out->advance_em = result.advance_em;
    out->width_1000 = result.width_1000;
    return;
#else
    QwPdfLayoutMatrix c;
    QwPdfLayoutMatrix s;
    QwPdfLayoutMatrix m;
    double len;
    double scale;

    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    if (tm == NULL || ctm == NULL) {
        out->baseline.dx = 1.0;
        out->matrix.a = 1.0;
        out->matrix.d = 1.0;
        return;
    }
    c = text_concat(tm, ctm);
    /* S maps em-normalized glyph space to scaled, risen text space. */
    s.a = font_size * (horizontal_scale / 100.0);
    s.b = 0.0;
    s.c = 0.0;
    s.d = font_size;
    s.e = 0.0;
    s.f = rise;
    m = text_concat(&s, &c);
    out->matrix = m;
    out->origin = text_apply(&c, 0.0, rise);
    /* Pen displacement is the unscaled text-space tx mapped by Tm x CTM. */
    out->advance.dx = c.a * advance_text;
    out->advance.dy = c.b * advance_text;
    /* Unit baseline direction: text x axis mapped through CTM x Tm. */
    len = hypot(c.a, c.b);
    if (len > 1e-12) {
        out->baseline.dx = c.a / len;
        out->baseline.dy = c.b / len;
    } else {
        double clen = hypot(ctm->a, ctm->b);
        if (clen > 1e-12) {
            out->baseline.dx = ctm->a / clen;
            out->baseline.dy = ctm->b / clen;
        } else {
            out->baseline.dx = 1.0;
            out->baseline.dy = 0.0;
        }
    }
    out->up.dx = m.c;
    out->up.dy = m.d;
    out->selection_quad.corner[0] = out->origin;
    out->selection_quad.corner[1].x = out->origin.x + out->advance.dx;
    out->selection_quad.corner[1].y = out->origin.y + out->advance.dy;
    out->selection_quad.corner[2].x = out->selection_quad.corner[1].x +
                                      out->up.dx;
    out->selection_quad.corner[2].y = out->selection_quad.corner[1].y +
                                      out->up.dy;
    out->selection_quad.corner[3].x = out->origin.x + out->up.dx;
    out->selection_quad.corner[3].y = out->origin.y + out->up.dy;
    out->advance_text = advance_text;
    out->width_1000 = width_1000;
    scale = font_size * (horizontal_scale / 100.0);
    if (scale > 1e-12 || scale < -1e-12) {
        out->advance_em = advance_text / scale;
    } else {
        out->advance_em = 0.0;
    }
#endif
}

void qw_pdf_text_state_place(const QwPdfTextState *state, double width_1000,
                             int is_word_space, QwPdfTextPlacement *out) {
    double tx;
    if (state == NULL || out == NULL) {
        return;
    }
    tx = qw_pdf_text_advance_text(width_1000, is_word_space, state->font_size,
                                  state->char_spacing, state->word_spacing,
                                  state->horizontal_scale);
    qw_pdf_text_place_parts(&state->text_matrix, &state->ctm,
                            state->font_size, state->horizontal_scale,
                            state->rise, tx, width_1000, out);
}
