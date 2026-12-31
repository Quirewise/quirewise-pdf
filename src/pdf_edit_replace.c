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

/* ALG3: rotate one page clockwise by a multiple of 90 degrees. The cloned
 * page dictionary receives an explicit /Rotate that overrides any inherited
 * page-tree value; /Contents, /Resources, image streams, boxes and /UserUnit
 * are shared unchanged, so no page is rasterized or image re-encoded. One
 * undoable history revision is recorded and the operation is journaled for
 * project save/reopen. */
QwStatus qw_pdf_edit_page_rotate(QwPdfEdit *edit, size_t page_index,
                                 int degrees, QwReport *report) {
    QwPdfPage *page;
    QwPdfObj *dict;
    QwPdfObj *value;
    QwPePageReplacement replacement;
    QwPeObjectBatch batch;
    QwPeJournalEvent event;
    int delta;
    int effective;
    int next;
    QwStatus status;

    if (edit == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument", "edit must be non-NULL");
    }
    if (page_index >= qw_pdf_page_count(edit->document)) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "page index is out of range");
    }
    if (degrees % 90 != 0) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "page rotation must be a multiple of 90 degrees");
    }
    page = &edit->document->pages[page_index];
    delta = degrees % 360;
    if (delta < 0) {
        delta += 360;
    }
    effective = page->rotate % 360;
    if (effective < 0) {
        effective += 360;
    }
    if (effective % 90 != 0) {
        return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/edit_rotate_unsupported",
                          "existing page /Rotate is not a multiple of 90 "
                          "degrees");
    }
    next = (effective + delta) % 360;
    dict = qw_pe_clone_dict(edit, page->dict);
    if (dict == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot clone the page dictionary");
    }
    value = qw_pe_new_int(edit, (long long)next);
    if (value == NULL ||
        qw_pe_dict_set(edit, &dict->value.dict, "Rotate", value) !=
            QW_STATUS_OK) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot set /Rotate on the cloned page");
    }
    qw_pe_batch_init(&batch);
    status = qw_pe_batch_add(&batch, dict, report);
    if (status != QW_STATUS_OK) {
        qw_pe_batch_free(&batch);
        return status;
    }
    status = qw_pe_journal_reserve(edit, edit->event_count + 1u, report);
    if (status != QW_STATUS_OK) {
        qw_pe_batch_free(&batch);
        return status;
    }
    replacement.page_index = page_index;
    replacement.dict = dict;
    replacement.resources = page->resources;
    status =
        qw_pe_commit_page_replacements(edit, &replacement, 1u, &batch, report);
    qw_pe_batch_free(&batch);
    if (status != QW_STATUS_OK) {
        return status;
    }
    memset(&event, 0, sizeof(event));
    event.type = QW_PE_EVENT_PAGE_ROTATE;
    event.instance_id = (uint64_t)page_index;
    event.data_size = (uint64_t)delta;
    qw_pe_journal_append_owned(edit, &event);
    return QW_STATUS_OK;
}

/* ---------------------------------------------- ALG3 page-box reframe --- */

#define QW_PE_PAGE_BOXES_EVENT_SIZE 72u
#define QW_PE_PAGE_BOX_MEDIA 1u
#define QW_PE_PAGE_BOX_CROP 2u

