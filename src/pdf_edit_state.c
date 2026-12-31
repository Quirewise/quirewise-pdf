/* M3 PDF-D1: editable parsed-PDF model with provenance, copy-on-write
 * single-draw grayscale and whole-document write-back. Compiled into
 * quirewise_pdf only when QUIREWISE_PDF_BUILD_EDIT=ON. */

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/ccitt/ccitt.h"
#include "quirewise/jpeg/jpeg.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/pdf_edit.h"
#include "quirewise/pdf/pdf_page_analysis.h"
#include "quirewise/pdf/internal/pdf_internal.h"
#include "pdf_page_scan_internal.h"
#include "pdf_edit_private.h"
#include "pdf_text_private.h"
#include "pdf_edit_internal.h"

/* ------------------------------------------------------------- lifecycle --- */

QwStatus qw_pdf_edit_open(const uint8_t *data, size_t size,
                          const QwLimits *limits, QwReport *report,
                          QwPdfEdit **out_edit) {
    QwArena *arena = NULL;
    QwSource source;
    QwLimits local;
    QwPdfDocument *document = NULL;
    QwPdfEdit *edit = NULL;
    QwStatus status;

    if (out_edit != NULL) {
        *out_edit = NULL;
    }
    if (data == NULL || size == 0u || out_edit == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "data, size and out_edit must be valid");
    }
    arena = qw_arena_create(8192);
    if (arena == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot allocate the editor arena");
    }
    if (limits != NULL) {
        local = *limits;
    } else {
        memset(&local, 0, sizeof(local));
        qw_limits_init(&local);
    }
    if (qw_source_memory(data, size, &source) != QW_STATUS_OK) {
        qw_arena_destroy(arena);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot create the memory source");
    }
    status = (QwStatus)qw_pdf_open(&source, &local, QW_REPAIR_NONE, NULL, arena,
                                   &document, report);
    qw_source_close(&source);
    if (status != QW_STATUS_OK || document == NULL) {
        if (status == QW_STATUS_ERR_SECURITY) {
            status = qw_pe_fail(report, QW_STATUS_ERR_SECURITY,
                                "pdf/edit_encrypted",
                                "encrypted PDFs are not supported by the "
                                "editor");
        } else if (status == QW_STATUS_OK) {
            status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                "pdf/edit_open_failed",
                                "the PDF could not be opened");
        } else if (report != NULL && !qw_report_failed(report)) {
            qw_pe_fail(report, status, "pdf/edit_open_failed",
                       "the PDF could not be opened");
        }
        qw_arena_destroy(arena);
        return status;
    }
    if (qw_pdf_is_encrypted(document)) {
        qw_pdf_close(document);
        qw_arena_destroy(arena);
        return qw_pe_fail(report, QW_STATUS_ERR_SECURITY, "pdf/edit_encrypted",
                          "encrypted PDFs are not supported by the editor");
    }
    edit = (QwPdfEdit *)qw_arena_zalloc(arena, sizeof(*edit), sizeof(void *));
    if (edit == NULL) {
        qw_pdf_close(document);
        qw_arena_destroy(arena);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot allocate the editor state");
    }
    edit->arena = arena;
    edit->document = document;
    edit->base_pdf = (uint8_t *)malloc(size);
    if (edit->base_pdf == NULL) {
        qw_pdf_close(document);
        qw_arena_destroy(arena);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot retain the base PDF for project save");
    }
    memcpy(edit->base_pdf, data, size);
    edit->base_size = size;
    status = qw_pe_rebuild(edit, report);
    if (status != QW_STATUS_OK) {
        free(edit->draws);
        free(edit->slots);
        qw_pe_journal_destroy(edit);
        qw_pdf_close(document);
        qw_arena_destroy(arena);
        return qw_pe_fail(report, status,
                          status == QW_STATUS_ERR_OUT_OF_MEMORY
                              ? "internal/out_of_memory"
                              : "pdf/edit_open_failed",
                          "cannot enumerate the document's direct image draws");
    }
    status = qw_pe_history_init(edit, report);
    if (status != QW_STATUS_OK) {
        free(edit->draws);
        free(edit->slots);
        qw_pe_history_destroy(edit);
        qw_pe_journal_destroy(edit);
        qw_pdf_close(document);
        qw_arena_destroy(arena);
        return qw_pe_fail(report, status,
                          status == QW_STATUS_ERR_OUT_OF_MEMORY
                              ? "internal/out_of_memory"
                              : "pdf/edit_open_failed",
                          "cannot initialize the editor revision history");
    }
    *out_edit = edit;
    return QW_STATUS_OK;
}

void qw_pdf_edit_close(QwPdfEdit *edit) {
    if (edit == NULL) {
        return;
    }
    free(edit->draws);
    free(edit->slots);
    qw_pe_history_destroy(edit);
    qw_pe_journal_destroy(edit);
    if (edit->document != NULL) {
        qw_pdf_close(edit->document);
    }
    if (edit->arena != NULL) {
        qw_arena_destroy(edit->arena);
    }
}

QwPdfDocument *qw_pe_edit_document(const QwPdfEdit *edit) {
    return edit != NULL ? edit->document : NULL;
}

size_t qw_pdf_edit_page_count(const QwPdfEdit *edit) {
    return edit != NULL && edit->document != NULL
               ? qw_pdf_page_count(edit->document)
               : 0u;
}

size_t qw_pdf_edit_draw_count(const QwPdfEdit *edit) {
    return edit != NULL ? edit->draw_count : 0u;
}

size_t qw_pdf_edit_page_draw_count(const QwPdfEdit *edit,
                                   size_t page_index) {
    size_t index;
    size_t count = 0u;
    if (edit == NULL) {
        return 0u;
    }
    for (index = 0u; index < edit->draw_count; index++) {
        if (edit->draws[index].page_index == page_index) {
            count++;
        }
    }
    return count;
}

