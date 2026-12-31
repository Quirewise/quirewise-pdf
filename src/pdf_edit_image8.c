/* M3 PDF-D1: editable parsed-PDF model with provenance, copy-on-write
 * single-draw grayscale and whole-document write-back. Compiled into
 * quirewise_pdf only when QUIREWISE_PDF_BUILD_EDIT=ON. */

#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/jpeg/jpeg.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/pdf_edit.h"
#include "quirewise/pdf/pdf_page_analysis.h"
#include "quirewise/pdf/internal/pdf_internal.h"
#include "pdf_page_scan_internal.h"
#include "pdf_edit_private.h"
#include "pdf_text_private.h"
#include "pdf_edit_internal.h"

/* Preserve the target image's interpolation hint.  /Interpolate is a viewer
 * rendering hint for the image XObject and is independent of the sample
 * layout; orientation is carried by the placement CTM (content stream,
 * /Rotate and rotate_draw), never by rewriting the samples.  /Decode arrays
 * remain non-editable (see describe_image). */
QwStatus qw_pe_copy_image_render_hint(QwPdfEdit *edit, QwPdfObj *xobjects,
                                      const char *resource_name,
                                      QwPdfObj *new_image, QwReport *report) {
    QwPdfObj *old_image;
    QwPdfObj *interpolate;
    if (edit == NULL || xobjects == NULL || resource_name == NULL ||
        new_image == NULL) {
        return QW_STATUS_OK;
    }
    old_image = qw_pdf_dict_get(edit->document, xobjects, resource_name);
    old_image = qw_pdf_resolve(edit->document, old_image);
    if (old_image == NULL || old_image->kind != QW_PDF_STREAM) {
        return QW_STATUS_OK;
    }
    interpolate = qw_pdf_stream_dict_get(edit->document, old_image,
                                         "Interpolate");
    if (interpolate == NULL) {
        return QW_STATUS_OK;
    }
    interpolate = qw_pdf_resolve(edit->document, interpolate);
    if (interpolate == NULL) {
        return QW_STATUS_OK;
    }
    if (qw_pe_dict_set(edit, &new_image->stream_dict, "Interpolate",
                       interpolate) != QW_STATUS_OK) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot preserve /Interpolate on the replacement "
                          "image");
    }
    return QW_STATUS_OK;
}