uint64_t qw_pe_double_to_bits(double value) {
    uint64_t bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

double qw_pe_bits_to_double(uint64_t bits) {
    double value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static QwPdfObj *qw_pe_new_real(QwPdfEdit *edit, double value) {
    QwPdfObj *object = qw_pdf_new_obj(edit->arena, QW_PDF_REAL);
    if (object != NULL) {
        object->value.real = value;
    }
    return object;
}

static QwPdfObj *qw_pe_new_real_array(QwPdfEdit *edit,
                                      const double values[4]) {
    QwPdfObj *array = qw_pdf_new_obj(edit->arena, QW_PDF_ARRAY);
    size_t index;
    if (array == NULL) {
        return NULL;
    }
    array->value.array.items =
        (QwPdfObj **)qw_arena_alloc(edit->arena, 4u * sizeof(QwPdfObj *), 1);
    if (array->value.array.items == NULL) {
        return NULL;
    }
    array->value.array.count = 4u;
    for (index = 0u; index < 4u; index++) {
        array->value.array.items[index] = qw_pe_new_real(edit, values[index]);
        if (array->value.array.items[index] == NULL) {
            return NULL;
        }
    }
    return array;
}

int qw_pe_read_inherited_box(QwPdfDocument *document, QwPdfObj *page_dict,
                             const char *key, double out[4]) {
    QwPdfObj *node = page_dict;
    int depth = 0;
    while (node != NULL && depth < 64) {
        QwPdfObj *box;
        QwPdfObj *resolved;
        size_t index;
        node = qw_pdf_resolve(document, node);
        if (node == NULL || node->kind != QW_PDF_DICT) {
            return 0;
        }
        box = qw_pdf_dict_get(document, node, key);
        if (box != NULL) {
            resolved = qw_pdf_resolve(document, box);
            if (resolved == NULL || resolved->kind != QW_PDF_ARRAY ||
                resolved->value.array.count != 4u) {
                return -1;
            }
            for (index = 0u; index < 4u; index++) {
                QwPdfObj *item =
                    qw_pdf_array_get(document, resolved, index);
                QwPdfObj *number = qw_pdf_resolve(document, item);
                if (number == NULL ||
                    (number->kind != QW_PDF_INT &&
                     number->kind != QW_PDF_REAL)) {
                    return -1;
                }
                out[index] = qw_pdf_obj_number(document, number, 0.0);
                if (!isfinite(out[index])) {
                    return -1;
                }
            }
            return 1;
        }
        node = qw_pdf_dict_get(document, node, "Parent");
        depth++;
    }
    return 0;
}

void qw_pe_refresh_page_boxes(QwPdfEdit *edit, size_t page_index) {
    QwPdfDocument *document = edit->document;
    QwPdfPage *page;
    double box[4];
    int found;
    if (document == NULL || page_index >= qw_pdf_page_count(document)) {
        return;
    }
    page = &document->pages[page_index];
    found = qw_pe_read_inherited_box(document, page->dict, "MediaBox", box);
    if (found == 1) {
        page->media_x0 = box[0];
        page->media_y0 = box[1];
        page->media_x1 = box[2];
        page->media_y1 = box[3];
    }
    found = qw_pe_read_inherited_box(document, page->dict, "CropBox", box);
    if (found == 1 && box[2] > box[0] && box[3] > box[1]) {
        page->has_crop = 1;
        page->crop_x0 = box[0];
        page->crop_y0 = box[1];
        page->crop_x1 = box[2];
        page->crop_y1 = box[3];
    } else if (found == 0 || found == 1) {
        page->has_crop = 0;
    }
}

/* One COW page-dictionary clone carrying explicit MediaBox/CropBox arrays,
 * committed as exactly one history revision and journaled as event 12 (72
 * payload bytes: u32 page_index, u32 flags, f64 media[4], f64 crop[4]).  The
 * same helper is used by the public scan reframe API and by project replay. */
QwStatus qw_pe_apply_page_boxes(QwPdfEdit *edit, size_t page_index,
                                const double media[4], const double crop[4],
                                uint32_t flags, QwReport *report) {
    QwPdfPage *page;
    QwPdfObj *dict;
    QwPdfObj *value;
    QwPePageReplacement replacement;
    QwPeObjectBatch batch;
    QwPeJournalEvent event;
    uint8_t *payload;
    QwStatus status;
    size_t index;

    if (edit == NULL || media == NULL || crop == NULL || flags == 0u ||
        (flags & ~(QW_PE_PAGE_BOX_MEDIA | QW_PE_PAGE_BOX_CROP)) != 0u) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "a valid page-box mask and box arrays are required");
    }
    if (page_index >= qw_pdf_page_count(edit->document) ||
        (uint64_t)page_index > (uint64_t)UINT32_MAX) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "page index is out of range");
    }
    for (index = 0u; index < 4u; index++) {
        if (!isfinite(media[index]) || !isfinite(crop[index])) {
            return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                              "pdf/edit_invalid_argument",
                              "page box values must be finite");
        }
    }
    page = &edit->document->pages[page_index];
    dict = qw_pe_clone_dict(edit, page->dict);
    if (dict == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot clone the page dictionary");
    }
    if ((flags & QW_PE_PAGE_BOX_MEDIA) != 0u) {
        value = qw_pe_new_real_array(edit, media);
        if (value == NULL ||
            qw_pe_dict_set(edit, &dict->value.dict, "MediaBox", value) !=
                QW_STATUS_OK) {
            return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot set /MediaBox on the cloned page");
        }
    }
    if ((flags & QW_PE_PAGE_BOX_CROP) != 0u) {
        value = qw_pe_new_real_array(edit, crop);
        if (value == NULL ||
            qw_pe_dict_set(edit, &dict->value.dict, "CropBox", value) !=
                QW_STATUS_OK) {
            return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot set /CropBox on the cloned page");
        }
    }
    qw_pe_batch_init(&batch);
    status = qw_pe_batch_add(&batch, dict, report);
    if (status != QW_STATUS_OK) {
        qw_pe_batch_free(&batch);
        return status;
    }
    payload = (uint8_t *)malloc(QW_PE_PAGE_BOXES_EVENT_SIZE);
    if (payload == NULL) {
        qw_pe_batch_free(&batch);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot retain page boxes for the edit journal");
    }
    memset(payload, 0, QW_PE_PAGE_BOXES_EVENT_SIZE);
    qw_pe_write_u32(payload + 0u, (uint32_t)page_index);
    qw_pe_write_u32(payload + 4u, flags);
    for (index = 0u; index < 4u; index++) {
        qw_pe_write_u64(payload + 8u + 8u * index,
                        qw_pe_double_to_bits(media[index]));
        qw_pe_write_u64(payload + 40u + 8u * index,
                        qw_pe_double_to_bits(crop[index]));
    }
    status = qw_pe_journal_reserve(edit, edit->event_count + 1u, report);
    if (status != QW_STATUS_OK) {
        free(payload);
        qw_pe_batch_free(&batch);
        return status;
    }
    replacement.page_index = page_index;
    replacement.dict = dict;
    replacement.resources = page->resources;
    status =
        qw_pe_commit_page_replacements(edit, &replacement, 1u, &batch, report);
    qw_pe_batch_free(&batch);
    if (status != QW_STATUS_OK) {
        free(payload);
        return status;
    }
    qw_pe_refresh_page_boxes(edit, page_index);
    memset(&event, 0, sizeof(event));
    event.type = QW_PE_EVENT_PAGE_BOXES;
    event.data_size = QW_PE_PAGE_BOXES_EVENT_SIZE;
    event.data = payload;
    qw_pe_journal_append_owned(edit, &event);
    return QW_STATUS_OK;
}

/* ----------------------------------------------------------- write ops --- */

/*
 * Shared COW body for single-draw replacement (grayscale and RGBA8). The
 * caller has already validated the target draw, produced new_pixels in
 * new_components samples, and checked editable/dimensions. All replacement
 * objects are built and registered before commit_page_replacements() changes
 * the live page; that helper also captures the post-state and advances the
 * history exactly once.
 */
/* Format a finite value in [-1e9, 1e9] with up to six fractional digits,
 * using a locale-independent '.' decimal separator.  Returns 0 on overflow
 * or non-finite input. */
int qw_pe_format_matrix_number(double value, char *out, size_t capacity) {
    uint64_t scaled;
    uint64_t integer_part;
    uint32_t fractional_part;
    char digits[32];
    size_t length = 0u;
    int negative;
    int index;
    if (out == NULL || capacity < 2u ||
        !(value >= -1000000000.0 && value <= 1000000000.0)) {
        return 0;
    }
    negative = value < 0.0;
    if (negative) value = -value;
    scaled = (uint64_t)(value * 1000000.0 + 0.5);
    integer_part = scaled / 1000000u;
    fractional_part = (uint32_t)(scaled % 1000000u);
    if (negative) digits[length++] = '-';
    snprintf(digits + length, sizeof(digits) - length, "%llu",
             (unsigned long long)integer_part);
    length += strlen(digits + length);
    if (fractional_part != 0u) {
        char fraction[8];
        int position = 6;
        fraction[6] = '\0';
        while (position > 0) {
            fraction[--position] = (char)('0' + fractional_part % 10u);
            fractional_part /= 10u;
        }
        /* Trim trailing zeros from the six-digit fraction. */
        for (index = 5; index >= 0; index--) {
            if (fraction[index] == '0') {
                fraction[index] = '\0';
            } else {
                break;
            }
        }
        if (length + 1u + strlen(fraction) + 1u > capacity) return 0;
        digits[length++] = '.';
        strcpy(digits + length, fraction);
        length += strlen(fraction);
    }
    if (length + 1u > capacity) return 0;
    memcpy(out, digits, length + 1u);
    return 1;
}

