/*
 * Adapter: PDF TrueType glyph API through standalone Quirewise::Font.
 * Built only with QUIREWISE_PDF_USE_FONT=ON (default OFF retains
 * pdf_glyph.c). Layout conversion keeps the PDF-owned structure/API intact.
 */
#include "pdf_glyph.h"

#include <string.h>

#include "quirewise/font/font.h"

_Static_assert(sizeof(QwfOutline) == sizeof(QwPdfGlyphOutline),
               "QwfOutline/QwPdfGlyphOutline layout size mismatch");

uint16_t qw_pdf_glyph_advance_1000(const uint8_t *font, size_t font_size,
                                   uint32_t gid) {
    return qwf_truetype_advance_1000(font, font_size, gid);
}

uint16_t qw_pdf_glyph_units_per_em(const uint8_t *font, size_t font_size) {
    return qwf_truetype_units_per_em(font, font_size);
}

uint32_t qw_pdf_glyph_gid_for_code(const uint8_t *font, size_t font_size,
                                   uint32_t code) {
    return qwf_truetype_gid_for_code(font, font_size, code);
}

int qw_pdf_glyph_outline(const uint8_t *font, size_t font_size, uint32_t gid,
                         QwPdfGlyphOutline *outline) {
    QwfOutline converted;
    int result;
    if (outline == NULL) {
        return 0;
    }
    memset(&converted, 0, sizeof(converted));
    result = qwf_truetype_outline(font, font_size, gid, &converted);
    memcpy(outline, &converted, sizeof(converted));
    return result;
}

void qw_pdf_glyph_outline_free(QwPdfGlyphOutline *outline) {
    QwfOutline converted;
    if (outline == NULL) {
        return;
    }
    memcpy(&converted, outline, sizeof(converted));
    qwf_outline_free(&converted);
    memset(outline, 0, sizeof(*outline));
}
