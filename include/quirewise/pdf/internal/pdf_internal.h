#ifndef QUIREWISE_PDF_INTERNAL_H
#define QUIREWISE_PDF_INTERNAL_H

/*
 * Private PDF parser, writer and composition contracts (not installed).
 *
 * The read-side object model and extraction contract shared with
 * quirewise-pdf-view / quirewise-pdf-render / quirewise-pdf-raster is public
 * and lives in quirewise/pdf/pdf_model.h (included below and re-exported by
 * quirewise/pdf/pdf.h). Only package-internal parser/writer helpers remain
 * here.
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf_model.h"

#ifdef __cplusplus
extern "C" {
#endif

int qw_pdf_crypt_setup(QwPdfDocument *document, QwPdfObj *encrypt,
                       QwPdfObj *trailer, const char *password,
                       QwError *error, QwReport *report);
int qw_pdf_crypt_decrypt_tree(QwPdfDocument *document, QwPdfObj *object,
                              long long object_number, long long generation);
int qw_pdf_crypt_decrypt_buffer(QwPdfDocument *document,
                                long long object_number, long long generation,
                                uint8_t *data, size_t *size);

int qw_pdf_write(const QwProvider *provider, const QwDocument *document,
                 const QwWriteOptions *options, QwSink *sink,
                 QwReport *report);
int qw_pdf_open(QwSource *source, const QwLimits *limits, int repair_level,
                const char *password, QwArena *arena,
                QwPdfDocument **out_document, QwReport *report);

#ifdef QW_PDF_EDIT_ENABLED
/* Whole-document serializer over an already-open (possibly edited) document;
 * borrows the document and leaves it open for the caller. */
int qw_pdf_compose_write_document(QwPdfDocument *document, QwSink *sink,
                                  QwReport *report);
#endif

/* PostScript calculator function (FunctionType 4) evaluation. */
int qw_pdf_ps_evaluate(QwPdfDocument *document, QwPdfObj *function,
                       const double *inputs, size_t input_count,
                       double *outputs, size_t output_count);

int qw_pdf_stream_decode_buffer(QwPdfDocument *document, QwPdfObj *stream,
                                const uint8_t *raw, size_t raw_size,
                                QwBuffer *out, QwError *error);
int qw_pdf_stream_decode_partial_buffer(QwPdfDocument *document,
                                        QwPdfObj *stream, const uint8_t *raw,
                                        size_t raw_size, size_t filter_limit,
                                        QwBuffer *out, QwError *error);

/* Arena helpers shared by the parser. */
char *qw_pdf_arena_strndup(QwArena *arena, const char *text, size_t length);
QwPdfObj *qw_pdf_new_obj(QwArena *arena, QwPdfKind kind);
QwPdfObj *qw_pdf_new_null(QwArena *arena);

/* TrueType glyph advance in 1/1000 em units. */
uint16_t qw_pdf_glyph_advance_1000(const uint8_t *font, size_t font_size,
                                   uint32_t gid);

/* Reverse Adobe glyph-name lookup for a Unicode scalar ("uniXXXX" fallback). */
int qw_pdf_unicode_to_glyph_name(uint32_t codepoint, char *out,
                                 size_t capacity);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_INTERNAL_H */