QwStatus qw_pdf_edit_draw_at(const QwPdfEdit *edit, size_t index,
                             QwPdfEditDraw *out_draw) {
    QwPdfEdit *mutable_edit = (QwPdfEdit *)edit;
    if (edit == NULL || out_draw == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (qw_pe_ensure_draws(mutable_edit, NULL) != QW_STATUS_OK) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (index >= edit->draw_count) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_draw = edit->draws[index];
    return QW_STATUS_OK;
}

QwStatus qw_pdf_edit_find_draw(const QwPdfEdit *edit, uint64_t instance_id,
                               QwPdfEditDraw *out_draw) {
    QwPdfEdit *mutable_edit = (QwPdfEdit *)edit;
    size_t index;
    if (edit == NULL || out_draw == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (qw_pe_ensure_draws(mutable_edit, NULL) != QW_STATUS_OK) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    for (index = 0u; index < edit->draw_count; index++) {
        if (edit->draws[index].instance_id == instance_id) {
            *out_draw = edit->draws[index];
            return QW_STATUS_OK;
        }
    }
    return QW_STATUS_ERR_INVALID_ARGUMENT;
}

/* ---------------------------------------------------------- pixel access --- */

/* Expand a 1/2/4-bit DeviceGray image to its canonical 8-bit Gray view.
 * Rows are padded to byte boundaries and samples are packed MSB first; the
 * sample range 0..(2^bits-1) scales linearly onto 0..255 (exact for 1/2/4
 * bits).  The source stream is only read here, never modified. */
static QwStatus qw_pe_expand_packed_lowbit(QwPdfEdit *edit,
                                           const QwPeImageInfo *info,
                                           long long object_number,
                                           const uint8_t *raw,
                                           size_t raw_size,
                                           uint8_t **out_pixels,
                                           size_t *out_size,
                                           QwReport *report) {
    uint64_t row_bytes64;
    uint64_t expected_raw64;
    uint64_t pixel_count;
    size_t row_bytes;
    size_t expected_raw;
    size_t expected;
    uint8_t *copy;
    uint32_t y;
    uint32_t x;
    int bpc = info->source_bits;
    unsigned maxval;

    pixel_count = (uint64_t)info->width * (uint64_t)info->height;
    row_bytes64 = ((uint64_t)info->width * (uint64_t)bpc + 7u) / 8u;
    expected_raw64 = row_bytes64 * (uint64_t)info->height;
    if (bpc < 1 || bpc > 4 || pixel_count == 0u || row_bytes64 == 0u ||
        expected_raw64 > (uint64_t)SIZE_MAX ||
        pixel_count > (uint64_t)SIZE_MAX) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_decode_failed",
                          "low-bit DeviceGray image dimensions overflow the "
                          "packed sample size");
    }
    row_bytes = (size_t)row_bytes64;
    expected_raw = (size_t)expected_raw64;
    expected = (size_t)pixel_count;
    if (raw == NULL || raw_size != expected_raw) {
        char message[224];
        snprintf(message, sizeof(message),
                 "low-bit DeviceGray image object %lld holds %llu bytes, "
                 "expected %llu (%u x %u, %d bits per component)",
                 object_number, (unsigned long long)raw_size,
                 (unsigned long long)expected_raw, info->width, info->height,
                 bpc);
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_decode_failed", message);
    }
    copy = (uint8_t *)qw_arena_alloc(edit->arena, expected, 1);
    if (copy == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot retain expanded image samples");
    }
    maxval = (1u << (unsigned)bpc) - 1u;
    for (y = 0u; y < info->height; y++) {
        const uint8_t *row = raw + (size_t)y * row_bytes;
        uint8_t *dst = copy + (size_t)y * (size_t)info->width;
        for (x = 0u; x < info->width; x++) {
            unsigned bit = (unsigned)x * (unsigned)bpc;
            unsigned sample =
                ((unsigned)row[bit >> 3u] >>
                 (8u - (unsigned)bpc - (bit & 7u))) &
                maxval;
            dst[x] = (uint8_t)((sample * 255u + maxval / 2u) / maxval);
        }
    }
    *out_pixels = copy;
    *out_size = expected;
    return QW_STATUS_OK;
}

static QwStatus qw_pe_decode_lowbit_gray(QwPdfEdit *edit, QwPdfObj *image,
                                         const QwPeImageInfo *info,
                                         uint8_t **out_pixels,
                                         size_t *out_size,
                                         QwReport *report) {
    QwPdfDocument *document = edit->document;
    const uint8_t *raw = NULL;
    size_t raw_size = 0u;
    QwBuffer decoded;
    QwError error;
    QwStatus status;

    qw_buffer_init(&decoded);
    if (image->stream_offset == 0u && image->stream_decoded &&
        image->stream_data != NULL) {
        raw = image->stream_data;
        raw_size = image->stream_size;
    } else {
        qw_error_clear(&error);
        status = (QwStatus)qw_pdf_stream_decode(document, image, &decoded,
                                                &error);
        if (status != QW_STATUS_OK) {
            char message[320];
            snprintf(message, sizeof(message),
                     "low-bit DeviceGray image object %lld could not be "
                     "decoded to packed samples: %s%s%s",
                     image->object_number, qw_status_name(status),
                     error.code[0] != '\0' ? " (" : "",
                     error.code[0] != '\0' ? error.code : "");
            qw_buffer_free(&decoded);
            return qw_pe_fail(
                report,
                status == QW_STATUS_ERR_OUT_OF_MEMORY
                    ? QW_STATUS_ERR_OUT_OF_MEMORY
                    : QW_STATUS_ERR_FORMAT,
                status == QW_STATUS_ERR_OUT_OF_MEMORY
                    ? "internal/out_of_memory"
                    : "pdf/edit_decode_failed",
                message);
        }
        raw = decoded.data;
        raw_size = decoded.size;
    }
    status = qw_pe_expand_packed_lowbit(edit, info, image->object_number, raw,
                                        raw_size, out_pixels, out_size,
                                        report);
    qw_buffer_free(&decoded);
    return status;
}

