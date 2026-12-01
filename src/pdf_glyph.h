#ifndef QW_PDF_GLYPH_H
#define QW_PDF_GLYPH_H

#include <stddef.h>
#include <stdint.h>

/* A decoded TrueType glyph outline: a flat point list with on/off-curve flags
 * in font units. Quadratic control points are kept as-is (on = 0). */
typedef struct QwPdfGlyphOutline {
    int16_t *x;
    int16_t *y;
    uint8_t *on_curve;
    size_t count;
    size_t capacity;
    size_t *contour_end;
    size_t contour_count;
    size_t contour_capacity;
    int16_t x_min;
    int16_t y_min;
    int16_t x_max;
    int16_t y_max;
} QwPdfGlyphOutline;

/* Extracts the outline of one glyph from a TrueType font program. Returns 1 on
 * success and fills `outline` (caller frees with qw_pdf_glyph_outline_free). */
int qw_pdf_glyph_outline(const uint8_t *font, size_t font_size, uint32_t gid,
                         QwPdfGlyphOutline *outline);

void qw_pdf_glyph_outline_free(QwPdfGlyphOutline *outline);

/* Units per em from the head table (1000 when unavailable). */
uint16_t qw_pdf_glyph_units_per_em(const uint8_t *font, size_t font_size);

/* Maps a character code to a glyph id through the font's cmap (format 4). */
uint32_t qw_pdf_glyph_gid_for_code(const uint8_t *font, size_t font_size,
                                   uint32_t code);

#endif