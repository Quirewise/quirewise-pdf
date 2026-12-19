#ifndef QUIREWISE_PDF_FONT_SELFTYPE_H
#define QUIREWISE_PDF_FONT_SELFTYPE_H

/*
 * T06 self-authored symbol/dingbat glyph fallback (internal, not installed).
 *
 * A small subset of Symbol and ZapfDingbats codes has self-authored vector
 * outlines made from simple filled contours (1000/em, y up, baseline y=0).
 * Contours follow the nonzero winding rule: outer contours are counter
 * clockwise, holes clockwise.  `advance` equals the standard AFM width so
 * positioning metrics stay consistent with the original PDF size.
 *
 * These outlines are a last-resort deterministic fallback for standard-14
 * symbol fonts when neither the embedded program nor a Unicode-covered face
 * (Noto Sans Greek, or an explicitly enabled user/system font) provides the
 * glyph.  Codes without an entry are genuine gaps and must be reported as
 * missing, never painted as .notdef or blank.
 */
#include <stddef.h>
#include <stdint.h>

#include "pdf_font_standard14.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct QwPdfSelftypeGlyph {
    QwPdfStd14Font font;
    uint32_t code;
    uint16_t advance; /* 1/1000 em, matches qw_pdf_standard14_afm_width */
    int16_t x_min;
    int16_t y_min;
    int16_t x_max;
    int16_t y_max;
    const int16_t *xs; /* borrowed points, 1000/em units */
    const int16_t *ys;
    const uint16_t *contour_counts; /* points per contour */
    size_t contour_count;
    size_t point_count;
} QwPdfSelftypeGlyph;

/* 1 when a self-authored glyph exists for (font, code). */
int qw_pdf_selftype_has_glyph(QwPdfStd14Font font, uint32_t code);
int qw_pdf_selftype_lookup(QwPdfStd14Font font, uint32_t code,
                           QwPdfSelftypeGlyph *out);
size_t qw_pdf_selftype_glyph_count(QwPdfStd14Font font);
int qw_pdf_selftype_glyph_at(QwPdfStd14Font font, size_t index,
                             QwPdfSelftypeGlyph *out);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_FONT_SELFTYPE_H */