/* Decode a 1-bit DeviceGray CCITTFaxDecode image (final filter stage, G4 or
 * G3 1D/2D) through the public quirewise-ccitt package, then present it as
 * the expanded 8-bit Gray view.  The codec emits packed rows with 1 = black
 * ink; the editor view maps ink to 0 and paper to 255 (matching the library's
 * IR CCITT decoder and common viewer practice, so /BlackIs1 does not flip the
 * view).  The 1-bit expansion reads sample bit 1 as white, so the codec bits
 * are complemented before expansion. */
static QwStatus qw_pe_decode_ccitt_gray(QwPdfEdit *edit, QwPdfObj *image,
                                        const QwPeImageInfo *info, int stages,
                                        uint8_t **out_pixels,
                                        size_t *out_size, QwReport *report) {
    QwPdfDocument *document = edit->document;
    const uint8_t *raw = NULL;
    size_t raw_size = 0u;
    QwBuffer payload;
    QwError error;
    const uint8_t *encoded = NULL;
    size_t encoded_size = 0u;
    uint8_t *packed;
    size_t stride;
    size_t packed_size;
    uint64_t packed_size64;
    size_t i;
    QwStatus status;
    const char *group;

    qw_buffer_init(&payload);
    if (image->stream_offset == 0u && image->stream_decoded &&
        image->stream_data != NULL) {
        raw = image->stream_data;
        raw_size = image->stream_size;
    } else {
        raw = qw_pdf_stream_raw(document, image, &raw_size);
    }
    if (raw == NULL || raw_size == 0u) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_decode_failed",
                          "the CCITTFaxDecode payload is not available");
    }
    if (stages > 1) {
        qw_error_clear(&error);
        if (qw_pdf_stream_decode_partial_buffer(
                document, image, raw, raw_size, (size_t)(stages - 1),
                &payload, &error) != QW_STATUS_OK ||
            payload.size == 0u) {
            qw_buffer_free(&payload);
            return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                              "pdf/edit_decode_failed",
                              "the filters wrapping CCITTFaxDecode could not "
                              "be decoded");
        }
        encoded = payload.data;
        encoded_size = payload.size;
    } else {
        encoded = raw;
        encoded_size = raw_size;
    }
    stride = qwccitt_row_bytes(info->width);
    packed_size64 = (uint64_t)stride * (uint64_t)info->height;
    if (stride == 0u || packed_size64 > (uint64_t)SIZE_MAX) {
        qw_buffer_free(&payload);
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_decode_failed",
                          "CCITT image dimensions overflow the packed row "
                          "size");
    }
    packed_size = (size_t)packed_size64;
    packed = (uint8_t *)malloc(packed_size != 0u ? packed_size : 1u);
    if (packed == NULL) {
        qw_buffer_free(&payload);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot allocate CCITT image rows");
    }
    if (info->ccitt_k < 0) {
        group = "Group 4";
        status = qwccitt_g4_decode(encoded, encoded_size, info->width,
                                   info->height, packed, packed_size);
    } else if (info->ccitt_k == 0) {
        group = "Group 3 one-dimensional";
        status = qwccitt_g3_1d_decode(encoded, encoded_size, info->width,
                                      info->height, packed, packed_size);
    } else {
        group = "Group 3 two-dimensional";
        status = qwccitt_g3_2d_decode(encoded, encoded_size, info->width,
                                      info->height, packed, packed_size);
    }
    if (status != QW_STATUS_OK) {
        free(packed);
        qw_buffer_free(&payload);
        {
            char message[160];
            snprintf(message, sizeof(message),
                     "the CCITT %s image payload could not be decoded",
                     group);
            return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                              "pdf/edit_decode_failed", message);
        }
    }
    for (i = 0u; i < packed_size; i++) {
        packed[i] = (uint8_t)(~packed[i]);
    }
    status = qw_pe_expand_packed_lowbit(edit, info, image->object_number,
                                        packed, packed_size, out_pixels,
                                        out_size, report);
    free(packed);
    qw_buffer_free(&payload);
    return status;
}

