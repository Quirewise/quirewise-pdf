/*
 * Adapter: PDF CFF glyph API through standalone Quirewise::Font.
 * Built only with QUIREWISE_PDF_USE_FONT=ON (default OFF retains
 * pdf_cff_glyph.c). Boundary copies preserve the PDF-owned struct layout.
 */
#include "pdf_cff_glyph.h"

#include <string.h>

#include "quirewise/font/font.h"

_Static_assert(sizeof(QwfCffGlyph) == sizeof(QwPdfCffGlyph),
               "QwfCffGlyph/QwPdfCffGlyph layout size mismatch");

uint32_t qw_pdf_cff_glyph_count(const uint8_t *cff, size_t cff_size) {
    return qwf_cff_glyph_count(cff, cff_size);
}

void qw_pdf_cff_font_transform(const uint8_t *cff, size_t cff_size,
                               double matrix[6]) {
    qwf_cff_font_transform(cff, cff_size, matrix);
}

void qw_pdf_cff_font_matrix(const uint8_t *cff, size_t cff_size, double *a,
                            double *d) {
    qwf_cff_font_matrix(cff, cff_size, a, d);
}

void qw_pdf_cff_glyph_free(QwPdfCffGlyph *glyph) {
    QwfCffGlyph converted;
    if (glyph == NULL) {
        return;
    }
    memcpy(&converted, glyph, sizeof(converted));
    qwf_cff_glyph_free(&converted);
    memset(glyph, 0, sizeof(*glyph));
}

int qw_pdf_cff_glyph_outline(const uint8_t *cff, size_t cff_size, uint32_t gid,
                             QwPdfCffGlyph *glyph) {
    QwfCffGlyph converted;
    int result;
    if (glyph == NULL) {
        return 0;
    }
    memset(&converted, 0, sizeof(converted));
    result = qwf_cff_glyph_outline(cff, cff_size, gid, &converted);
    memcpy(glyph, &converted, sizeof(converted));
    return result;
}

int qw_pdf_cff_gid_for_name(const uint8_t *cff, size_t cff_size,
                            const char *name, uint32_t *out_gid) {
    return qwf_cff_gid_for_name(cff, cff_size, name, out_gid);
}

int qw_pdf_cff_gid_for_cid(const uint8_t *cff, size_t cff_size, uint32_t cid,
                           uint32_t *out_gid) {
    return qwf_cff_gid_for_cid(cff, cff_size, cid, out_gid);
}