QwStatus qw_pdf_edit_replace_draw_image8(
    QwPdfEdit *edit, uint64_t instance_id, const QwPdfEditImage8 *image,
    QwPdfEditChange *out_change, QwReport *report) {
    QwPdfEditDraw draw;
    QwPdfEditDraw *found = NULL;
    uint64_t pixel_count;
    size_t expected;
    size_t index;
    uint8_t *jpeg = NULL;
    size_t jpeg_size = 0u;
    uint8_t *payload;
    QwPeJournalEvent event;
    QwStatus status;
    int use_jpeg;

    if (edit == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument", "edit must be non-NULL");
    }
    if (image == NULL || image->samples == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "image block and its samples must be non-NULL");
    }
    if (image->struct_size != 0u && image->struct_size != sizeof(*image)) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "image block struct_size is invalid");
    }
    if (image->width == 0u || image->height == 0u) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "image dimensions must be non-zero");
    }
    if (image->components != 1 && image->components != 3) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "image components must be 1 (DeviceGray) or 3 "
                          "(DeviceRGB)");
    }
    pixel_count = (uint64_t)image->width * (uint64_t)image->height;
    if (pixel_count > (uint64_t)SIZE_MAX / 3u) {
        return qw_pe_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                          QW_PDF_EDIT_RGBA_OVERFLOW_ERROR,
                          "image width*height overflows the addressable size");
    }
    expected = (size_t)pixel_count * (size_t)image->components;
    if (image->samples_size != expected) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          QW_PDF_EDIT_SIZE_ERROR,
                          "samples_size does not equal width*height*components");
    }
    if (image->encoding != QW_PDF_EDIT_IMAGE_ENCODING_LOSSLESS &&
        image->encoding != QW_PDF_EDIT_IMAGE_ENCODING_JPEG) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "image encoding must be lossless or JPEG");
    }
    if (image->encoding == QW_PDF_EDIT_IMAGE_ENCODING_JPEG &&
        !image->allow_lossy) {
        return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          QW_PDF_EDIT_LOSSY_ERROR,
                          "JPEG re-encoding is lossy and allow_lossy is zero");
    }
    if (qw_pe_ensure_draws(edit, report) != QW_STATUS_OK) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot enumerate draws before replacing the image");
    }
    for (index = 0u; index < edit->draw_count; index++) {
        if (edit->draws[index].instance_id == instance_id) {
            found = &edit->draws[index];
            break;
        }
    }
    if (found == NULL) {
        char message[160];
        snprintf(message, sizeof(message),
                 "draw instance id %llu was not found",
                 (unsigned long long)instance_id);
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_not_found", message);
    }
    draw = *found;
    if (!draw.editable) {
        static const char smask_reason[] =
            "soft masks (/SMask) are not supported for editing";
        if (draw.unsupported_reason == NULL ||
            strcmp(draw.unsupported_reason, smask_reason) != 0) {
            char message[256];
            snprintf(message, sizeof(message),
                     "draw %llu image object %lld is not editable: %s",
                     (unsigned long long)instance_id, draw.image_object,
                     draw.unsupported_reason != NULL
                         ? draw.unsupported_reason
                         : "unsupported image kind");
            return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                              "pdf/edit_image_unsupported", message);
        }
    }
    use_jpeg = image->encoding == QW_PDF_EDIT_IMAGE_ENCODING_JPEG;
    if (use_jpeg) {
        QwStatus encode = qwjpeg_encode_rgb8(image->samples, image->width,
                                             image->height,
                                             (uint32_t)image->components,
                                             &jpeg, &jpeg_size);
        if (encode != QW_STATUS_OK || jpeg == NULL || jpeg_size == 0u) {
            if (jpeg != NULL) {
                qwjpeg_free(jpeg);
            }
            if (encode == QW_STATUS_ERR_OUT_OF_MEMORY) {
                return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                                  "internal/out_of_memory",
                                  "cannot allocate the JPEG replacement "
                                  "payload");
            }
            return qw_pe_fail(report, QW_STATUS_ERR_INTERNAL,
                              QW_PDF_EDIT_ENCODE_ERROR,
                              "JPEG encoding of the replacement image failed");
        }
    }
    payload = (uint8_t *)malloc(2u + expected);
    if (payload == NULL) {
        if (jpeg != NULL) {
            qwjpeg_free(jpeg);
        }
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot retain image samples for the edit journal");
    }
    payload[0] = (uint8_t)image->components;
    payload[1] = (uint8_t)image->encoding;
    memcpy(payload + 2u, image->samples, expected);
    memset(&event, 0, sizeof(event));
    event.type = QW_PE_EVENT_REPLACE_IMAGE8;
    event.width = image->width;
    event.height = image->height;
    event.instance_id = instance_id;
    event.data_size = (uint64_t)(2u + expected);
    event.data = payload;
    status = qw_pe_journal_reserve(edit, edit->event_count + 1u, report);
    if (status != QW_STATUS_OK) {
        free(payload);
        if (jpeg != NULL) {
            qwjpeg_free(jpeg);
        }
        return status;
    }
    status = qw_pe_cow_replace_one_draw(
        edit, &draw, image->width, image->height,
        use_jpeg ? jpeg : image->samples,
        use_jpeg ? jpeg_size : expected, image->components, NULL,
        use_jpeg ? 1 : 0, out_change, report);
    if (jpeg != NULL) {
        qwjpeg_free(jpeg);
    }
    if (status != QW_STATUS_OK) {
        free(payload);
        return status;
    }
    qw_pe_journal_append_owned(edit, &event);
    return QW_STATUS_OK;
}
