#ifndef QW_PDF_OBJECT_PRIVATE_H
#define QW_PDF_OBJECT_PRIVATE_H

#include "quirewise/pdf/internal/pdf_internal.h"

/* ---------------------------------------------------------------- model -- */

typedef struct QwPdfLexer {
    QwPdfDocument *document;
    size_t position;
    int depth;
} QwPdfLexer;

#if defined(__GNUC__) && !defined(_WIN32)
#define QW_PDF_LOCAL __attribute__((visibility("hidden")))
#else
#define QW_PDF_LOCAL
#endif
QW_PDF_LOCAL int qw_pdf_is_whitespace(uint8_t c);
QW_PDF_LOCAL int qw_pdf_is_regular(uint8_t c);
QW_PDF_LOCAL int qw_pdf_hex_value(uint8_t c);
QW_PDF_LOCAL void qw_pdf_skip_whitespace(QwPdfLexer *lexer);
QW_PDF_LOCAL int qw_pdf_match_keyword(QwPdfLexer *lexer, const char *keyword);
QW_PDF_LOCAL int qw_pdf_parse_integer(QwPdfLexer *lexer, long long *out);
QW_PDF_LOCAL QwPdfObj *qw_pdf_parse_value(QwPdfLexer *lexer, int depth);
QW_PDF_LOCAL int qw_pdf_ensure_objects(QwPdfDocument *document, size_t number);
QW_PDF_LOCAL int qw_pdf_ensure_xref(QwPdfDocument *document, size_t number);
QW_PDF_LOCAL int qw_pdf_parse_indirect(QwPdfDocument *document, size_t offset);
QW_PDF_LOCAL int qw_pdf_find_endstream(QwPdfDocument *document, size_t start,
                                 size_t *out_end);
QW_PDF_LOCAL QwPdfObj *qw_pdf_parse_xref_section(QwPdfDocument *document,
                                           size_t offset, int depth);
QW_PDF_LOCAL int qw_pdf_ensure_object(QwPdfDocument *document, size_t number);
QW_PDF_LOCAL int qw_pdf_load_one_object_stream(QwPdfDocument *document,
                                         size_t stream_number);

#endif
