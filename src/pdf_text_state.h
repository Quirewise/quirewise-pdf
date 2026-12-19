#ifndef QUIREWISE_PDF_TEXT_STATE_H
#define QUIREWISE_PDF_TEXT_STATE_H

/*
 * K3 horizontal text state and position (T07, private module).
 *
 * This is the single implementation of horizontal glyph displacement for the
 * PDF package: the legacy qw_pdf_extract_text* path (pdf_text_font.c) and the
 * K1 layout producer (pdf_horizontal_layout.c) both compute every character's
 * pen advance through qw_pdf_text_advance_text(), so one character code can
 * only ever move the pen once.  No branch in this module or its callers may
 * advance the pen for rendering reasons.
 *
 * Model (PDF 32000-1 9.4.4, horizontal writing mode)
 * - Text state parameters: Tfs (font size), Tc (character spacing), Tw (word
 *   spacing), Th (horizontal scaling, percent), TL (leading), Ts (rise),
 *   Tr (rendering mode).
 * - Text matrix Tm and text line matrix Tlm are text-space -> user-space
 *   matrices.  Coordinates are PDF user space, y up, before /Rotate,
 *   /CropBox and /UserUnit.
 * - Glyph displacement in unscaled text space:
 *     tx = ((w0 / 1000) * Tfs + Tc + Tw * is_word_space) * (Th / 100)
 *   where w0 is the glyph width in 1/1000 em and is_word_space is true only
 *   for single-byte character code 32 (PDF word spacing never applies to
 *   multi-byte codes).
 * - TJ number adjustment in unscaled text space:
 *     tx = -(number / 1000) * Tfs * (Th / 100)
 *   (Tc/Tw do not apply).
 * - Glyph rendering matrix (em-normalized glyph space -> page user space):
 *     M = [Tfs*Th 0 0 Tfs 0 Ts] x Tm x CTM
 *   with row-vector concatenation, so (e, f) is the baseline origin at the
 *   rise offset (Ts) and (c, d) is the "up" vector of one em.
 * - Pen advance in page space: advance = (Tm x CTM).linear * (tx, 0).
 *   This works for negative font sizes, negative kerning/spacing, zero
 *   widths, rotation, mirroring and shearing without special cases.
 * - Baseline: unit vector of (Tm x CTM).linear * (1, 0).  A degenerate text
 *   matrix (zero linear part) falls back to the CTM x-axis, then to (1, 0).
 *
 * K3 split: T09 owns vertical writing (WMode 1, W2/DW2, vertical origin and
 * page rotation/view transforms); T10 owns clusters, ligatures and bidi.
 * This module owns the text state and the horizontal and vertical pen
 * displacement formulas; vertical glyph placement (W2 position vector,
 * vertical origin and selection cell) lives in pdf_vertical_layout.h.
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/pdf/pdf_layout.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct QwPdfTextState {
    QwPdfLayoutMatrix ctm;          /* current transformation matrix */
    QwPdfLayoutMatrix text_matrix;  /* Tm */
    QwPdfLayoutMatrix line_matrix;  /* Tlm */
    double font_size;               /* Tfs */
    double char_spacing;            /* Tc */
    double word_spacing;            /* Tw */
    double horizontal_scale;        /* Th, percent (100 = 1.0) */
    double leading;                 /* TL */
    double rise;                    /* Ts */
    uint32_t render_mode;           /* Tr, 0..7 */
    /* Opaque font reference owned by the caller; saved/restored with the
     * state so q/Q switches the selected font back.  K3 never dereferences
     * it. */
    void *font;
} QwPdfTextState;

typedef struct QwPdfTextPlacement {
    QwPdfLayoutMatrix matrix;       /* em-normalized glyph space -> page */
    QwPdfLayoutPoint origin;        /* baseline origin, (e, f) of matrix */
    QwPdfLayoutVector baseline;     /* unit vector along baseline */
    QwPdfLayoutVector advance;      /* pen displacement in page space */
    QwPdfLayoutVector up;           /* one em "up" vector in page space */
    QwPdfLayoutQuad selection_quad; /* [origin, +advance, +advance+up, +up] */
    double advance_text;            /* tx in unscaled text space */
    double advance_em;              /* tx / (Tfs * Th), 0 when degenerate */
    double width_1000;              /* effective w0 used for the advance */
} QwPdfTextPlacement;