QwStatus qw_pe_cow_replace_one_draw(
    QwPdfEdit *edit, const QwPdfEditDraw *draw,
    uint32_t new_width, uint32_t new_height,
    const uint8_t *new_pixels, size_t new_pixel_size, int new_components,
    const uint8_t *smask_pixels, int jpeg_filter, QwPdfEditChange *out_change,
    QwReport *report) {
    QwPdfDocument *document = edit->document;
    QwPdfPage *page;
    QwPdfObj *resources;
    QwPdfObj *xobjects;
    QwPdfObj *original_contents;
    QwPdfObj *target_stream;
    QwPdfObj **streams = NULL;
    size_t stream_count = 0u;
    long long container_object = 0;
    int contents_supported = 0;
    QwBuffer decoded_stream;
    QwPdfContentLexer lexer;
    const char *token_name;
    size_t token_size;
    char new_name[160];
    char prefix[192];
    size_t prefix_len = 0u;
    size_t suffix_len = 0u;
    size_t erase_end = 0u;
    QwPdfObj *new_image;
    QwPdfObj *new_smask = NULL;
    QwPdfObj *new_xobjects;
    QwPdfObj *new_resources;
    QwPdfObj *new_content_stream;
    QwPdfObj *new_contents;
    QwPdfObj *new_page;
    QwBuffer new_content_buffer;
    uint8_t *new_content_bytes;
    size_t new_content_size;
    QwPdfEditChange change;
    QwPePageReplacement replacement;
    QwPeObjectBatch batch;
    QwPeDrawSlot *old_slots = NULL;
    size_t index;
    QwStatus status;

    memset(&change, 0, sizeof(change));
    memset(&decoded_stream, 0, sizeof(decoded_stream));
    memset(&new_content_buffer, 0, sizeof(new_content_buffer));
    page = &document->pages[draw->page_index];
    resources = qw_pdf_resolve(document, page->resources);
    xobjects = resources != NULL && resources->kind == QW_PDF_DICT
                   ? qw_pdf_dict_get(document, resources, "XObject")
                   : NULL;
    xobjects = qw_pdf_resolve(document, xobjects);
    original_contents = qw_pdf_dict_get(document, page->dict, "Contents");
    status = qw_pe_resolve_contents(document, page->dict, &streams,
                                    &stream_count, &container_object,
                                    &contents_supported);
    if (status != QW_STATUS_OK) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot inspect page content streams");
    }
    if (resources == NULL || resources->kind != QW_PDF_DICT ||
        xobjects == NULL || xobjects->kind != QW_PDF_DICT ||
        original_contents == NULL || !contents_supported ||
        draw->content_index >= stream_count) {
        free(streams);
        return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/edit_content_unsupported",
                          "the page content/resources are not the supported "
                          "stream/array-of-streams plus dictionary shape");
    }
    target_stream = streams[draw->content_index];
    free(streams);
    if (target_stream == NULL || target_stream->object_number !=
                                     draw->content_object) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_content_unsupported",
                          "the draw no longer matches its content stream");
    }
    if (!qw_pe_read_stream_decoded(document, target_stream, &decoded_stream)) {
        qw_buffer_free(&decoded_stream);
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_decode_failed",
                          "cannot decode the target content stream");
    }
    if (draw->content_offset >= decoded_stream.size ||
        decoded_stream.data[draw->content_offset] != '/') {
        qw_buffer_free(&decoded_stream);
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_content_unsupported",
                          "the recorded draw offset is not a name token");
    }
    memset(&lexer, 0, sizeof(lexer));
    lexer.data = decoded_stream.data;
    lexer.size = decoded_stream.size;
    lexer.position = draw->content_offset;
    lexer.arena = edit->arena;
    token_name = qw_pdf_read_name(&lexer);
    token_size = lexer.position - draw->content_offset;
    if (token_name == NULL || draw->resource_name == NULL ||
        strcmp(token_name, draw->resource_name) != 0 || token_size == 0u) {
        qw_buffer_free(&decoded_stream);
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_content_unsupported",
                          "the recorded resource name does not match the "
                          "content token");
    }
    if (!qw_pe_choose_resource_name(&xobjects->value.dict,
                                    token_size > 1u ? token_size - 1u : 0u,
                                    new_name, sizeof(new_name))) {
        qw_buffer_free(&decoded_stream);
        return qw_pe_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                          QW_PDF_EDIT_RESOURCE_NAME_ERROR,
                          "no fresh same-length XObject resource name is "
                          "available for this image token");
    }
    if (new_width != draw->width || new_height != draw->height) {
        double sx = (double)new_width / (double)draw->width;
        double sy = (double)new_height / (double)draw->height;
        char sx_text[48], sy_text[48], tx_text[48], ty_text[48];
        int written;
        erase_end = draw->operator_offset + 2u;
        if (draw->operator_offset < draw->content_offset + token_size ||
            erase_end > decoded_stream.size ||
            decoded_stream.data[draw->operator_offset] != 'D' ||
            decoded_stream.data[draw->operator_offset + 1u] != 'o') {
            qw_buffer_free(&decoded_stream);
            return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                              "pdf/edit_content_unsupported",
                              "the recorded draw offsets do not point at a "
                              "replaceable /Name Do instruction");
        }
        if (!qw_pe_format_matrix_number(sx, sx_text, sizeof(sx_text)) ||
            !qw_pe_format_matrix_number(sy, sy_text, sizeof(sy_text)) ||
            !qw_pe_format_matrix_number(0.5 * (1.0 - sx), tx_text,
                                        sizeof(tx_text)) ||
            !qw_pe_format_matrix_number(0.5 * (1.0 - sy), ty_text,
                                        sizeof(ty_text))) {
            qw_buffer_free(&decoded_stream);
            return qw_pe_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                              "pdf/edit_size_mismatch",
                              "cannot represent the resized draw placement "
                              "matrix");
        }
        written = snprintf(prefix, sizeof(prefix), "q %s 0 0 %s %s %s cm ",
                           sx_text, sy_text, tx_text, ty_text);
        if (written <= 0 || (size_t)written >= sizeof(prefix)) {
            qw_buffer_free(&decoded_stream);
            return qw_pe_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                              "pdf/edit_size_mismatch",
                              "the resized draw placement prefix is too long");
        }
        prefix_len = (size_t)written;
        suffix_len = 2u;
    }

    new_image = jpeg_filter
                    ? qw_pe_new_jpeg_image_stream(edit, new_width, new_height,
                                                  new_components, new_pixels,
                                                  new_pixel_size)
                    : qw_pe_new_image_stream(edit, new_width, new_height,
                                             new_components, new_pixels,
                                             new_pixel_size);
    if (new_image == NULL) {
        qw_buffer_free(&decoded_stream);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot allocate the replacement image XObject");
    }
    status = qw_pe_copy_image_render_hint(edit, xobjects,
                                          draw->resource_name, new_image,
                                          report);
    if (status != QW_STATUS_OK) {
        qw_buffer_free(&decoded_stream);
        return status;
    }
    if (smask_pixels != NULL) {
        new_smask = qw_pe_new_image_stream(
            edit, new_width, new_height, 1, smask_pixels,
            (size_t)new_width * (size_t)new_height);
        if (new_smask == NULL ||
            qw_pe_dict_set(edit, &new_image->stream_dict, "SMask",
                           new_smask) != QW_STATUS_OK) {
            qw_buffer_free(&decoded_stream);
            return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot allocate the replacement soft mask");
        }
    }
    new_xobjects = qw_pe_clone_dict(edit, xobjects);
    if (new_xobjects == NULL ||
        qw_pe_dict_set(edit, &new_xobjects->value.dict, new_name, new_image) !=
            QW_STATUS_OK) {
        qw_buffer_free(&decoded_stream);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot clone the XObject resource dictionary");
    }
    new_resources = qw_pe_clone_dict(edit, resources);
    if (new_resources == NULL ||
        qw_pe_dict_set(edit, &new_resources->value.dict, "XObject",
                       new_xobjects) != QW_STATUS_OK) {
        qw_buffer_free(&decoded_stream);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot clone the page resource dictionary");
    }
    qw_buffer_init(&new_content_buffer);
    if (draw->content_offset > 0u) {
        if (qw_buffer_append(&new_content_buffer, decoded_stream.data,
                             draw->content_offset) != QW_STATUS_OK) {
            qw_buffer_free(&new_content_buffer);
            qw_buffer_free(&decoded_stream);
            return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot build the edited content stream");
        }
    }
    if (prefix_len != 0u &&
        qw_buffer_append(&new_content_buffer, (const uint8_t *)prefix,
                         prefix_len) != QW_STATUS_OK) {
        qw_buffer_free(&new_content_buffer);
        qw_buffer_free(&decoded_stream);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot build the edited content stream");
    }
    if (qw_buffer_append_byte(&new_content_buffer, '/') != QW_STATUS_OK ||
        qw_buffer_append(&new_content_buffer, new_name, strlen(new_name)) !=
            QW_STATUS_OK) {
        qw_buffer_free(&new_content_buffer);
        qw_buffer_free(&decoded_stream);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot build the edited content stream");
    }
    if (prefix_len != 0u &&
        (qw_buffer_append(&new_content_buffer,
                          decoded_stream.data + draw->content_offset +
                              token_size,
                          erase_end - (draw->content_offset + token_size)) !=
             QW_STATUS_OK ||
         qw_buffer_append(&new_content_buffer, (const uint8_t *)" Q",
                          suffix_len) != QW_STATUS_OK)) {
        qw_buffer_free(&new_content_buffer);
        qw_buffer_free(&decoded_stream);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot build the edited content stream");
    }
    if (qw_buffer_append(&new_content_buffer,
                         decoded_stream.data +
                             (prefix_len != 0u
                                  ? erase_end
                                  : draw->content_offset + token_size),
                         decoded_stream.size -
                             (prefix_len != 0u
                                  ? erase_end
                                  : draw->content_offset + token_size)) !=
            QW_STATUS_OK) {
        qw_buffer_free(&new_content_buffer);
        qw_buffer_free(&decoded_stream);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot build the edited content stream");
    }
    new_content_size = new_content_buffer.size;
    new_content_bytes =
        (uint8_t *)qw_arena_alloc(edit->arena, new_content_size, 1);
    if (new_content_bytes == NULL) {
        qw_buffer_free(&new_content_buffer);
        qw_buffer_free(&decoded_stream);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot retain the edited content stream");
    }
    memcpy(new_content_bytes, new_content_buffer.data, new_content_size);
    qw_buffer_free(&new_content_buffer);
    qw_buffer_free(&decoded_stream);

    new_content_stream =
        qw_pe_new_stream(edit, new_content_bytes, new_content_size);
    if (new_content_stream == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot allocate the edited content stream");
    }
    if (original_contents->kind == QW_PDF_STREAM) {
        new_contents = new_content_stream;
    } else if (original_contents->kind == QW_PDF_ARRAY) {
        size_t item;
        new_contents = qw_pdf_new_obj(document->arena, QW_PDF_ARRAY);
        if (new_contents == NULL) {
            return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot allocate the edited content array");
        }
        new_contents->value.array.count = original_contents->value.array.count;
        new_contents->value.array.items = (QwPdfObj **)qw_arena_alloc(
            document->arena,
            new_contents->value.array.count * sizeof(QwPdfObj *),
            sizeof(void *));
        if (new_contents->value.array.items == NULL) {
            return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot clone the edited content array");
        }
        for (item = 0u; item < new_contents->value.array.count; item++) {
            new_contents->value.array.items[item] =
                original_contents->value.array.items[item];
        }
        new_contents->value.array.items[draw->content_index] =
            new_content_stream;
    } else {
        return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/edit_content_unsupported",
                          "the page /Contents is not a stream or array");
    }
    new_page = qw_pe_clone_dict(edit, page->dict);
    if (new_page == NULL ||
        qw_pe_dict_set(edit, &new_page->value.dict, "Resources",
                       new_resources) != QW_STATUS_OK ||
        qw_pe_dict_set(edit, &new_page->value.dict, "Contents",
                       new_contents) != QW_STATUS_OK) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot clone the edited page dictionary");
    }
    /* Batch new objects; the commit helper registers them only after all
     * fallible preparation (content capture + history capacity) succeeds. */
    qw_pe_batch_init(&batch);
    if ((status = qw_pe_batch_add(&batch, new_image, report)) != QW_STATUS_OK ||
        (new_smask != NULL &&
         (status = qw_pe_batch_add(&batch, new_smask, report)) !=
             QW_STATUS_OK) ||
        (status = qw_pe_batch_add(&batch, new_xobjects, report)) !=
            QW_STATUS_OK ||
        (status = qw_pe_batch_add(&batch, new_resources, report)) !=
            QW_STATUS_OK ||
        (status = qw_pe_batch_add(&batch, new_content_stream, report)) !=
            QW_STATUS_OK ||
        (original_contents->kind == QW_PDF_ARRAY &&
         (status = qw_pe_batch_add(&batch, new_contents, report)) !=
             QW_STATUS_OK) ||
        (status = qw_pe_batch_add(&batch, new_page, report)) != QW_STATUS_OK) {
        qw_pe_batch_free(&batch);
        return status;
    }

    memset(&replacement, 0, sizeof(replacement));
    replacement.page_index = draw->page_index;
    replacement.dict = new_page;
    replacement.resources = new_resources;
    if (prefix_len != 0u && edit->slot_count != 0u) {
        old_slots = (QwPeDrawSlot *)malloc(edit->slot_count *
                                           sizeof(QwPeDrawSlot));
        if (old_slots == NULL) {
            qw_pe_batch_free(&batch);
            return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot snapshot stable draw slots for resize");
        }
        memcpy(old_slots, edit->slots,
               edit->slot_count * sizeof(QwPeDrawSlot));
        for (index = 0u; index < edit->draw_count; index++) {
            const QwPdfEditDraw *other = &edit->draws[index];
            size_t new_offset;
            size_t s;
            if (other->page_index != draw->page_index ||
                other->content_index != draw->content_index) {
                continue;
            }
            new_offset = other->content_offset;
            if (other->content_offset >= erase_end) {
                new_offset += prefix_len + suffix_len;
            } else if (other->content_offset >= draw->content_offset) {
                new_offset += prefix_len;
            }
            if (new_offset != other->content_offset) {
                for (s = 0u; s < edit->slot_count; s++) {
                    if (old_slots[s].page_index == other->page_index &&
                        old_slots[s].content_index ==
                            other->content_index &&
                        old_slots[s].content_offset ==
                            other->content_offset) {
                        edit->slots[s].content_offset = new_offset;
                        break;
                    }
                }
            }
        }
    }
    status = qw_pe_commit_page_replacements(edit, &replacement, 1u, &batch,
                                            report);
    qw_pe_batch_free(&batch);
    if (status != QW_STATUS_OK) {
        if (old_slots != NULL) {
            memcpy(edit->slots, old_slots,
                   edit->slot_count * sizeof(QwPeDrawSlot));
            free(old_slots);
        }
        return status;
    }
    free(old_slots);
    old_slots = NULL;
    change.instance_id = draw->instance_id;
    if (strlen(new_name) + 1u <= sizeof(change.new_resource_name)) {
        strcpy(change.new_resource_name, new_name);
    }
    change.new_page_object = new_page->object_number;
    change.new_image_object = new_image->object_number;
    change.new_content_object = new_content_stream->object_number;
    change.new_contents_object =
        original_contents->kind == QW_PDF_STREAM
            ? new_content_stream->object_number
            : new_contents->object_number;
    change.new_resources_object = new_resources->object_number;
    change.new_xobject_dict_object = new_xobjects->object_number;
    change.content_offset = draw->content_offset + prefix_len;
    if (out_change != NULL) {
        *out_change = change;
    }
    return QW_STATUS_OK;
}