QwStatus qw_pe_decode_draw_pixels(QwPdfEdit *edit,
                                         const QwPdfEditDraw *draw,
                                         uint8_t **out_pixels,
                                         size_t *out_size,
                                         QwReport *report) {
    QwPdfDocument *document = edit->document;
    QwPdfObj *image = qw_pe_object(document, draw->image_object);
    QwPeImageInfo info;
    QwBuffer decoded;
    QwError error;
    uint64_t pixel_count;
    size_t expected;
    uint8_t *copy;
    QwStatus status;

    *out_pixels = NULL;
    *out_size = 0u;
    qw_pe_describe_image(document, image, &info);
    if (image == NULL || image->kind != QW_PDF_STREAM || !info.editable) {
        char message[256];
        snprintf(message, sizeof(message),
                 "draw %llu image object %lld is not editable: %s",
                 (unsigned long long)draw->instance_id, draw->image_object,
                 info.reason != NULL ? info.reason
                                     : "unsupported image kind");
        return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/edit_image_unsupported", message);
    }
    pixel_count = (uint64_t)info.width * (uint64_t)info.height;
    if (pixel_count == 0u ||
        pixel_count > (uint64_t)SIZE_MAX / (uint64_t)info.components) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_image_unsupported",
                          "image dimensions overflow the editable sample "
                          "size");
    }
    expected = (size_t)pixel_count * (size_t)info.components;
    if (info.ccitt) {
        int ccitt_stages = 0;
        if (!qw_pe_ccitt_chain(document, image, &ccitt_stages)) {
            ccitt_stages = 1;
        }
        return qw_pe_decode_ccitt_gray(edit, image, &info, ccitt_stages,
                                       out_pixels, out_size, report);
    }
    if (info.indexed) {
        return qw_pe_decode_indexed_rgb(edit, image, &info, out_pixels,
                                        out_size, report);
    }
    if (info.lowbit_gray) {
        return qw_pe_decode_lowbit_gray(edit, image, &info, out_pixels,
                                        out_size, report);
    }
    {
        int jpeg_stages = 0;
        if (qw_pe_image_jpeg_chain(document, image, &jpeg_stages)) {
            const uint8_t *raw = NULL;
            size_t raw_size = 0u;
            const uint8_t *jpeg_data;
            size_t jpeg_size;
            QwBuffer payload;
            QwError jpeg_error;
            QwJpegImage decoded_jpeg;
            QwStatus jpeg_status;
            if (image->stream_offset == 0u && image->stream_decoded &&
                image->stream_data != NULL) {
                raw = image->stream_data;
                raw_size = image->stream_size;
            } else {
                raw = qw_pdf_stream_raw(document, image, &raw_size);
            }
            if (raw == NULL || raw_size == 0u) {
                return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                  "pdf/edit_decode_failed",
                                  "the DCT/JPEG image payload is not "
                                  "available");
            }
            qw_buffer_init(&payload);
            if (jpeg_stages > 1) {
                qw_error_clear(&jpeg_error);
                if (qw_pdf_stream_decode_partial_buffer(
                        document, image, raw, raw_size,
                        (size_t)(jpeg_stages - 1), &payload,
                        &jpeg_error) != QW_STATUS_OK ||
                    payload.size == 0u) {
                    qw_buffer_free(&payload);
                    return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                      "pdf/edit_decode_failed",
                                      "the filters wrapping the DCT/JPEG "
                                      "image could not be decoded");
                }
                jpeg_data = payload.data;
                jpeg_size = payload.size;
            } else {
                jpeg_data = raw;
                jpeg_size = raw_size;
            }
            memset(&decoded_jpeg, 0, sizeof(decoded_jpeg));
            jpeg_status =
                qwjpeg_decode_image(jpeg_data, jpeg_size, &decoded_jpeg);
            qw_buffer_free(&payload);
            if (jpeg_status != QW_STATUS_OK) {
                return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                  "pdf/edit_decode_failed",
                                  "the DCT/JPEG image payload could not be "
                                  "decoded by the JPEG decoder");
            }
            if (decoded_jpeg.width != info.width ||
                decoded_jpeg.height != info.height ||
                decoded_jpeg.channels != info.components ||
                decoded_jpeg.size != expected ||
                decoded_jpeg.pixels == NULL) {
                qwjpeg_image_free(&decoded_jpeg);
                return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                  "pdf/edit_decode_failed",
                                  "decoded JPEG dimensions/channels do not "
                                  "match the image dictionary");
            }
            copy = (uint8_t *)qw_arena_alloc(edit->arena, expected, 1);
            if (copy == NULL) {
                qwjpeg_image_free(&decoded_jpeg);
                return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                  "internal/out_of_memory",
                                  "cannot retain decoded image samples");
            }
            memcpy(copy, decoded_jpeg.pixels, expected);
            qwjpeg_image_free(&decoded_jpeg);
            *out_pixels = copy;
            *out_size = expected;
            return QW_STATUS_OK;
        }
    }
    if (image->stream_offset == 0u && image->stream_decoded &&
        image->stream_data != NULL) {
        if (image->stream_size != expected) {
            char message[224];
            snprintf(message, sizeof(message),
                     "in-memory image object %lld holds %llu bytes, expected "
                     "%llu (%u x %u x %d)",
                     draw->image_object,
                     (unsigned long long)image->stream_size,
                     (unsigned long long)expected, info.width, info.height,
                     info.components);
            return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                              "pdf/edit_decode_failed", message);
        }
        copy = (uint8_t *)qw_arena_alloc(edit->arena, expected, 1);
        if (copy == NULL) {
            return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot retain decoded image samples");
        }
        memcpy(copy, image->stream_data, expected);
        *out_pixels = copy;
        *out_size = expected;
        return QW_STATUS_OK;
    }
    qw_buffer_init(&decoded);
    qw_error_clear(&error);
    status = (QwStatus)qw_pdf_stream_decode(document, image, &decoded,
                                            &error);
    if (status != QW_STATUS_OK) {
        char message[320];
        snprintf(message, sizeof(message),
                 "image object %lld could not be decoded to samples: %s%s%s",
                 draw->image_object, qw_status_name(status),
                 error.code[0] != '\0' ? " (" : "",
                 error.code[0] != '\0' ? error.code : "");
        qw_buffer_free(&decoded);
        return qw_pe_fail(report,
                          status == QW_STATUS_ERR_OUT_OF_MEMORY
                              ? QW_STATUS_ERR_OUT_OF_MEMORY
                              : QW_STATUS_ERR_FORMAT,
                          status == QW_STATUS_ERR_OUT_OF_MEMORY
                              ? "internal/out_of_memory"
                              : "pdf/edit_decode_failed",
                          message);
    }
    if (decoded.size != expected) {
        char message[224];
        snprintf(message, sizeof(message),
                 "image object %lld decoded to %llu bytes, expected %llu "
                 "(%u x %u x %d)",
                 draw->image_object, (unsigned long long)decoded.size,
                 (unsigned long long)expected, info.width, info.height,
                 info.components);
        qw_buffer_free(&decoded);
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_decode_failed", message);
    }
    copy = (uint8_t *)qw_arena_alloc(edit->arena, expected, 1);
    if (copy == NULL) {
        qw_buffer_free(&decoded);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot retain decoded image samples");
    }
    memcpy(copy, decoded.data, expected);
    qw_buffer_free(&decoded);
    *out_pixels = copy;
    *out_size = expected;
    return QW_STATUS_OK;
}

QwStatus qw_pdf_edit_read_pixels(const QwPdfEdit *edit, uint64_t instance_id,
                                 const uint8_t **out_pixels,
                                 size_t *out_pixel_size, QwReport *report) {
    QwPdfEditDraw draw;
    uint8_t *pixels = NULL;
    size_t pixel_size = 0u;
    QwStatus status;
    if (out_pixels != NULL) {
        *out_pixels = NULL;
    }
    if (out_pixel_size != NULL) {
        *out_pixel_size = 0u;
    }
    if (edit == NULL || out_pixels == NULL || out_pixel_size == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "edit and output pointers must be non-NULL");
    }
    status = qw_pdf_edit_find_draw(edit, instance_id, &draw);
    if (status != QW_STATUS_OK) {
        char message[160];
        snprintf(message, sizeof(message),
                 "draw instance id %llu was not found",
                 (unsigned long long)instance_id);
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_not_found", message);
    }
    status = qw_pe_decode_draw_pixels((QwPdfEdit *)edit, &draw, &pixels,
                                      &pixel_size, report);
    if (status != QW_STATUS_OK) {
        return status;
    }
    *out_pixels = pixels;
    *out_pixel_size = pixel_size;
    return QW_STATUS_OK;
}

