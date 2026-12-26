/*
 * Adapter: PDF Type 1 glyph API through standalone Quirewise::Font.
 * Built only with QUIREWISE_PDF_USE_FONT=ON (default OFF retains
 * pdf_type1_glyph.c). Boundary copies preserve the PDF-owned struct layout.
 */
#include <string.h>

#include "quirewise/font/font.h"
#include "quirewise/pdf/internal/pdf_internal.h"

_Static_assert(sizeof(QwfType1Glyph) == sizeof(QwPdfType1Glyph),
               "QwfType1Glyph/QwPdfType1Glyph layout size mismatch");

int qw_pdf_type1_probe(const uint8_t *data, size_t size) {
    return qwf_type1_probe(data, size);
}

uint32_t qw_pdf_type1_glyph_count(const uint8_t *data, size_t size) {
    return qwf_type1_glyph_count(data, size);
}

int qw_pdf_type1_gid_for_name(const uint8_t *data, size_t size,
                              const char *name, uint32_t *out_gid) {
    return qwf_type1_gid_for_name(data, size, name, out_gid);
}

int qw_pdf_type1_glyph_outline(const uint8_t *data, size_t size, uint32_t gid,
                               QwPdfType1Glyph *glyph) {
    QwfType1Glyph converted;
    int result;
    if (glyph == NULL) {
        return 0;
    }
    memset(&converted, 0, sizeof(converted));
    result = qwf_type1_glyph_outline(data, size, gid, &converted);
    memcpy(glyph, &converted, sizeof(converted));
    return result;
}

void qw_pdf_type1_glyph_free(QwPdfType1Glyph *glyph) {
    QwfType1Glyph converted;
    if (glyph == NULL) {
        return;
    }
    memcpy(&converted, glyph, sizeof(converted));
    qwf_type1_glyph_free(&converted);
    memset(glyph, 0, sizeof(*glyph));
}
