#ifndef QW_PDF_WRITE_PRIVATE_H
#define QW_PDF_WRITE_PRIVATE_H

/* Shared writer state and image-embedding entry points. Translation-unit
 * internals of the PDF writer, not installed API. */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/pdf/internal/pdf_internal.h"
#include "font/pdf_font.h"

#if defined(QUIREWISE_PDF_USE_FONT) && defined(QUIREWISE_PDF_USE_SHAPING) && \
    defined(QUIREWISE_PDF_USE_LAYOUT)
#define QW_PDFW_FORWARD_SHAPING 1
#endif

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
    uint8_t *alpha; /* Straight opacity plane, same sample depth as data. */
    size_t alpha_size;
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

typedef struct QwPdfWBookmark {
    char *title;
    int level;
    size_t page_index;
} QwPdfWBookmark;

typedef struct QwPdfWriter {
    QwArena *arena;
    QwReport *report;
    QwPdfWPage *pages;
    size_t page_count;
    QwPdfWImage *images;
    size_t image_count;
    QwPdfWBookmark *bookmarks;
    size_t bookmark_count;
    double cursor_x;
    double cursor_y;
    int warned_image;
    int warned_glyph;
    int flow_columns;
    int pdfa;
    struct QwPdfWGlyphs *flow_glyphs;
    struct QwPdfWGlyphs *arabic_glyphs;
    int shaped, warned_positioning;
} QwPdfWriter;

typedef struct QwPdfWMapping {
    size_t index, count;
    const uint32_t *source;
    struct QwPdfWMapping *next;
} QwPdfWMapping;

typedef struct QwPdfWGlyphs {
    uint16_t *gids;
    unsigned int *codepoints;
    size_t count;
    size_t capacity;
    QwPdfWMapping *mappings;
} QwPdfWGlyphs;

extern const unsigned char qw_pdf_embedded_font_bytes[];
extern const unsigned long qw_pdf_embedded_font_size;
extern const unsigned char qw_pdf_cjk_font_bytes[];
extern const unsigned long qw_pdf_cjk_font_size;
extern const unsigned char qw_pdf_srgb_icc_bytes[];
extern const unsigned long qw_pdf_srgb_icc_size;
extern QwPdfFont *qw_pdfw_embedded_font;
extern QwPdfFont *qw_pdfw_arabic_font;
extern QwPdfFont *qw_pdfw_cjk_font;
extern QwPdfFontSubset *qw_pdfw_cjk_subset;


QW_PDF_WRITE_LOCAL long qw_pdfw_add_image(QwPdfWriter *writer,
                                          const QwImage *image);
QW_PDF_WRITE_LOCAL int qw_pdfw_page_add_image(QwPdfWPage *page, QwArena *arena,
                                              size_t image_id);
QW_PDF_WRITE_LOCAL long qw_pdfw_add_rgba_image(QwPdfWriter *writer,
                                               unsigned width,
                                               unsigned height,
                                               const uint8_t *rgba);


#define QW_PDFW_PAGE_WIDTH 595.0
#define QW_PDFW_PAGE_HEIGHT 842.0
#define QW_PDFW_MARGIN 72.0
#define QW_PDFW_MAX_PAGES 4096u

QW_PDF_WRITE_LOCAL int qw_pdfw_winansi(uint32_t code);
QW_PDF_WRITE_LOCAL int qw_pdfw_puts(QwBuffer *out, const char *text);
QW_PDF_WRITE_LOCAL int qw_pdfw_printf(QwBuffer *out, const char *format, ...);
QW_PDF_WRITE_LOCAL QwPdfFont *qw_pdfw_load_embedded_font(void);
QW_PDF_WRITE_LOCAL QwPdfFont *qw_pdfw_load_cjk_font(void);
QW_PDF_WRITE_LOCAL const char *qw_pdfw_font_basename(size_t index);
QW_PDF_WRITE_LOCAL void qw_pdfw_glyphs_free(QwPdfWGlyphs *glyphs);
QW_PDF_WRITE_LOCAL int qw_pdfw_flow_has_cjk(const QwFlowView *flow);
QW_PDF_WRITE_LOCAL void qw_pdfw_add_glyph(QwPdfWGlyphs *glyphs, uint16_t gid,
                                          uint32_t unicode);
QW_PDF_WRITE_LOCAL void qw_pdfw_collect_cjk_flow(const QwFlowView *flow,
                                                 QwPdfWGlyphs *glyphs);
QW_PDF_WRITE_LOCAL void qw_pdfw_collect_flow(const QwFlowView *flow,
                                             QwPdfWGlyphs *glyphs);
#ifdef QUIREWISE_PDF_USE_UNICODE_NORMALIZATION
QW_PDF_WRITE_LOCAL QwFlowView *qw_pdfw_normalize_flow(QwArena *arena,
                                                      const QwFlowView *flow);
#endif
QW_PDF_WRITE_LOCAL int qw_pdfw_string(QwBuffer *out, const char *text,
                                      int *lossy);
QW_PDF_WRITE_LOCAL int qw_pdfw_new_page(QwPdfWriter *writer);
#ifdef QUIREWISE_PDF_USE_LAYOUT
QW_PDF_WRITE_LOCAL int qw_pdfw_columns(QwPdfWriter *writer,
                                       const QwBlock *blocks, size_t count,
                                       double *y);
#endif
QW_PDF_WRITE_LOCAL int qw_pdfw_block(QwPdfWriter *writer,
                                     const QwBlock *blocks, size_t block_count,
                                     size_t index, double *y);

/* Positioned PDF dialect helpers shared with pdf_ir.c. */
QW_PDF_WRITE_LOCAL int qw_pdfw_document_write(
    QwPdfWriter *writer, const QwDocument *document, QwPdfFont *embedded_font,
    QwPdfFont *cjk_font, int have_subset,
    const QwPdfFontSubset *font_subset, int have_cjk_subset,
    const QwPdfFontSubset *cjk_subset, const QwPdfWGlyphs *cjk_glyphs,
    int pdfa, int pdfa_part, QwSink *sink);
QW_PDF_WRITE_LOCAL int qw_pdfw_positioned_text_check(
    const char *text, size_t size, int *out_use_cjk, uint32_t *out_bad);
QW_PDF_WRITE_LOCAL double qw_pdfw_positioned_text_width(const char *text,
                                                        size_t size,
                                                        double font_size);
QW_PDF_WRITE_LOCAL void qw_pdfw_collect_positioned_text(const char *text,
                                                        QwPdfWGlyphs *latin,
                                                        QwPdfWGlyphs *cjk);
QW_PDF_WRITE_LOCAL int qw_pdfw_draw_positioned_text(QwPdfWriter *writer,
                                                    double x,
                                                    double baseline_y,
                                                    const char *text,
                                                    size_t size,
                                                    double font_size);

#endif /* QW_PDF_WRITE_PRIVATE_H */