/* -------------------------------------------------------------- editing --- */

/*
 * Choose a fresh resource name of EXACTLY desired_length decoded characters
 * (so replaying the token as `/<name>` keeps the same byte length). Callers
 * pass desired_length = token_size - 1; therefore image COW never shifts later
 * content bytes or text-source offsets. There is deliberately no fallback to
 * a different-length name: if no fresh same-length candidate exists (or the
 * token is too long), the caller rejects the edit before any mutation with
 * pdf/edit_resource_name_unavailable.
 *
 * Candidates are deterministic base-62 strings from the regular-character
 * alphabet A-Za-z0-9: one-character names enumerate all 62 characters, short
 * lengths enumerate the full space, and longer lengths enumerate up to
 * 1,000,000 candidates while scanning the existing XObject dictionary.
 */
int qw_pe_choose_resource_name(const QwPdfDict *xobjects,
                                      size_t desired_length, char *out,
                                      size_t capacity) {
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    size_t candidate_count = 1u;
    size_t i;
    size_t n;
    char candidate[192];
    if (xobjects == NULL || out == NULL || desired_length < 1u ||
        desired_length > 159u || desired_length + 1u > capacity ||
        desired_length + 1u > sizeof(candidate)) {
        return 0;
    }
    for (i = 0u; i < desired_length; i++) {
        if (candidate_count > 1000000u / 62u) {
            candidate_count = 1000000u;
            break;
        }
        candidate_count *= 62u;
    }
    for (n = 0u; n < candidate_count; n++) {
        size_t value = n;
        size_t position;
        for (position = desired_length; position > 0u; position--) {
            candidate[position - 1u] = alphabet[value % 62u];
            value /= 62u;
        }
        candidate[desired_length] = '\0';
        if (qw_pe_dict_find(xobjects, candidate) < 0) {
            strcpy(out, candidate);
            return 1;
        }
    }
    return 0;
}

QwStatus qw_pe_refresh_page_content(QwPdfEdit *edit, QwPdfPage *page) {
    QwPdfDocument *document = edit->document;
    QwPdfObj **streams = NULL;
    size_t count = 0u;
    long long container = 0;
    int supported = 0;
    QwBuffer fresh;
    size_t index;
    QwStatus status;
    status = qw_pe_resolve_contents(document, page->dict, &streams, &count,
                                    &container, &supported);
    if (status != QW_STATUS_OK) {
        return status;
    }
    if (!supported) {
        free(streams);
        return QW_STATUS_ERR_FORMAT;
    }
    qw_buffer_init(&fresh);
    for (index = 0u; index < count; index++) {
        QwBuffer decoded;
        int ok;
        qw_buffer_init(&decoded);
        ok = qw_pe_read_stream_decoded(document, streams[index], &decoded);
        if (ok && decoded.size > 0u) {
            status = qw_buffer_append(&fresh, decoded.data, decoded.size);
        } else {
            status = ok ? QW_STATUS_OK : QW_STATUS_ERR_FORMAT;
        }
        qw_buffer_free(&decoded);
        if (status != QW_STATUS_OK) {
            qw_buffer_free(&fresh);
            free(streams);
            return status;
        }
        status = qw_buffer_append_byte(&fresh, '\n');
        if (status != QW_STATUS_OK) {
            qw_buffer_free(&fresh);
            free(streams);
            return status;
        }
    }
    free(streams);
    qw_buffer_free(&page->content);
    page->content = fresh;
    return QW_STATUS_OK;
}

/* --------------------------------------------------- history checkpoints --- */


void qw_pe_revision_clear(QwPeRevision *revision) {
    size_t index;
    if (revision == NULL) {
        return;
    }
    if (revision->pages != NULL) {
        for (index = 0u; index < revision->page_count; index++) {
            qw_buffer_free(&revision->pages[index].content);
        }
        free(revision->pages);
    }
    free(revision->slots);
    memset(revision, 0, sizeof(*revision));
}

void qw_pe_history_destroy(QwPdfEdit *edit) {
    size_t index;
    if (edit == NULL) {
        return;
    }
    if (edit->history.states != NULL) {
        for (index = 0u; index < edit->history.count; index++) {
            qw_pe_revision_clear(&edit->history.states[index]);
        }
        free(edit->history.states);
    }
    memset(&edit->history, 0, sizeof(edit->history));
}

/* Capture all pages' current mutable state; prepared page replacements (if
 * any) supply the post-operation dict/resources/content for those pages while
 * all other pages are copied from the live document. Pure read of the doc. */
