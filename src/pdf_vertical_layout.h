#ifndef QUIREWISE_PDF_VERTICAL_LAYOUT_H
#define QUIREWISE_PDF_VERTICAL_LAYOUT_H

/*
 * T09 vertical-writing glyph placement (WMode 1, private module).
 *
 * PDF 32000-1 9.4.4 and 9.7.4.3:
 *   - The current text position is the glyph's *vertical origin* (the point
 *     on the vertical baseline where the pen sits).
 *   - The glyph outline is drawn from its *horizontal origin*, which is the
 *     vertical origin minus the position vector v = (v1x, v1y) in glyph
 *     space (1/1000 em).  The glyph stays upright in the page unless the text
 *     rendering matrix itself rotates it.
 *   - The pen advances along the text-space y axis by
 *       ty = (w1y / 1000) * Tfs + Tc + Tw * is_word_space
 *     (no Th; see qw_pdf_text_advance_vertical_text).
 *
 * K1 geometry produced here:
 *   matrix     = text rendering matrix with translation at the glyph's
 *                horizontal origin H = P - L * (v / 1000), where P is the
 *                vertical origin and L = [Tfs*Th 0; 0 Tfs] x Tm x CTM.
 *                This is the matrix a painter uses to draw the outline
 *                (glyph space origin = horizontal origin).
 *   origin     = H = (matrix.e, matrix.f)  (K1: origin == matrix translation)
 *   vertical_origin = P (the pen; trace origin for GLYPH events)
 *   advance    = ty * (Tm x CTM).linear * (0, 1)
 *   baseline   = unit vector of the text-space "down" axis, -(Tm x CTM) *
 *                (0, 1); (0, -1) for upright TTB text.
 *   direction  = TTB when the authored advance follows the baseline (ty <= 0),
 *                BTT when it runs against it (ty > 0; e.g. w1y > 0 or negative
 *                font size).
 *   selection_quad = the glyph's vertical cell, independent of origin:
 *                corner0 = P - cross/2   (cell top-left)
 *                corner1 = corner0 + advance
 *                corner2 = corner1 + cross
 *                corner3 = corner0 + cross
 *     where cross = L * (cell_w / 1000, 0) and cell_w is the effective
 *     horizontal width w0 (1/1000 em; 1000 when w0 <= 0).  The cell is
 *     centered on the vertical baseline and has the advance as its height,
 *     mirroring T07 where the horizontal selection quad is the advance by
 *     one em "up".  For VERTICAL records the K1 selection quad is therefore
 *     authoritative: it is NOT [origin, origin+advance, ...] because origin
 *     is the outline origin, not the cell corner (see handoff to T12).
 *
 * This module does not advance the state; callers advance once with
 * qw_pdf_text_state_advance_vertical().  Ink envelopes use the glyph matrix
 * like horizontal text (qw_pdf_horizontal_ink), so vertical ink bounds are
 * likewise over-approximations; T11 owns exact ink and painting.
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/pdf/pdf_layout.h"
#include "pdf_text_state.h"
#include "pdf_vertical_metrics.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct QwPdfVerticalPlacement {
    QwPdfTextPlacement placement;       /* K1 geometry + vertical cell quad */
    QwPdfLayoutPoint vertical_origin;   /* pen on the vertical baseline */
    QwPdfLayoutPoint horizontal_origin; /* outline origin == placement.origin */
    double w0_1000;                     /* horizontal width used for v1x/cell */
    double w1y_1000;                    /* vertical displacement (1/1000 em) */
    double v1x_1000;                    /* position vector x (1/1000 em) */
    double v1y_1000;                    /* position vector y (1/1000 em) */
    QwPdfLayoutDirection direction;     /* TTB or BTT */
} QwPdfVerticalPlacement;

/* Computes one vertical glyph placement from the current text state and
 * resolved vertical metrics.  Does not modify `state`.  `is_word_space` is
 * true only for a single-byte code 32 in a simple font (always false for
 * composite/vertical fonts). */
void qw_pdf_vertical_place(const QwPdfTextState *state, double w0_1000,
                           int is_word_space,
                           const QwPdfVerticalGlyphMetric *metric,
                           QwPdfVerticalPlacement *out);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_VERTICAL_LAYOUT_H */
