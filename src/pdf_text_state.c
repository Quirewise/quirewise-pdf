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
    QwPdfLayoutMatrix r;
    r.a = first->a * second->a + first->b * second->c;
    r.b = first->a * second->b + first->b * second->d;
    r.c = first->c * second->a + first->d * second->c;
    r.d = first->c * second->b + first->d * second->d;
    r.e = first->e * second->a + first->f * second->c + second->e;
    r.f = first->e * second->b + first->f * second->d + second->f;
    return r;
}

/* Pre-multiplies a text-space translation: Tm = translate(tx, ty) x Tm. */
static void text_translate(QwPdfLayoutMatrix *m, double tx, double ty) {
    m->e += tx * m->a + ty * m->c;
    m->f += tx * m->b + ty * m->d;
}

static QwPdfLayoutPoint text_apply(const QwPdfLayoutMatrix *m, double x,
                                   double y) {
    QwPdfLayoutPoint p;
    p.x = m->a * x + m->c * y + m->e;
    p.y = m->b * x + m->d * y + m->f;
    return p;
}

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
    text_translate(&state->line_matrix, 0.0, -state->leading);
    state->text_matrix = state->line_matrix;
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
}

double qw_pdf_text_tj_adjust_text(double number, double font_size,
                                  double horizontal_scale) {
    return -(number / 1000.0) * font_size * (horizontal_scale / 100.0);
}

double qw_pdf_text_advance_vertical_text(double w1y, int is_word_space,
                                         double font_size, double char_spacing,
                                         double word_spacing) {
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
}

double qw_pdf_text_tj_adjust_vertical_text(double number, double font_size) {
    return -(number / 1000.0) * font_size;
}

void qw_pdf_text_place_parts(const QwPdfLayoutMatrix *tm,
                             const QwPdfLayoutMatrix *ctm, double font_size,
                             double horizontal_scale, double rise,
                             double advance_text, double width_1000,
                             QwPdfTextPlacement *out) {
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