QwStatus qw_pdf_edit_grayscale(QwPdfEdit *edit, uint64_t instance_id,
                               QwPdfEditChange *out_change,
                               QwReport *report) {
    QwPdfEditDraw draw;
    QwPdfEditDraw *found = NULL;
    uint8_t *pixels = NULL;
    size_t pixel_size = 0u;
    uint8_t *gray_pixels = NULL;
    size_t index;
    QwStatus status;

    if (edit == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument", "edit must be non-NULL");
    }
    if (qw_pe_ensure_draws(edit, report) != QW_STATUS_OK) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot enumerate draws before editing");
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
        char message[256];
        snprintf(message, sizeof(message),
                 "draw %llu image object %lld is not editable: %s",
                 (unsigned long long)instance_id, draw.image_object,
                 draw.unsupported_reason != NULL ? draw.unsupported_reason
                                                 : "unsupported image kind");
        return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/edit_image_unsupported", message);
    }
    status = qw_pe_decode_draw_pixels(edit, &draw, &pixels, &pixel_size,
                                      report);
    if (status != QW_STATUS_OK) {
        return status;
    }
    gray_pixels = (uint8_t *)qw_arena_alloc(edit->arena, pixel_size, 1);
    if (gray_pixels == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot allocate grayscale samples");
    }
    if (draw.components == 3) {
        size_t pixel_count = pixel_size / 3u;
        for (index = 0u; index < pixel_count; index++) {
            unsigned red = pixels[index * 3u + 0u];
            unsigned green = pixels[index * 3u + 1u];
            unsigned blue = pixels[index * 3u + 2u];
            uint8_t value =
                (uint8_t)((77u * red + 150u * green + 29u * blue + 128u) >> 8);
            gray_pixels[index * 3u + 0u] = value;
            gray_pixels[index * 3u + 1u] = value;
            gray_pixels[index * 3u + 2u] = value;
        }
    } else {
        memcpy(gray_pixels, pixels, pixel_size);
    }
    status = qw_pe_journal_reserve(edit, edit->event_count + 1u, report);
    if (status != QW_STATUS_OK) {
        return status;
    }
    status = qw_pe_cow_replace_one_draw(edit, &draw, draw.width, draw.height,
                                        gray_pixels, pixel_size,
                                        draw.components, NULL, 0, out_change,
                                        report);
    if (status == QW_STATUS_OK) {
        qw_pe_journal_append_simple(edit, QW_PE_EVENT_GRAYSCALE, instance_id,
                                    0u);
    }
    return status;
}