QwStatus qw_pe_capture_state(QwPdfEdit *edit, QwPeRevision *out,
                                    uint64_t revision,
                                    const QwPePreparedPage *prepared,
                                    size_t prepared_count) {
    size_t page_count = qw_pdf_page_count(edit->document);
    size_t page_index;
    size_t p;
    memset(out, 0, sizeof(*out));
    out->page_count = page_count;
    out->revision = revision;
    if (page_count == 0u) {
        goto capture_slots;
    }
    out->pages = (QwPePageState *)calloc(page_count, sizeof(QwPePageState));
    if (out->pages == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    for (page_index = 0u; page_index < page_count; page_index++) {
        const QwPdfPage *page = &edit->document->pages[page_index];
        const QwPePreparedPage *replacement = NULL;
        const uint8_t *content = NULL;
        size_t content_size = 0u;
        for (p = 0u; p < prepared_count; p++) {
            if (prepared[p].page_index == page_index) {
                replacement = &prepared[p];
                break;
            }
        }
        out->pages[page_index].dict =
            replacement != NULL ? replacement->dict : page->dict;
        out->pages[page_index].resources =
            replacement != NULL ? replacement->resources : page->resources;
        out->pages[page_index].rotate =
            replacement != NULL ? replacement->rotate : page->rotate;
        qw_buffer_init(&out->pages[page_index].content);
        if (replacement != NULL) {
            content = replacement->content.data;
            content_size = replacement->content.size;
        } else {
            content = page->content.data;
            content_size = page->content.size;
        }
        if (content_size != 0u &&
            qw_buffer_append(&out->pages[page_index].content, content,
                             content_size) != QW_STATUS_OK) {
            qw_pe_revision_clear(out);
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
    }
    /* Fall through to capture the stable slot registry. */
capture_slots:
    if (edit->slot_count != 0u) {
        out->slots = (QwPeDrawSlot *)malloc(edit->slot_count *
                                            sizeof(QwPeDrawSlot));
        if (out->slots == NULL) {
            qw_pe_revision_clear(out);
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        memcpy(out->slots, edit->slots,
               edit->slot_count * sizeof(QwPeDrawSlot));
        out->slot_count = edit->slot_count;
    }
    return QW_STATUS_OK;
}

QwStatus qw_pe_history_reserve(QwPdfEdit *edit, size_t needed) {
    size_t capacity;
    QwPeRevision *grown;
    if (needed <= edit->history.capacity) {
        return QW_STATUS_OK;
    }
    capacity = edit->history.capacity != 0u ? edit->history.capacity : 8u;
    while (capacity < needed) {
        capacity *= 2u;
    }
    grown = (QwPeRevision *)realloc(edit->history.states,
                                    capacity * sizeof(QwPeRevision));
    if (grown == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    edit->history.states = grown;
    edit->history.capacity = capacity;
    return QW_STATUS_OK;
}

QwStatus qw_pe_history_init(QwPdfEdit *edit, QwReport *report) {
    QwStatus status;
    QwPeRevision initial;
    (void)report;
    memset(&edit->history, 0, sizeof(edit->history));
    edit->history.limit = QW_PDF_EDIT_HISTORY_DEFAULT_LIMIT;
    edit->history.next_revision = 1u;
    status = qw_pe_capture_state(edit, &initial, 0u, NULL, 0u);
    if (status != QW_STATUS_OK) {
        return status;
    }
    status = qw_pe_history_reserve(edit, 1u);
    if (status != QW_STATUS_OK) {
        qw_pe_revision_clear(&initial);
        return status;
    }
    edit->history.states[0] = initial;
    edit->history.count = 1u;
    edit->history.current = 0u;
    return QW_STATUS_OK;
}

/* Append an already-captured post-state (ownership transferred) after the
 * current state, discard any redo branch, and reclaim oldest states to obey
 * the bound. Must be called only after history capacity was reserved; this
 * function cannot fail. */
void qw_pe_history_push_prepared(QwPdfEdit *edit, QwPeRevision *post,
                                        QwReport *report) {
    QwPeHistory *history = &edit->history;
    size_t index;
    size_t removed_redo = 0u;
    int truncated = 0;
    for (index = history->current + 1u; index < history->count; index++) {
        qw_pe_revision_clear(&history->states[index]);
        removed_redo++;
    }
    history->count = history->current + 1u;
    history->cleared_redo_count += removed_redo;
    history->states[history->count] = *post;
    memset(post, 0, sizeof(*post));
    history->count++;
    history->current = history->count - 1u;
    history->next_revision = history->states[history->current].revision + 1u;
    while (history->count > history->limit + 1u) {
        qw_pe_revision_clear(&history->states[0]);
        if (history->count > 1u) {
            memmove(&history->states[0], &history->states[1],
                    (history->count - 1u) * sizeof(QwPeRevision));
        }
        history->count--;
        if (history->current > 0u) {
            history->current--;
        }
        history->dropped_state_count++;
        truncated = 1;
    }
    if (truncated && report != NULL) {
        (void)qw_report_add_warning(
            report, QW_PDF_EDIT_HISTORY_TRUNCATED_WARNING,
            "history bound reached; the oldest revision state was reclaimed",
            NULL);
    }
}

QwStatus qw_pe_commit_page_replacements(
    QwPdfEdit *edit, const QwPePageReplacement *replacements,
    size_t replacement_count, QwPeObjectBatch *batch, QwReport *report) {
    QwPePreparedPage *prepared = NULL;
    QwPeRevision post;
    QwStatus status = QW_STATUS_OK;
    size_t page_count;
    size_t index;
    size_t other;

    if (edit == NULL || replacements == NULL || replacement_count == 0u) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "a non-empty page replacement list is required");
    }
    memset(&post, 0, sizeof(post));
    page_count = qw_pdf_page_count(edit->document);
    for (index = 0u; index < replacement_count; index++) {
        if (replacements[index].page_index >= page_count ||
            replacements[index].dict == NULL ||
            replacements[index].resources == NULL) {
            return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                              "pdf/edit_invalid_argument",
                              "invalid page replacement");
        }
        for (other = 0u; other < index; other++) {
            if (replacements[other].page_index ==
                replacements[index].page_index) {
                return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                                  "pdf/edit_invalid_argument",
                                  "duplicate page replacement");
            }
        }
    }
    prepared = (QwPePreparedPage *)calloc(replacement_count,
                                          sizeof(QwPePreparedPage));
    if (prepared == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot prepare edited page state");
    }
    /* Decode each replacement page's new content before touching the live
     * document, so a failure here leaves every page and the history intact. */
    for (index = 0u; index < replacement_count; index++) {
        QwPdfPage temporary;
        memset(&temporary, 0, sizeof(temporary));
        temporary.dict = replacements[index].dict;
        temporary.resources = replacements[index].resources;
        status = qw_pe_refresh_page_content(edit, &temporary);
        if (status != QW_STATUS_OK) {
            for (other = 0u; other < index; other++) {
                qw_buffer_free(&prepared[other].content);
            }
            free(prepared);
            return qw_pe_fail(
                report,
                status == QW_STATUS_ERR_OUT_OF_MEMORY
                    ? QW_STATUS_ERR_OUT_OF_MEMORY
                    : QW_STATUS_ERR_FORMAT,
                status == QW_STATUS_ERR_OUT_OF_MEMORY
                    ? "internal/out_of_memory"
                    : "pdf/edit_content_unsupported",
                "cannot decode the replacement page content");
        }
        prepared[index].page_index = replacements[index].page_index;
        prepared[index].dict = replacements[index].dict;
        prepared[index].resources = replacements[index].resources;
        prepared[index].content = temporary.content;
        {
            QwPdfObj *rotate_obj = qw_pdf_dict_get(
                edit->document, replacements[index].dict, "Rotate");
            prepared[index].rotate =
                edit->document->pages[replacements[index].page_index].rotate;
            if (rotate_obj != NULL) {
                prepared[index].rotate = (int)qw_pdf_obj_int(
                    edit->document, rotate_obj, prepared[index].rotate);
            }
        }
    }
    status = qw_pe_capture_state(edit, &post, edit->history.next_revision,
                                 prepared, replacement_count);
    if (status != QW_STATUS_OK) {
        for (index = 0u; index < replacement_count; index++) {
            qw_buffer_free(&prepared[index].content);
        }
        free(prepared);
        return qw_pe_fail(report, status, "internal/out_of_memory",
                          "cannot retain the post-edit revision state");
    }
    status = qw_pe_history_reserve(edit, edit->history.current + 2u);
    if (status != QW_STATUS_OK) {
        qw_pe_revision_clear(&post);
        for (index = 0u; index < replacement_count; index++) {
            qw_buffer_free(&prepared[index].content);
        }
        free(prepared);
        return qw_pe_fail(report, status, "internal/out_of_memory",
                          "cannot grow the revision history");
    }
    if (batch != NULL && batch->count != 0u) {
        size_t object_index;
        status = qw_pe_reserve_object_capacity(edit, batch->count, report);
        if (status != QW_STATUS_OK) {
            qw_pe_revision_clear(&post);
            for (index = 0u; index < replacement_count; index++) {
                qw_buffer_free(&prepared[index].content);
            }
            free(prepared);
            return status;
        }
        for (object_index = 0u; object_index < batch->count; object_index++) {
            int registered =
                qw_pe_register_object(edit, batch->objects[object_index]);
            if (registered != QW_STATUS_OK) {
                /* Capacity was reserved, so this should be unreachable. */
                qw_pe_revision_clear(&post);
                for (index = 0u; index < replacement_count; index++) {
                    qw_buffer_free(&prepared[index].content);
                }
                free(prepared);
                return qw_pe_fail(
                    report, (QwStatus)registered,
                    registered == QW_STATUS_ERR_OUT_OF_MEMORY
                        ? "internal/out_of_memory"
                        : "pdf/edit_write_failed",
                    "cannot register a committed new PDF object");
            }
        }
    }
    /* Commit: no allocation or external call can fail from here on. */
    for (index = 0u; index < replacement_count; index++) {
        QwPdfPage *page =
            &edit->document->pages[prepared[index].page_index];
        qw_buffer_free(&page->content);
        page->content = prepared[index].content;
        memset(&prepared[index].content, 0, sizeof(prepared[index].content));
        page->dict = prepared[index].dict;
        page->resources = prepared[index].resources;
        page->rotate = prepared[index].rotate;
    }
    free(prepared);
    qw_pe_history_push_prepared(edit, &post, report);
    edit->draws_valid = 0;
    status = qw_pe_rebuild(edit, report);
    if (status != QW_STATUS_OK) {
        /* Mutation and history are committed; enumeration retries lazily. */
        edit->draws_valid = 0;
    }
    return QW_STATUS_OK;
}

