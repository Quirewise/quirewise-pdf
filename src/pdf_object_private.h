#ifndef QW_PDF_OBJECT_PRIVATE_H
#define QW_PDF_OBJECT_PRIVATE_H

/* Private PDF object-model, xref and page-assembly contracts. These are
 * translation-unit internals of the PDF package, not installed API. */

#include "quirewise/pdf/internal/pdf_internal.h"
#include "pdf_filter.h"

#if defined(__GNUC__) && !defined(_WIN32)
#define QW_PDF_LOCAL __attribute__((visibility("hidden")))
#else
#define QW_PDF_LOCAL
#endif

typedef struct QwPdfLexer {
    QwPdfDocument *document;
    size_t position;
    int depth;
} QwPdfLexer;

QW_PDF_LOCAL int qw_pdf_is_regular(uint8_t c);
QW_PDF_LOCAL void qw_pdf_skip_whitespace(QwPdfLexer *lexer);
QW_PDF_LOCAL int qw_pdf_match_keyword(QwPdfLexer *lexer, const char *keyword);
QW_PDF_LOCAL int qw_pdf_parse_integer(QwPdfLexer *lexer, long long *out);

QW_PDF_LOCAL int qw_pdf_ensure_objects(QwPdfDocument *document, size_t number);
QW_PDF_LOCAL int qw_pdf_ensure_xref(QwPdfDocument *document, size_t number);
QW_PDF_LOCAL int qw_pdf_ensure_object(QwPdfDocument *document, size_t number);
QW_PDF_LOCAL int qw_pdf_parse_indirect(QwPdfDocument *document, size_t offset);
QW_PDF_LOCAL QwPdfObj *qw_pdf_parse_xref_section(QwPdfDocument *document,
                                                 size_t offset, int depth);
QW_PDF_LOCAL int qw_pdf_load_xref_chain(QwPdfDocument *document, size_t offset);
QW_PDF_LOCAL int qw_pdf_load_object_streams(QwPdfDocument *document);
QW_PDF_LOCAL int qw_pdf_load_all_object_streams(QwPdfDocument *document);

QW_PDF_LOCAL int qw_pdf_collect_pages(QwPdfDocument *document, QwPdfObj *node,
                                      QwPdfObj *inherited_media,
                                      QwPdfObj *inherited_crop,
                                      QwPdfObj *inherited_resources,
                                      long long inherited_rotate, int depth);
QW_PDF_LOCAL int qw_pdf_rebuild_page_tree(QwPdfDocument *document);

#endif /* QW_PDF_OBJECT_PRIVATE_H */