/* Validate an opaque RGBA8 input block's shape/overflow/byte length without
 * touching the editor. Returns the pixel count and derived RGB byte count. */
QwStatus qw_pe_rgba_shape(const QwPdfEditRgba8 *rgba,
                                 uint64_t *out_pixels, size_t *out_rgb_size,
                                 QwReport *report) {
    uint64_t pixels;
    if (rgba == NULL || rgba->pixels == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "RGBA8 block and its pixels must be non-NULL");
    }
    if (rgba->width == 0u || rgba->height == 0u) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "RGBA8 dimensions must be non-zero");
    }
    pixels = (uint64_t)rgba->width * (uint64_t)rgba->height;
    if (pixels > (uint64_t)SIZE_MAX / 4u) {
        return qw_pe_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                          QW_PDF_EDIT_RGBA_OVERFLOW_ERROR,
                          "RGBA8 width*height*4 overflows the addressable "
                          "size");
    }
    if (rgba->size != (size_t)pixels * 4u) {
        char message[224];
        snprintf(message, sizeof(message),
                 "RGBA8 block size is %zu bytes, expected %zu (%u x %u x 4)",
                 rgba->size, (size_t)pixels * 4u, rgba->width, rgba->height);
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          QW_PDF_EDIT_SIZE_ERROR, message);
    }
    if (out_pixels != NULL) {
        *out_pixels = pixels;
    }
    if (out_rgb_size != NULL) {
        *out_rgb_size = (size_t)pixels * 3u;
    }
    return QW_STATUS_OK;
}