/* Initializes the default graphics/text state: identity matrices, Tfs 0,
 * Tc/Tw/TL/Ts 0, Th 100, Tr 0 (PDF initial values). */
void qw_pdf_text_state_init(QwPdfTextState *state);

/* q/Q: whole-state snapshot (graphics state plus text matrices, matching the
 * existing legacy extractor's save/restore scope). */
void qw_pdf_text_state_save(const QwPdfTextState *state, QwPdfTextState *out);
void qw_pdf_text_state_restore(QwPdfTextState *state,
                               const QwPdfTextState *saved);

/* BT: resets Tm and Tlm to identity; text state parameters persist. */
void qw_pdf_text_state_begin_text(QwPdfTextState *state);

/* cm: CTM = m x CTM. */
void qw_pdf_text_state_concat_ctm(QwPdfTextState *state,
                                  const QwPdfLayoutMatrix *m);
/* Tm */
void qw_pdf_text_state_set_matrix(QwPdfTextState *state,
                                  const QwPdfLayoutMatrix *m);
/* Td: Tlm = translate(tx, ty) x Tlm; Tm = Tlm. */
void qw_pdf_text_state_move_line(QwPdfTextState *state, double tx, double ty);
/* T*: Tlm = translate(0, -TL) x Tlm; Tm = Tlm. */
void qw_pdf_text_state_next_line(QwPdfTextState *state);
/* Advances Tm by (tx, 0) in text space: Tm = translate(tx, 0) x Tm. */
void qw_pdf_text_state_advance(QwPdfTextState *state, double tx);

/* ---- Vertical writing mode (WMode 1, PDF 32000-1 9.4.4) ------------------
 * In vertical writing the pen moves along the text-space y axis instead:
 *   ty = ((w1 / 1000) * Tfs + Tc + Tw * is_word_space)
 * Horizontal scaling Th is not applied to the vertical displacement, and a
 * TJ number adjusts the vertical coordinate by
 *   ty = -(number / 1000) * Tfs.
 * The text matrix is updated with Tm = translate(0, ty) x Tm.  The glyph
 * rendering matrix still uses Th for the glyph shape; T09's
 * pdf_vertical_layout.h computes the vertical origin and selection cell. */
double qw_pdf_text_advance_vertical_text(double w1y, int is_word_space,
                                         double font_size, double char_spacing,
                                         double word_spacing);
double qw_pdf_text_tj_adjust_vertical_text(double number, double font_size);
/* Advances Tm by (0, ty) in text space: Tm = translate(0, ty) x Tm. */
void qw_pdf_text_state_advance_vertical(QwPdfTextState *state, double ty);

/* Shared advance formulas (the only place a horizontal pen displacement is
 * computed).  width_1000 is the effective glyph width in 1/1000 em. */
double qw_pdf_text_advance_text(double width_1000, int is_word_space,
                                double font_size, double char_spacing,
                                double word_spacing, double horizontal_scale);
double qw_pdf_text_tj_adjust_text(double number, double font_size,
                                  double horizontal_scale);

/* Computes the full horizontal placement for one glyph.  Does not modify the
 * state; callers advance the pen with qw_pdf_text_state_advance() exactly once
 * after using the placement.  `width_1000` may be zero or negative. */
void qw_pdf_text_state_place(const QwPdfTextState *state, double width_1000,
                             int is_word_space, QwPdfTextPlacement *out);

/* Pure placement helper for callers that keep their own state structs. */
void qw_pdf_text_place_parts(const QwPdfLayoutMatrix *tm,
                             const QwPdfLayoutMatrix *ctm, double font_size,
                             double horizontal_scale, double rise,
                             double advance_text, double width_1000,
                             QwPdfTextPlacement *out);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_TEXT_STATE_H */
