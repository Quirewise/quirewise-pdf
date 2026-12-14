#ifndef QW_PDF_FILTER_H
#define QW_PDF_FILTER_H

/* PDF stream filter codecs (7.4): ASCIIHex, ASCII85, LZW, RunLength and the
 * PNG predictor. These are translation-unit internals of the PDF parser, not
 * installed API. */

#include "quirewise/pdf/internal/pdf_internal.h"

#if defined(__GNUC__) && !defined(_WIN32)
#define QW_PDF_FILTER_LOCAL __attribute__((visibility("hidden")))
#else
#define QW_PDF_FILTER_LOCAL
#endif

QW_PDF_FILTER_LOCAL int qw_pdf_is_whitespace(uint8_t c);
QW_PDF_FILTER_LOCAL int qw_pdf_hex_value(uint8_t c);
QW_PDF_FILTER_LOCAL int qw_pdf_decode_asciihex(const uint8_t *data, size_t size,
                                               QwBuffer *out);
QW_PDF_FILTER_LOCAL int qw_pdf_decode_ascii85(const uint8_t *data, size_t size,
                                              QwBuffer *out);
QW_PDF_FILTER_LOCAL int qw_pdf_decode_lzw(const uint8_t *data, size_t size,
                                          int early_change, QwBuffer *out);
QW_PDF_FILTER_LOCAL int qw_pdf_decode_runlength(const uint8_t *data, size_t size,
                                                QwBuffer *out);
QW_PDF_FILTER_LOCAL int qw_pdf_apply_png_predictor(QwPdfDocument *document,
                                                   QwPdfObj *params,
                                                   QwBuffer *data, QwBuffer *out);

#endif /* QW_PDF_FILTER_H */