/* Require every alpha byte to be 255, then convert RGBA -> tight RGB in the
 * editor arena. Returns INVALID_ARGUMENT for NULL outputs; alpha failures are
 * UNSUPPORTED/pdf/edit_alpha_not_opaque before any allocation. */
QwStatus qw_pe_rgba_to_rgb(QwPdfEdit *edit, const QwPdfEditRgba8 *rgba,
                                  uint64_t pixel_count, uint8_t **out_rgb,
                                  size_t *out_rgb_size, QwReport *report) {
    uint64_t index;
    uint8_t *rgb;
    size_t rgb_size;
    if (out_rgb == NULL || out_rgb_size == NULL || pixel_count == 0u ||
        pixel_count > (uint64_t)SIZE_MAX / 3u) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "invalid RGBA8 conversion outputs");
    }
    for (index = 0u; index < pixel_count; index++) {
        if (rgba->pixels[index * 4u + 3u] != 255u) {
            char message[192];
            snprintf(message, sizeof(message),
                     "RGBA8 pixel %llu has alpha %u; only fully opaque "
                     "alpha == 255 is supported",
                     (unsigned long long)index,
                     (unsigned)rgba->pixels[index * 4u + 3u]);
            return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                              QW_PDF_EDIT_ALPHA_ERROR, message);
        }
    }
    rgb_size = (size_t)pixel_count * 3u;
    rgb = (uint8_t *)qw_arena_alloc(edit->arena, rgb_size, 1);
    if (rgb == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot allocate opaque RGB replacement samples");
    }
    for (index = 0u; index < pixel_count; index++) {
        rgb[index * 3u + 0u] = rgba->pixels[index * 4u + 0u];
        rgb[index * 3u + 1u] = rgba->pixels[index * 4u + 1u];
        rgb[index * 3u + 2u] = rgba->pixels[index * 4u + 2u];
    }
    *out_rgb = rgb;
    *out_rgb_size = rgb_size;
    return QW_STATUS_OK;
}

QwStatus qw_pdf_edit_replace_draw_rgba8(QwPdfEdit *edit,
                                        uint64_t instance_id,
                                        const QwPdfEditRgba8 *rgba,
                                        QwPdfEditChange *out_change,
                                        QwReport *report) {
    QwPdfEditDraw draw;
    QwPdfEditDraw *found = NULL;
    uint64_t pixel_count = 0u;
    size_t rgb_size = 0u;
    uint8_t *rgb = NULL;
    size_t index;
    QwStatus status;

    if (edit == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument", "edit must be non-NULL");
    }
    status = qw_pe_rgba_shape(rgba, &pixel_count, &rgb_size, report);
    if (status != QW_STATUS_OK) {
        return status;
    }
    if (qw_pe_ensure_draws(edit, report) != QW_STATUS_OK) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot enumerate draws before replacing");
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
        char message[256];
        snprintf(message, sizeof(message),
                 "draw %llu image object %lld is not editable: %s",
                 (unsigned long long)instance_id, draw.image_object,
                 draw.unsupported_reason != NULL ? draw.unsupported_reason
                                                 : "unsupported image kind");
        return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/edit_image_unsupported", message);
    }
    if (draw.width != rgba->width || draw.height != rgba->height) {
        char message[224];
        snprintf(message, sizeof(message),
                 "RGBA8 block is %ux%u but target draw image is %ux%u; "
                 "replacement must keep the original dimensions",
                 rgba->width, rgba->height, draw.width, draw.height);
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          QW_PDF_EDIT_SIZE_ERROR, message);
    }
    status = qw_pe_rgba_to_rgb(edit, rgba, pixel_count, &rgb, &rgb_size,
                               report);
    if (status != QW_STATUS_OK) {
        return status;
    }
    {
        QwPeJournalEvent event;
        memset(&event, 0, sizeof(event));
        event.type = QW_PE_EVENT_REPLACE;
        event.width = rgba->width;
        event.height = rgba->height;
        event.instance_id = instance_id;
        event.data_size = (uint64_t)rgba->size;
        event.data = (uint8_t *)malloc(rgba->size);
        if (event.data == NULL) {
            return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot retain RGBA bytes for the edit journal");
        }
        memcpy(event.data, rgba->pixels, rgba->size);
        status = qw_pe_journal_reserve(edit, edit->event_count + 1u, report);
        if (status != QW_STATUS_OK) {
            free(event.data);
            return status;
        }
        status = qw_pe_cow_replace_one_draw(edit, &draw, draw.width,
                                            draw.height, rgb, rgb_size, 3,
                                            NULL, 0, out_change, report);
        if (status == QW_STATUS_OK) {
            qw_pe_journal_append_owned(edit, &event);
        } else {
            free(event.data);
        }
        return status;
    }
}

