#ifndef QW_PDF_WRITE_PRIVATE_H
#define QW_PDF_WRITE_PRIVATE_H

/* Shared writer state and image-embedding entry points. Translation-unit
 * internals of the PDF writer, not installed API. */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/pdf/internal/pdf_internal.h"

#if defined(__GNUC__) && !defined(_WIN32)
#define QW_PDF_WRITE_LOCAL __attribute__((visibility("hidden")))
#else
#define QW_PDF_WRITE_LOCAL
#endif

typedef struct QwPdfWLink {
    double x0;
    double y0;
    double x1;
    double y1;
    char *uri;
} QwPdfWLink;

typedef struct QwPdfWPage {
    QwBuffer content;
    QwPdfWLink *links;
    size_t link_count;
    size_t *image_ids;
    size_t image_count;
    double width;  /* page box in points */
    double height;
} QwPdfWPage;

typedef struct QwPdfWImage {
    uint8_t *data;
    size_t size;
    unsigned width;
    unsigned height;
    int jpeg;       /* 1 = DCTDecode, 0 = raw RGB */
    int ccitt;      /* 1 = CCITTFaxDecode (1-bit image) */
    int jbig2;      /* 1 = JBIG2Decode (1-bit image) */
    int components; /* JPEG components: 1 gray, 3 RGB, 4 CMYK */
    int cmyk;       /* JPEG with four components (DeviceCMYK) */
    int bits;       /* 8 (default) or 16 (lossless PNG samples) */
} QwPdfWImage;

typedef struct QwPdfWriter {
    QwArena *arena;
    QwReport *report;
    QwPdfWPage *pages;
    size_t page_count;
    QwPdfWImage *images;
    size_t image_count;
    double cursor_x;
    double cursor_y;
    int warned_image;
    int warned_glyph;
    int pdfa;
} QwPdfWriter;


QW_PDF_WRITE_LOCAL long qw_pdfw_add_image(QwPdfWriter *writer,
                                          const QwImage *image);
QW_PDF_WRITE_LOCAL int qw_pdfw_page_add_image(QwPdfWPage *page, QwArena *arena,
                                              size_t image_id);

#endif /* QW_PDF_WRITE_PRIVATE_H */