QwStatus qw_pe_apply_history_state(QwPdfEdit *edit,
                                          size_t target_index,
                                          QwReport *report) {
    QwPeHistory *history = &edit->history;
    QwPeRevision *state;
    QwBuffer *copies = NULL;
    QwPeDrawSlot *slot_copy = NULL;
    size_t page_count;
    size_t index;
    QwStatus status;
    if (target_index >= history->count) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "history target index is out of range");
    }
    state = &history->states[target_index];
    page_count = qw_pdf_page_count(edit->document);
    if (state->page_count != page_count) {
        return qw_pe_fail(report, QW_STATUS_ERR_INTERNAL,
                          "pdf/edit_invalid_argument",
                          "history page count does not match the document");
    }
    if (state->slot_count != 0u) {
        slot_copy = (QwPeDrawSlot *)malloc(state->slot_count *
                                           sizeof(QwPeDrawSlot));
        if (slot_copy == NULL) {
            return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot copy restored stable draw slots");
        }
        memcpy(slot_copy, state->slots,
               state->slot_count * sizeof(QwPeDrawSlot));
    }
    if (page_count != 0u) {
        copies = (QwBuffer *)calloc(page_count, sizeof(QwBuffer));
        if (copies == NULL) {
            return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot allocate restored page contents");
        }
    }
    for (index = 0u; index < page_count; index++) {
        qw_buffer_init(&copies[index]);
        if (state->pages[index].content.size != 0u &&
            qw_buffer_append(&copies[index], state->pages[index].content.data,
                             state->pages[index].content.size) !=
                QW_STATUS_OK) {
            size_t clean;
            for (clean = 0u; clean < page_count; clean++) {
                qw_buffer_free(&copies[clean]);
            }
            free(copies);
            free(slot_copy);
            return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot copy restored page contents");
        }
    }
    /* Commit: swap in fully prepared buffers; no later step can fail. */
    for (index = 0u; index < page_count; index++) {
        QwPdfPage *page = &edit->document->pages[index];
        qw_buffer_free(&page->content);
        page->content = copies[index];
        page->dict = state->pages[index].dict;
        page->resources = state->pages[index].resources;
        page->rotate = state->pages[index].rotate;
        qw_pe_refresh_page_boxes(edit, index);
    }
    free(copies);
    free(edit->slots);
    edit->slots = slot_copy;
    edit->slot_count = state->slot_count;
    edit->slot_capacity = state->slot_count;
    edit->slots_initialized = state->slot_count != 0u ? 1 : 0;
    slot_copy = NULL;
    history->current = target_index;
    edit->draws_valid = 0;
    status = qw_pe_rebuild(edit, report);
    if (status != QW_STATUS_OK) {
        edit->draws_valid = 0;
    }
    return QW_STATUS_OK;
}