QwStatus qw_pdf_edit_replace_draw_rgba8_alpha(
    QwPdfEdit *edit, uint64_t instance_id, const QwPdfEditRgba8 *rgba,
    QwPdfEditChange *out_change, QwReport *report) {
    QwPdfEditDraw draw;
    QwPdfEditDraw *found = NULL;
    uint64_t pixel_count = 0u;
    size_t rgb_size = 0u;
    uint8_t *rgb = NULL;
    uint8_t *alpha = NULL;
    size_t index;
    uint64_t i;
    int any_transparent = 0;
    QwStatus status;

    if (edit == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument", "edit must be non-NULL");
    }
    status = qw_pe_rgba_shape(rgba, &pixel_count, &rgb_size, report);
    if (status != QW_STATUS_OK) {
        return status;
    }
    if (qw_pe_ensure_draws(edit, report) != QW_STATUS_OK) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot enumerate draws before replacing with alpha");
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
        /* Existing /SMask targets are accepted here: the caller supplies the
         * complete new RGB + alpha pixels (the old opaque/gray APIs still
         * reject such targets). */
    }
    if (draw.width != rgba->width || draw.height != rgba->height) {
        char message[224];
        snprintf(message, sizeof(message),
                 "RGBA8 block is %ux%u but target draw image is %ux%u; "
                 "replacement must keep the original dimensions",
                 rgba->width, rgba->height, draw.width, draw.height);
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          QW_PDF_EDIT_SIZE_ERROR, message);
    }
    for (i = 0u; i < pixel_count; i++) {
        if (rgba->pixels[i * 4u + 3u] != 255u) {
            any_transparent = 1;
            break;
        }
    }
    if (!any_transparent && draw.editable) {
        return qw_pdf_edit_replace_draw_rgba8(edit, instance_id, rgba,
                                               out_change, report);
    }
    rgb = (uint8_t *)qw_arena_alloc(edit->arena, rgb_size, 1);
    if (any_transparent) {
        alpha = (uint8_t *)qw_arena_alloc(edit->arena, (size_t)pixel_count, 1);
    }
    if (rgb == NULL || (any_transparent && alpha == NULL)) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot allocate replacement RGB/SMask samples");
    }
    for (i = 0u; i < pixel_count; i++) {
        rgb[i * 3u + 0u] = rgba->pixels[i * 4u + 0u];
        rgb[i * 3u + 1u] = rgba->pixels[i * 4u + 1u];
        rgb[i * 3u + 2u] = rgba->pixels[i * 4u + 2u];
        if (alpha != NULL) {
            alpha[i] = rgba->pixels[i * 4u + 3u];
        }
    }
    {
        QwPeJournalEvent event;
        memset(&event, 0, sizeof(event));
        event.type = QW_PE_EVENT_REPLACE_ALPHA;
        event.width = rgba->width;
        event.height = rgba->height;
        event.instance_id = instance_id;
        event.data_size = (uint64_t)rgba->size;
        event.data = (uint8_t *)malloc(rgba->size);
        if (event.data == NULL) {
            return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot retain RGBA bytes for the edit journal");
        }
        memcpy(event.data, rgba->pixels, rgba->size);
        status = qw_pe_journal_reserve(edit, edit->event_count + 1u, report);
        if (status != QW_STATUS_OK) {
            free(event.data);
            return status;
        }
        status = qw_pe_cow_replace_one_draw(edit, &draw, draw.width,
                                            draw.height, rgb, rgb_size, 3,
                                            any_transparent ? alpha : NULL,
                                            0, out_change, report);
        if (status == QW_STATUS_OK) {
            qw_pe_journal_append_owned(edit, &event);
        } else {
            free(event.data);
        }
        return status;
    }
}

QwStatus qw_pe_replace_gray_alpha_impl(
    QwPdfEdit *edit, uint64_t instance_id, const QwPdfEditGray8Alpha *gray,
    QwPdfEditChange *out_change, QwReport *report, int allow_resize) {
    QwPdfEditDraw draw;
    QwPdfEditDraw *found = NULL;
    uint64_t pixel_count;
    uint64_t i;
    size_t index;
    int any_transparent = 0;
    QwStatus status;

    if (edit == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument", "edit must be non-NULL");
    }
    if (gray == NULL || gray->gray == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "gray block and its samples must be non-NULL");
    }
    if (gray->width == 0u || gray->height == 0u) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "gray dimensions must be non-zero");
    }
    pixel_count = (uint64_t)gray->width * (uint64_t)gray->height;
    if (pixel_count > (uint64_t)SIZE_MAX / 2u) {
        return qw_pe_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                          QW_PDF_EDIT_RGBA_OVERFLOW_ERROR,
                          "gray width*height overflows the addressable size");
    }
    if (gray->gray_size != (size_t)pixel_count ||
        (gray->alpha == NULL && gray->alpha_size != 0u) ||
        (gray->alpha != NULL && gray->alpha_size != (size_t)pixel_count)) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          QW_PDF_EDIT_SIZE_ERROR,
                          "gray/alpha sample sizes do not match width*height");
    }
    if (qw_pe_ensure_draws(edit, report) != QW_STATUS_OK) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot enumerate draws before replacing with gray");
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
    if (!allow_resize &&
        (draw.width != gray->width || draw.height != gray->height)) {
        char message[224];
        snprintf(message, sizeof(message),
                 "gray block is %ux%u but target draw image is %ux%u; "
                 "replacement must keep the original dimensions",
                 gray->width, gray->height, draw.width, draw.height);
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          QW_PDF_EDIT_SIZE_ERROR, message);
    }
    if (gray->alpha != NULL) {
        for (i = 0u; i < pixel_count; i++) {
            if (gray->alpha[i] != 255u) {
                any_transparent = 1;
                break;
            }
        }
    }
    {
        QwPeJournalEvent event;
        size_t payload = (size_t)pixel_count * (any_transparent ? 2u : 1u);

        memset(&event, 0, sizeof(event));
        event.type = QW_PE_EVENT_REPLACE_GRAY_ALPHA;
        event.width = gray->width;
        event.height = gray->height;
        event.instance_id = instance_id;
        event.data_size = (uint64_t)payload;
        event.data = (uint8_t *)malloc(payload);
        if (event.data == NULL) {
            return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot retain gray bytes for the edit journal");
        }
        memcpy(event.data, gray->gray, (size_t)pixel_count);
        if (any_transparent) {
            memcpy(event.data + (size_t)pixel_count, gray->alpha,
                   (size_t)pixel_count);
        }
        status = qw_pe_journal_reserve(edit, edit->event_count + 1u, report);
        if (status != QW_STATUS_OK) {
            free(event.data);
            return status;
        }
        status = qw_pe_cow_replace_one_draw(
            edit, &draw, gray->width, gray->height, gray->gray,
            (size_t)pixel_count, 1, any_transparent ? gray->alpha : NULL,
            0, out_change, report);
        if (status == QW_STATUS_OK) {
            qw_pe_journal_append_owned(edit, &event);
        } else {
            free(event.data);
        }
        return status;
    }
}

