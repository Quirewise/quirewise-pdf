#include <stdio.h>

#include "font/pdf_font.h"

#ifndef QW_PDF_FONT_ASSET
#  define QW_PDF_FONT_ASSET "font.ttf"
#endif

int main(void) {
    const char *reason = NULL;
    QwPdfFont *font = qw_pdf_font_load_ex(QW_PDF_FONT_ASSET, &reason);
    int ascent = 0;
    int descent = 0;
    int cap_height = 0;
    if (font == NULL) {
        fprintf(stderr, "pdf_font_test: load failed: %s\n",
                reason != NULL ? reason : "unknown");
        return 1;
    }
    if (qw_pdf_font_gid(font, 'A') == 0 ||
        qw_pdf_font_advance(font, qw_pdf_font_gid(font, 'A')) == 0 ||
        !qw_pdf_font_metrics(font, &ascent, &descent, &cap_height)) {
        fprintf(stderr, "pdf_font_test: invalid metrics\n");
        qw_pdf_font_free(font);
        return 1;
    }
    qw_pdf_font_free(font);
    puts("pdf_font_test: ok");
    return 0;
}