/* ------------------------------------------------------ history public API --- */

int qw_pdf_edit_can_undo(const QwPdfEdit *edit) {
    return edit != NULL && edit->history.current > 0u;
}

int qw_pdf_edit_can_redo(const QwPdfEdit *edit) {
    return edit != NULL &&
           edit->history.current + 1u < edit->history.count;
}

QwStatus qw_pdf_edit_history_info(const QwPdfEdit *edit,
                                  QwPdfEditHistoryInfo *out_info) {
    if (edit == NULL || out_info == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    memset(out_info, 0, sizeof(*out_info));
    out_info->history_limit = edit->history.limit;
    out_info->undo_depth = edit->history.current;
    out_info->redo_depth =
        edit->history.count - 1u - edit->history.current;
    out_info->state_count = edit->history.count;
    out_info->revision = edit->history.states[edit->history.current].revision;
    out_info->next_revision = edit->history.next_revision;
    out_info->dropped_state_count = edit->history.dropped_state_count;
    out_info->cleared_redo_count = edit->history.cleared_redo_count;
    return QW_STATUS_OK;
}

QwStatus qw_pdf_edit_undo(QwPdfEdit *edit, QwReport *report) {
    QwStatus status;
    if (edit == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument", "edit must be non-NULL");
    }
    if (edit->history.current == 0u) {
        return qw_pe_fail(report, QW_STATUS_ERR_EMPTY,
                          QW_PDF_EDIT_HISTORY_EMPTY_ERROR,
                          "there is no earlier revision to undo");
    }
    status = qw_pe_journal_reserve(edit, edit->event_count + 1u, report);
    if (status != QW_STATUS_OK) {
        return status;
    }
    status = qw_pe_apply_history_state(edit, edit->history.current - 1u,
                                       report);
    if (status == QW_STATUS_OK) {
        qw_pe_journal_append_simple(edit, QW_PE_EVENT_UNDO, 0u, 0u);
    }
    return status;
}

QwStatus qw_pdf_edit_redo(QwPdfEdit *edit, QwReport *report) {
    QwStatus status;
    if (edit == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument", "edit must be non-NULL");
    }
    if (edit->history.current + 1u >= edit->history.count) {
        return qw_pe_fail(report, QW_STATUS_ERR_EMPTY,
                          QW_PDF_EDIT_HISTORY_EMPTY_ERROR,
                          "there is no later revision to redo");
    }
    status = qw_pe_journal_reserve(edit, edit->event_count + 1u, report);
    if (status != QW_STATUS_OK) {
        return status;
    }
    status = qw_pe_apply_history_state(edit, edit->history.current + 1u,
                                       report);
    if (status == QW_STATUS_OK) {
        qw_pe_journal_append_simple(edit, QW_PE_EVENT_REDO, 0u, 0u);
    }
    return status;
}

QwStatus qw_pdf_edit_set_history_limit(QwPdfEdit *edit, size_t max_steps,
                                       QwReport *report) {
    QwPeHistory *history;
    size_t removed = 0u;
    QwStatus status;
    if (edit == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument", "edit must be non-NULL");
    }
    if (max_steps > QW_PDF_EDIT_HISTORY_MAX_LIMIT) {
        char message[160];
        snprintf(message, sizeof(message),
                 "history limit %zu exceeds the maximum of %u steps",
                 max_steps, (unsigned)QW_PDF_EDIT_HISTORY_MAX_LIMIT);
        return qw_pe_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                          QW_PDF_EDIT_HISTORY_LIMIT_ERROR, message);
    }
    status = qw_pe_journal_reserve(edit, edit->event_count + 1u, report);
    if (status != QW_STATUS_OK) {
        return status;
    }
    history = &edit->history;
    history->limit = max_steps;
    /* If undo depth exceeds the new bound, reclaim oldest states while
     * preserving the current state. */
    while (history->current > max_steps) {
        qw_pe_revision_clear(&history->states[0]);
        if (history->count > 1u) {
            memmove(&history->states[0], &history->states[1],
                    (history->count - 1u) * sizeof(QwPeRevision));
        }
        history->count--;
        history->current--;
        history->dropped_state_count++;
        removed++;
    }
    /* If stored states exceed bound+1, discard newest redo states. */
    while (history->count > max_steps + 1u) {
        qw_pe_revision_clear(&history->states[history->count - 1u]);
        history->count--;
        history->cleared_redo_count++;
        removed++;
    }
    if (removed != 0u && report != NULL) {
        (void)qw_report_add_warning(
            report, QW_PDF_EDIT_HISTORY_TRUNCATED_WARNING,
            "history limit was lowered; stored revision states were reclaimed",
            NULL);
    }
    qw_pe_journal_append_simple(edit, QW_PE_EVENT_HISTORY_LIMIT, 0u,
                                (uint64_t)max_steps);
    return QW_STATUS_OK;
}

/* ---------------------------------------------------------------- write --- */

QwStatus qw_pdf_edit_write(const QwPdfEdit *edit, QwSink *sink,
                           QwReport *report) {
    QwStatus status;
    if (edit == NULL || sink == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "edit and sink must be non-NULL");
    }
    status = (QwStatus)qw_pdf_compose_write_document(edit->document, sink,
                                                     report);
    if (status != QW_STATUS_OK && report != NULL &&
        !qw_report_failed(report)) {
        qw_pe_fail(report, status, "pdf/edit_write_failed",
                   "the edited PDF could not be serialized to the sink");
    }
    return status;
}