QwStatus qw_pdf_edit_replace_draw_gray8_alpha(
    QwPdfEdit *edit, uint64_t instance_id, const QwPdfEditGray8Alpha *gray,
    QwPdfEditChange *out_change, QwReport *report) {
    return qw_pe_replace_gray_alpha_impl(edit, instance_id, gray, out_change,
                                         report, 0);
}

QwStatus qw_pdf_edit_replace_draw_gray8_alpha_resized(
    QwPdfEdit *edit, uint64_t instance_id, const QwPdfEditGray8Alpha *gray,
    QwPdfEditChange *out_change, QwReport *report) {
    return qw_pe_replace_gray_alpha_impl(edit, instance_id, gray, out_change,
                                         report, 1);
}

QwStatus qw_pdf_edit_scan_eligibility(
    QwPdfEdit *edit, size_t page_index, QwPdfEditScanEligibility *out_info,
    QwReport *report) {
    QwPdfPageAnalysis *analysis = NULL;
    QwPdfPageAnalysisInfo info;
    QwPdfObj *annots;
    size_t page_count;
    size_t index;
    size_t page_draws = 0u;
    QwPdfEditDraw *only_draw = NULL;
    int has_annots = 0;
    const unsigned required_flags =
        QW_PDF_PAGE_FLAG_SCAN_CANDIDATE | QW_PDF_PAGE_FLAG_HAS_REAL_IMAGES |
        QW_PDF_PAGE_FLAG_HAS_PAGE_COVERING_IMAGE;

    if (out_info == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "edit and out_info must be non-NULL");
    }
    if (edit == NULL) {
        memset(out_info, 0, sizeof(*out_info));
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "edit and out_info must be non-NULL");
    }
    if (out_info->struct_size != 0u &&
        out_info->struct_size != sizeof(*out_info)) {
        memset(out_info, 0, sizeof(*out_info));
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "scan eligibility struct_size is invalid");
    }
    memset(out_info, 0, sizeof(*out_info));
    out_info->struct_size = sizeof(*out_info);
    out_info->reason = "scan.invalid";
    page_count = qw_pdf_page_count(edit->document);
    if (page_index >= page_count) {
        memset(out_info, 0, sizeof(*out_info));
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "page_index is out of range for this document");
    }
    if (qw_pdf_analyze_page(edit->document,
                            &edit->document->pages[page_index], edit->arena,
                            0u, report, &analysis, NULL) != QW_STATUS_OK ||
        analysis == NULL) {
        qw_pdf_page_analysis_destroy(analysis);
        memset(out_info, 0, sizeof(*out_info));
        return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/edit_scan_unsupported",
                          "page analysis failed while checking scan eligibility");
    }
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    if (qw_pdf_page_analysis_info(analysis, &info) != QW_STATUS_OK) {
        qw_pdf_page_analysis_destroy(analysis);
        memset(out_info, 0, sizeof(*out_info));
        return qw_pe_fail(report, QW_STATUS_ERR_INTERNAL,
                          "internal/state",
                          "page analysis did not publish its info block");
    }
    out_info->page_class = (uint32_t)info.page_class;
    out_info->flags = info.flags;
    out_info->confidence = (uint32_t)info.confidence;
    out_info->image_count = info.image_count;
    out_info->page_covering_image_count = info.page_covering_image_count;
    out_info->visible_text_bytes = info.visible_text_bytes;
    out_info->page_image_coverage = info.page_image_coverage;

    annots = qw_pdf_dict_get(edit->document,
                             edit->document->pages[page_index].dict, "Annots");
    if (annots != NULL) {
        QwPdfObj *resolved = qw_pdf_resolve(edit->document, annots);
        if (resolved == NULL) {
            has_annots = 1;
        } else if (resolved->kind == QW_PDF_ARRAY) {
            has_annots = resolved->value.array.count != 0u;
        } else {
            has_annots = 1;
        }
    }

    if (info.page_class != QW_PDF_PAGE_CLASS_IMAGE_ONLY) {
        out_info->reason = "scan.page_not_image_only";
    } else if ((info.flags & required_flags) != required_flags) {
        out_info->reason =
            (info.flags & QW_PDF_PAGE_FLAG_HAS_PAGE_COVERING_IMAGE) != 0u
                ? "scan.not_scan_candidate"
                : "scan.no_page_covering_image";
    } else if (info.visible_text_bytes != 0u) {
        out_info->reason = "scan.visible_text";
    } else if (has_annots) {
        out_info->reason = "scan.annotations_present";
    } else {
        if (qw_pe_ensure_draws(edit, report) != QW_STATUS_OK) {
            qw_pdf_page_analysis_destroy(analysis);
            memset(out_info, 0, sizeof(*out_info));
            return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot enumerate draws for scan eligibility");
        }
        for (index = 0u; index < edit->draw_count; index++) {
            if (edit->draws[index].page_index == page_index) {
                page_draws++;
                only_draw = &edit->draws[index];
            }
        }
        if (page_draws != 1u) {
            out_info->reason = "scan.not_single_draw";
        } else if (!only_draw->editable) {
            out_info->reason = "scan.draw_unsupported";
        } else {
            out_info->eligible = 1;
            out_info->draw_instance_id = only_draw->instance_id;
            out_info->reason = "scan.eligible";
        }
    }
    qw_pdf_page_analysis_destroy(analysis);
    return QW_STATUS_OK;
}
