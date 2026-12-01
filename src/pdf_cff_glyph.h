#ifndef QW_PDF_CFF_GLYPH_H
#define QW_PDF_CFF_GLYPH_H

#include <stddef.h>
#include <stdint.h>

/* A decoded CFF (Type2 charstring) glyph outline. Points are cubic-Bezier
 * flattened into polylines; each contour is closed. */
typedef struct QwPdfCffGlyph {
    float *x;
    float *y;
    size_t count;
    size_t capacity;
    size_t *contour_end;
    size_t contour_count;
    size_t contour_capacity;
    int16_t units_per_em;
} QwPdfCffGlyph;

/* Extracts the outline of glyph `gid` from a bare CFF font program. Returns 1
 * on success (the caller frees with qw_pdf_cff_glyph_free). */
int qw_pdf_cff_glyph_outline(const uint8_t *cff, size_t cff_size, uint32_t gid,
                             QwPdfCffGlyph *glyph);

void qw_pdf_cff_glyph_free(QwPdfCffGlyph *glyph);

/* Number of glyphs declared by the CFF CharStrings INDEX. */
uint32_t qw_pdf_cff_glyph_count(const uint8_t *cff, size_t cff_size);

/* Finds the glyph id whose charset name matches `name`. Returns 1 on
 * success. */
int qw_pdf_cff_gid_for_name(const uint8_t *cff, size_t cff_size,
                            const char *name, uint32_t *out_gid);

/* FontMatrix scale (a, d) in 1/1000 em units; default 0.001. */
void qw_pdf_cff_font_matrix(const uint8_t *cff, size_t cff_size,
                            double *a, double *d);

#endif