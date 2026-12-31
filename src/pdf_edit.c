/* M3 PDF-D1: editable parsed-PDF model with provenance, copy-on-write
 * single-draw grayscale and whole-document write-back. Compiled into
 * quirewise_pdf only when QUIREWISE_PDF_BUILD_EDIT=ON. */

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/pdf_edit.h"
#include "quirewise/pdf/pdf_page_analysis.h"
#include "quirewise/pdf/internal/pdf_internal.h"
#include "pdf_page_scan_internal.h"
#include "pdf_edit_private.h"
#include "pdf_text_private.h"
#include "pdf_edit_internal.h"

/* --------------------------------------------------------- diagnostics ---- */

QwStatus qw_pe_fail(QwReport *report, QwStatus status, const char *code,
                           const char *message) {
    if (report != NULL) {
        qw_report_add_error(report, status, code, message);
    }
    return status;
}

void qw_pe_batch_init(QwPeObjectBatch *batch) {
    if (batch != NULL) {
        memset(batch, 0, sizeof(*batch));
    }
}

void qw_pe_batch_free(QwPeObjectBatch *batch) {
    if (batch != NULL) {
        free(batch->objects);
        memset(batch, 0, sizeof(*batch));
    }
}

QwStatus qw_pe_batch_add(QwPeObjectBatch *batch, QwPdfObj *object,
                                 QwReport *report) {
    if (batch == NULL || object == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_INTERNAL,
                          "pdf/edit_invalid_argument",
                          "cannot batch a missing new PDF object");
    }
    if (batch->count == batch->capacity) {
        size_t capacity = batch->capacity != 0u ? batch->capacity * 2u : 8u;
        QwPdfObj **grown = (QwPdfObj **)realloc(
            batch->objects, capacity * sizeof(QwPdfObj *));
        if (grown == NULL) {
            return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot grow the new-object batch");
        }
        batch->objects = grown;
        batch->capacity = capacity;
    }
    batch->objects[batch->count++] = object;
    return QW_STATUS_OK;
}

/* ------------------------------------------------------ project journal --- */

void qw_pe_journal_destroy(QwPdfEdit *edit) {
    size_t index;
    if (edit == NULL) {
        return;
    }
    if (edit->events != NULL) {
        for (index = 0u; index < edit->event_count; index++) {
            free(edit->events[index].data);
        }
        free(edit->events);
    }
    edit->events = NULL;
    edit->event_count = 0u;
    edit->event_capacity = 0u;
    free(edit->base_pdf);
    edit->base_pdf = NULL;
    edit->base_size = 0u;
}

QwStatus qw_pe_journal_reserve(QwPdfEdit *edit, size_t needed,
                                      QwReport *report) {
    size_t capacity;
    QwPeJournalEvent *grown;
    if (needed > QW_PDF_EDIT_PROJECT_MAX_EVENTS) {
        return qw_pe_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                          QW_PDF_EDIT_PROJECT_ERROR_LIMIT,
                          "edit journal exceeds the maximum event count");
    }
    if (needed <= edit->event_capacity) {
        return QW_STATUS_OK;
    }
    capacity = edit->event_capacity != 0u ? edit->event_capacity : 8u;
    while (capacity < needed) {
        capacity *= 2u;
    }
    grown = (QwPeJournalEvent *)realloc(
        edit->events, capacity * sizeof(QwPeJournalEvent));
    if (grown == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot grow the edit journal");
    }
    edit->events = grown;
    edit->event_capacity = capacity;
    return QW_STATUS_OK;
}

/* Appends an event after the caller reserved capacity; transfers `data`
 * ownership and never fails. */
void qw_pe_journal_append_owned(QwPdfEdit *edit,
                                       QwPeJournalEvent *event) {
    edit->events[edit->event_count] = *event;
    edit->event_count++;
    memset(event, 0, sizeof(*event));
}

void qw_pe_journal_append_simple(QwPdfEdit *edit, uint32_t type,
                                        uint64_t instance_id,
                                        uint64_t data_size) {
    QwPeJournalEvent event;
    memset(&event, 0, sizeof(event));
    event.type = type;
    event.instance_id = instance_id;
    event.data_size = data_size;
    qw_pe_journal_append_owned(edit, &event);
}

/* ------------------------------------------------------ object utilities --- */

QwPdfObj *qw_pe_object(QwPdfDocument *document, long long number) {
    QwPdfObj ref;
    if (document == NULL || number <= 0 || number > 2000000) {
        return NULL;
    }
    memset(&ref, 0, sizeof(ref));
    ref.kind = QW_PDF_REF;
    ref.value.ref.number = number;
    ref.value.ref.generation = 0;
    return qw_pdf_resolve(document, &ref);
}

int qw_pe_register_object(QwPdfEdit *edit, QwPdfObj *object) {
    QwPdfDocument *document = edit->document;
    size_t number = document->max_object_seen + 1u;
    if (object == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (document->object_capacity > 0u) {
        while ((size_t)number < document->object_capacity &&
               document->objects[number] != NULL) {
            number++;
        }
    }
    if (number >= document->object_capacity) {
        size_t capacity = document->object_capacity != 0u
                              ? document->object_capacity
                              : 64u;
        QwPdfObj **grown;
        while (capacity <= number) {
            capacity *= 2u;
            if (capacity > 8000000u) {
                return QW_STATUS_ERR_RESOURCE_LIMIT;
            }
        }
        grown = (QwPdfObj **)qw_arena_zalloc(
            document->arena, capacity * sizeof(QwPdfObj *), sizeof(void *));
        if (grown == NULL) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        if (document->objects != NULL) {
            memcpy(grown, document->objects,
                   document->object_capacity * sizeof(QwPdfObj *));
        }
        document->objects = grown;
        document->object_capacity = capacity;
    }
    document->objects[number] = object;
    document->max_object_seen = number;
    object->object_number = (long long)number;
    object->generation = 0;
    return QW_STATUS_OK;
}

/* Ensure the document's object table can hold `additional` new entries
 * without another allocation. Called by the commit helper before it
 * registers its batch, so registration itself cannot fail. */
QwStatus qw_pe_reserve_object_capacity(QwPdfEdit *edit,
                                               size_t additional,
                                               QwReport *report) {
    QwPdfDocument *document;
    size_t needed;
    size_t capacity;
    QwPdfObj **grown;
    if (edit == NULL || additional == 0u) {
        return QW_STATUS_OK;
    }
    document = edit->document;
    if (additional >
        (size_t)-1 - (size_t)document->max_object_seen - 1u) {
        return qw_pe_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                          "pdf/edit_write_failed",
                          "object table capacity limit exceeded");
    }
    needed = document->max_object_seen + additional + 1u;
    if (needed <= document->object_capacity) {
        return QW_STATUS_OK;
    }
    capacity = document->object_capacity != 0u ? document->object_capacity
                                               : 64u;
    while (capacity < needed) {
        capacity *= 2u;
        if (capacity > 8000000u) {
            return qw_pe_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                              "pdf/edit_write_failed",
                              "object table capacity limit exceeded");
        }
    }
    grown = (QwPdfObj **)qw_arena_zalloc(
        document->arena, capacity * sizeof(QwPdfObj *), sizeof(void *));
    if (grown == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot grow the document object table");
    }
    if (document->objects != NULL) {
        memcpy(grown, document->objects,
               document->object_capacity * sizeof(QwPdfObj *));
    }
    document->objects = grown;
    document->object_capacity = capacity;
    return QW_STATUS_OK;
}

QwPdfObj *qw_pe_new_name(QwPdfEdit *edit, const char *text) {
    QwPdfObj *object = qw_pdf_new_obj(edit->document->arena, QW_PDF_NAME);
    if (object != NULL) {
        object->value.name = qw_arena_strdup(edit->document->arena, text);
        if (object->value.name == NULL) {
            return NULL;
        }
    }
    return object;
}

QwPdfObj *qw_pe_new_int(QwPdfEdit *edit, long long value) {
    QwPdfObj *object = qw_pdf_new_obj(edit->document->arena, QW_PDF_INT);
    if (object != NULL) {
        object->value.integer = value;
    }
    return object;
}

QwPdfObj *qw_pe_clone_dict(QwPdfEdit *edit, QwPdfObj *source) {
    QwPdfDocument *document = edit->document;
    QwPdfObj *copy = qw_pdf_new_obj(document->arena, QW_PDF_DICT);
    size_t index;
    if (copy == NULL || source == NULL || source->kind != QW_PDF_DICT) {
        return NULL;
    }
    copy->value.dict.count = source->value.dict.count;
    if (copy->value.dict.count == 0u) {
        return copy;
    }
    copy->value.dict.entries = (QwPdfDictEntry *)qw_arena_alloc(
        document->arena, copy->value.dict.count * sizeof(QwPdfDictEntry),
        sizeof(void *));
    if (copy->value.dict.entries == NULL) {
        return NULL;
    }
    for (index = 0u; index < copy->value.dict.count; index++) {
        const QwPdfDictEntry *entry = &source->value.dict.entries[index];
        copy->value.dict.entries[index].key =
            entry->key != NULL ? qw_arena_strdup(document->arena, entry->key)
                               : NULL;
        copy->value.dict.entries[index].value = entry->value;
        if (entry->key != NULL && copy->value.dict.entries[index].key == NULL) {
            return NULL;
        }
    }
    return copy;
}

int qw_pe_dict_find(const QwPdfDict *dict, const char *key) {
    size_t index;
    for (index = 0u; index < dict->count; index++) {
        if (dict->entries[index].key != NULL &&
            strcmp(dict->entries[index].key, key) == 0) {
            return (int)index;
        }
    }
    return -1;
}

int qw_pe_dict_set(QwPdfEdit *edit, QwPdfDict *dict, const char *key,
                          QwPdfObj *value) {
    QwPdfDocument *document = edit->document;
    int found = qw_pe_dict_find(dict, key);
    if (found >= 0) {
        dict->entries[found].value = value;
        return QW_STATUS_OK;
    }
    {
        QwPdfDictEntry *grown = (QwPdfDictEntry *)qw_arena_alloc(
            document->arena, (dict->count + 1u) * sizeof(QwPdfDictEntry),
            sizeof(void *));
        if (grown == NULL) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        if (dict->count > 0u) {
            memcpy(grown, dict->entries, dict->count * sizeof(QwPdfDictEntry));
        }
        grown[dict->count].key = qw_arena_strdup(document->arena, key);
        if (grown[dict->count].key == NULL) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        grown[dict->count].value = value;
        dict->entries = grown;
        dict->count++;
    }
    return QW_STATUS_OK;
}

QwPdfObj *qw_pe_new_stream(QwPdfEdit *edit, const uint8_t *data,
                                  size_t size) {
    QwPdfObj *stream = qw_pdf_new_obj(edit->document->arena, QW_PDF_STREAM);
    if (stream == NULL) {
        return NULL;
    }
    if (size > 0u) {
        uint8_t *copy = (uint8_t *)qw_arena_alloc(edit->document->arena, size,
                                                  1);
        if (copy == NULL) {
            return NULL;
        }
        memcpy(copy, data, size);
        stream->stream_data = copy;
        stream->stream_size = size;
    }
    stream->stream_decoded = 1;
    stream->stream_offset = 0u; /* in-memory unfiltered stream */
    stream->stream_raw_size = 0u;
    stream->stream_length_valid = 0;
    return stream;
}

QwPdfObj *qw_pe_new_image_stream(QwPdfEdit *edit, uint32_t width,
                                        uint32_t height, int components,
                                        const uint8_t *pixels,
                                        size_t pixel_size) {
    QwPdfObj *stream = qw_pe_new_stream(edit, pixels, pixel_size);
    QwPdfObj *value;
    int status = QW_STATUS_OK;
    if (stream == NULL) {
        return NULL;
    }
    value = qw_pe_new_name(edit, "XObject");
    if (value != NULL) {
        status = qw_pe_dict_set(edit, &stream->stream_dict, "Type", value);
    } else {
        status = QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (status == QW_STATUS_OK) {
        value = qw_pe_new_name(edit, "Image");
        status = value != NULL
                     ? qw_pe_dict_set(edit, &stream->stream_dict, "Subtype",
                                      value)
                     : QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (status == QW_STATUS_OK) {
        value = qw_pe_new_int(edit, (long long)width);
        status = value != NULL
                     ? qw_pe_dict_set(edit, &stream->stream_dict, "Width",
                                      value)
                     : QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (status == QW_STATUS_OK) {
        value = qw_pe_new_int(edit, (long long)height);
        status = value != NULL
                     ? qw_pe_dict_set(edit, &stream->stream_dict, "Height",
                                      value)
                     : QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (status == QW_STATUS_OK) {
        value = qw_pe_new_name(
            edit, components == 3 ? "DeviceRGB" : "DeviceGray");
        status = value != NULL
                     ? qw_pe_dict_set(edit, &stream->stream_dict,
                                      "ColorSpace", value)
                     : QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (status == QW_STATUS_OK) {
        value = qw_pe_new_int(edit, 8);
        status = value != NULL
                     ? qw_pe_dict_set(edit, &stream->stream_dict,
                                      "BitsPerComponent", value)
                     : QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (status != QW_STATUS_OK) {
        return NULL;
    }
    return stream;
}

/* ------------------------------------------------------ image description --- */

QwPdfObj *qw_pe_new_jpeg_image_stream(QwPdfEdit *edit, uint32_t width,
                                      uint32_t height, int components,
                                      const uint8_t *jpeg, size_t jpeg_size) {
    QwPdfObj *stream = qw_pe_new_image_stream(edit, width, height, components,
                                              jpeg, jpeg_size);
    QwPdfObj *value;
    if (stream == NULL) {
        return NULL;
    }
    value = qw_pe_new_name(edit, "DCTDecode");
    if (value == NULL ||
        qw_pe_dict_set(edit, &stream->stream_dict, "Filter", value) !=
            QW_STATUS_OK) {
        return NULL;
    }
    return stream;
}


int qw_pe_truthy(QwPdfDocument *document, QwPdfObj *object) {
    object = qw_pdf_resolve(document, object);
    if (object == NULL) {
        return 0;
    }
    if (object->kind == QW_PDF_BOOL) {
        return object->value.boolean != 0;
    }
    if (object->kind == QW_PDF_INT) {
        return object->value.integer != 0;
    }
    return 1;
}

int qw_pe_filter_name_supported(const char *name) {
    if (name == NULL) {
        return 0;
    }
    return strcmp(name, "FlateDecode") == 0 || strcmp(name, "Fl") == 0 ||
           strcmp(name, "LZWDecode") == 0 || strcmp(name, "LZW") == 0 ||
           strcmp(name, "RunLengthDecode") == 0 || strcmp(name, "RL") == 0 ||
           strcmp(name, "ASCIIHexDecode") == 0 || strcmp(name, "AHx") == 0 ||
           strcmp(name, "ASCII85Decode") == 0 || strcmp(name, "A85") == 0;
}

const char *qw_pe_filter_name_reason(const char *name) {
    if (qw_pe_filter_name_supported(name)) {
        return NULL;
    }
    if (name != NULL &&
        (strcmp(name, "DCTDecode") == 0 || strcmp(name, "DCT") == 0)) {
        return "DCTDecode (JPEG) images are not supported for editing";
    }
    if (name != NULL &&
        (strcmp(name, "JPXDecode") == 0 || strcmp(name, "JPX") == 0)) {
        return "JPXDecode (JPEG 2000) images are not supported for editing";
    }
    if (name != NULL &&
        (strcmp(name, "CCITTFaxDecode") == 0 || strcmp(name, "CCF") == 0)) {
        return "CCITTFaxDecode images are not supported for editing";
    }
    if (name != NULL &&
        (strcmp(name, "JBIG2Decode") == 0 || strcmp(name, "JBIG2") == 0)) {
        return "JBIG2Decode images are not supported for editing";
    }
    return "unsupported image filter for editing";
}

int qw_pe_image_jpeg_chain(QwPdfDocument *document, QwPdfObj *image,
                           int *out_stages) {
    QwPdfObj *filter;
    const char *last = NULL;
    int stages = 0;
    size_t index;
    if (out_stages != NULL) {
        *out_stages = 0;
    }
    if (image == NULL || image->kind != QW_PDF_STREAM) {
        return 0;
    }
    filter = qw_pdf_stream_dict_get(document, image, "Filter");
    if (filter == NULL) {
        return 0;
    }
    filter = qw_pdf_resolve(document, filter);
    if (filter == NULL) {
        return 0;
    }
    if (filter->kind == QW_PDF_NAME) {
        last = filter->value.name;
        stages = 1;
    } else if (filter->kind == QW_PDF_ARRAY) {
        size_t count = filter->value.array.count;
        if (count == 0u || count > 16u) {
            return 0;
        }
        for (index = 0u; index < count; index++) {
            const char *name = qw_pdf_obj_name(
                document, qw_pdf_array_get(document, filter, index));
            if (name == NULL) {
                return 0;
            }
            if (index + 1u == count) {
                last = name;
            } else if (!qw_pe_filter_name_supported(name)) {
                return 0;
            }
        }
        stages = (int)count;
    } else {
        return 0;
    }
    if (last == NULL ||
        !(strcmp(last, "DCTDecode") == 0 || strcmp(last, "DCT") == 0)) {
        return 0;
    }
    if (out_stages != NULL) {
        *out_stages = stages;
    }
    return 1;
}

int qw_pe_ccitt_chain(QwPdfDocument *document, QwPdfObj *image,
                      int *out_stages) {
    QwPdfObj *filter;
    const char *last = NULL;
    int stages = 0;
    size_t index;
    if (out_stages != NULL) {
        *out_stages = 0;
    }
    if (image == NULL || image->kind != QW_PDF_STREAM) {
        return 0;
    }
    filter = qw_pdf_stream_dict_get(document, image, "Filter");
    if (filter == NULL) {
        return 0;
    }
    filter = qw_pdf_resolve(document, filter);
    if (filter == NULL) {
        return 0;
    }
    if (filter->kind == QW_PDF_NAME) {
        last = filter->value.name;
        stages = 1;
    } else if (filter->kind == QW_PDF_ARRAY) {
        size_t count = filter->value.array.count;
        if (count == 0u || count > 16u) {
            return 0;
        }
        for (index = 0u; index < count; index++) {
            const char *name = qw_pdf_obj_name(
                document, qw_pdf_array_get(document, filter, index));
            if (name == NULL) {
                return 0;
            }
            if (index + 1u == count) {
                last = name;
            } else if (!qw_pe_filter_name_supported(name)) {
                return 0;
            }
        }
        stages = (int)count;
    } else {
        return 0;
    }
    if (last == NULL || !(strcmp(last, "CCITTFaxDecode") == 0 ||
                          strcmp(last, "CCF") == 0)) {
        return 0;
    }
    if (out_stages != NULL) {
        *out_stages = stages;
    }
    return 1;
}

const char *qw_pe_ccitt_params(QwPdfDocument *document, QwPdfObj *image,
                               QwPeImageInfo *info) {
    QwPdfObj *params = qw_pdf_stream_dict_get(document, image, "DecodeParms");
    QwPdfObj *filter = qw_pdf_stream_dict_get(document, image, "Filter");
    QwPdfObj *resolved_filter =
        filter != NULL ? qw_pdf_resolve(document, filter) : NULL;
    long long k = 0;
    long long columns = (long long)info->width;
    long long rows = (long long)info->height;
    long long damaged = 0;
    int byte_align = 0;
    int black_is1 = 0;

    if (resolved_filter != NULL && resolved_filter->kind == QW_PDF_ARRAY) {
        /* Array Filter: DecodeParms is an array aligned with the filters; the
         * CCITT stage is last.  A bare dictionary is tolerated as that last
         * entry (some producers emit it for a single real stage). */
        if (params != NULL) {
            params = qw_pdf_resolve(document, params);
            if (params != NULL && params->kind == QW_PDF_ARRAY) {
                size_t count = params->value.array.count;
                params =
                    count > 0u
                        ? qw_pdf_resolve(
                              document,
                              qw_pdf_array_get(document, params, count - 1u))
                        : NULL;
            }
        }
    } else if (params != NULL) {
        params = qw_pdf_resolve(document, params);
    }
    if (params != NULL && params->kind != QW_PDF_DICT) {
        return "CCITT /DecodeParms is not a dictionary";
    }
    if (params != NULL) {
        QwPdfObj *value;
        k = qw_pdf_obj_int(document, qw_pdf_dict_get(document, params, "K"),
                           0);
        value = qw_pdf_dict_get(document, params, "Columns");
        if (value != NULL) {
            columns = qw_pdf_obj_int(document, value, columns);
        }
        value = qw_pdf_dict_get(document, params, "Rows");
        if (value != NULL) {
            rows = qw_pdf_obj_int(document, value, rows);
        }
        byte_align = qw_pe_truthy(
            document, qw_pdf_dict_get(document, params, "EncodedByteAlign"));
        black_is1 = qw_pe_truthy(
            document, qw_pdf_dict_get(document, params, "BlackIs1"));
        damaged = qw_pdf_obj_int(
            document,
            qw_pdf_dict_get(document, params, "DamagedRowsBeforeError"), 0);
    }
    if (columns != (long long)info->width) {
        return "CCITT /Columns does not match the image width";
    }
    if (rows != 0 && rows != (long long)info->height) {
        return "CCITT /Rows does not match the image height";
    }
    if (byte_align) {
        return "CCITT /EncodedByteAlign is not supported for editing";
    }
    if (damaged > 0) {
        return "CCITT /DamagedRowsBeforeError is not supported for editing";
    }
    info->ccitt = 1;
    info->ccitt_k = k < 0 ? -1 : (k == 0 ? 0 : 1);
    info->ccitt_columns = (int)info->width;
    info->ccitt_rows = (int)info->height;
    info->ccitt_black_is1 = black_is1;
    return NULL;
}

static unsigned qw_pe_indexed_sample(const uint8_t *row, uint32_t x,
                                     int bits) {
    unsigned bitpos = x * (unsigned)bits;
    unsigned shift = 8u - (unsigned)bits - (bitpos & 7u);
    return ((unsigned)row[bitpos >> 3u] >> shift) &
           ((1u << (unsigned)bits) - 1u);
}

int qw_pe_indexed_colorspace(QwPdfDocument *document, QwPdfObj *image) {
    QwPdfObj *cs;
    const char *name;
    if (image == NULL || image->kind != QW_PDF_STREAM) {
        return 0;
    }
    cs = qw_pdf_stream_dict_get(document, image, "ColorSpace");
    cs = cs != NULL ? qw_pdf_resolve(document, cs) : NULL;
    if (cs == NULL || cs->kind != QW_PDF_ARRAY ||
        cs->value.array.count == 0u) {
        return 0;
    }
    name = qw_pdf_obj_name(document, qw_pdf_array_get(document, cs, 0u));
    return name != NULL &&
           (strcmp(name, "Indexed") == 0 || strcmp(name, "I") == 0);
}

const char *qw_pe_indexed_validate(QwPdfDocument *document, QwPdfObj *image,
                                   QwPeImageInfo *info) {
    QwPdfObj *cs = qw_pdf_stream_dict_get(document, image, "ColorSpace");
    QwPdfObj *base;
    QwPdfObj *lookup;
    const char *base_name;
    const char *filter_reason;
    long long hival;
    const uint8_t *palette = NULL;
    size_t palette_size = 0u;
    QwBuffer lookup_buf;
    QwBuffer decoded;
    QwError error;
    int palette_owned = 0;
    size_t needed;
    uint64_t pixel_count;
    uint64_t row_bytes64;
    uint64_t expected64;
    size_t row_bytes;
    size_t expected;
    uint32_t y;
    uint32_t x;
    int bits = info->source_bits;

    if (bits != 1 && bits != 2 && bits != 4 && bits != 8) {
        return "only 8-bit image samples are supported for editing";
    }
    if (qw_pe_image_jpeg_chain(document, image, NULL)) {
        return "DCTDecode is not supported for Indexed images";
    }
    if ((filter_reason = qw_pe_filter_reason(document, image)) != NULL) {
        return filter_reason;
    }
    cs = cs != NULL ? qw_pdf_resolve(document, cs) : NULL;
    if (cs == NULL || cs->kind != QW_PDF_ARRAY ||
        cs->value.array.count < 4u) {
        return "Indexed colour space is missing its lookup table";
    }
    base = qw_pdf_array_get(document, cs, 1u);
    base_name = qw_pdf_obj_name(document, base);
    if (base_name == NULL ||
        !(strcmp(base_name, "DeviceRGB") == 0 ||
          strcmp(base_name, "RGB") == 0)) {
        return "Indexed base colour space must be DeviceRGB for editing";
    }
    hival = qw_pdf_obj_int(document, qw_pdf_array_get(document, cs, 2u), -1);
    if (hival < 0 || hival > 255) {
        return "Indexed hival must be an integer from 0 to 255";
    }
    lookup = qw_pdf_array_get(document, cs, 3u);
    lookup = lookup != NULL ? qw_pdf_resolve(document, lookup) : NULL;
    if (lookup == NULL) {
        return "Indexed colour space is missing its lookup table";
    }
    qw_buffer_init(&lookup_buf);
    if (lookup->kind == QW_PDF_STRING) {
        palette = lookup->value.string.data;
        palette_size = lookup->value.string.size;
    } else if (lookup->kind == QW_PDF_STREAM) {
        qw_error_clear(&error);
        if (qw_pdf_stream_decode_buffer(document, lookup, NULL, 0,
                                        &lookup_buf,
                                        &error) != QW_STATUS_OK) {
            qw_buffer_free(&lookup_buf);
            return "Indexed lookup table could not be decoded";
        }
        palette = lookup_buf.data;
        palette_size = lookup_buf.size;
        palette_owned = 1;
    } else {
        return "Indexed lookup table is not a string or stream";
    }
    needed = ((size_t)hival + 1u) * 3u;
    if (palette == NULL || palette_size < needed) {
        if (palette_owned) {
            qw_buffer_free(&lookup_buf);
        }
        return "Indexed lookup table is too short for the declared hival";
    }
    if (palette_owned) {
        qw_buffer_free(&lookup_buf);
    }
    /* Validate every sample index against hival (rows are byte aligned). */
    qw_buffer_init(&decoded);
    qw_error_clear(&error);
    if (qw_pdf_stream_decode(document, image, &decoded, &error) !=
        QW_STATUS_OK) {
        qw_buffer_free(&decoded);
        return "Indexed image sample stream could not be decoded";
    }
    pixel_count = (uint64_t)info->width * (uint64_t)info->height;
    row_bytes64 = ((uint64_t)info->width * (uint64_t)bits + 7u) / 8u;
    expected64 = row_bytes64 * (uint64_t)info->height;
    if (pixel_count == 0u || row_bytes64 == 0u ||
        expected64 > (uint64_t)SIZE_MAX) {
        qw_buffer_free(&decoded);
        return "Indexed image dimensions overflow the packed sample size";
    }
    row_bytes = (size_t)row_bytes64;
    expected = (size_t)expected64;
    if (decoded.size != expected) {
        qw_buffer_free(&decoded);
        return "Indexed image sample stream has an unexpected length";
    }
    for (y = 0u; y < info->height; y++) {
        const uint8_t *row = decoded.data + (size_t)y * row_bytes;
        for (x = 0u; x < info->width; x++) {
            if (qw_pe_indexed_sample(row, x, bits) > (unsigned)hival) {
                qw_buffer_free(&decoded);
                return "Indexed image contains a sample index above hival";
            }
        }
    }
    qw_buffer_free(&decoded);
    info->indexed = 1;
    info->indexed_hival = (int)hival;
    info->bits = 8;
    info->components = 3;
    info->color_space = "DeviceRGB";
    info->editable = 1;
    return NULL;
}

const char *qw_pe_filter_reason(QwPdfDocument *document,
                                       QwPdfObj *image) {
    QwPdfObj *filter = qw_pdf_stream_dict_get(document, image, "Filter");
    if (filter == NULL) {
        return NULL;
    }
    filter = qw_pdf_resolve(document, filter);
    if (filter == NULL) {
        return NULL;
    }
    if (filter->kind == QW_PDF_NAME) {
        if (qw_pe_image_jpeg_chain(document, image, NULL)) {
            return NULL;
        }
        return qw_pe_filter_name_reason(filter->value.name);
    }
    if (filter->kind == QW_PDF_ARRAY) {
        size_t index;
        if (qw_pe_image_jpeg_chain(document, image, NULL)) {
            return NULL;
        }
        for (index = 0u; index < filter->value.array.count; index++) {
            QwPdfObj *item =
                qw_pdf_array_get(document, filter, index);
            const char *name = qw_pdf_obj_name(document, item);
            if (name == NULL || !qw_pe_filter_name_supported(name)) {
                return qw_pe_filter_name_reason(name);
            }
        }
        return NULL;
    }
    return "unsupported image filter for editing";
}

void qw_pe_describe_image(QwPdfDocument *document, QwPdfObj *image,
                                 QwPeImageInfo *info) {
    QwPdfObj *value;
    long long width;
    long long height;
    long long bits;
    const char *filter_reason;
    memset(info, 0, sizeof(*info));
    info->bits = 0;
    info->color_space = "unknown";
    if (image == NULL || image->kind != QW_PDF_STREAM) {
        info->reason = "image is not a stream XObject";
        return;
    }
    width = qw_pdf_obj_int(
        document, qw_pdf_stream_dict_get(document, image, "Width"), 0);
    height = qw_pdf_obj_int(
        document, qw_pdf_stream_dict_get(document, image, "Height"), 0);
    if (width > 0 && width <= (long long)UINT32_MAX) {
        info->width = (uint32_t)width;
    }
    if (height > 0 && height <= (long long)UINT32_MAX) {
        info->height = (uint32_t)height;
    }
    bits = qw_pdf_obj_int(
        document, qw_pdf_stream_dict_get(document, image, "BitsPerComponent"),
        -1);
    if (bits >= 0 && bits <= INT_MAX) {
        info->bits = (int)bits;
    }
    info->source_bits = info->bits;
    value = qw_pdf_stream_dict_get(document, image, "ColorSpace");
    {
        QwPdfObj *resolved = qw_pdf_resolve(document, value);
        if (resolved != NULL && resolved->kind == QW_PDF_NAME) {
            const char *name = resolved->value.name;
            if (name != NULL &&
                (strcmp(name, "DeviceRGB") == 0 || strcmp(name, "RGB") == 0)) {
                info->components = 3;
                info->color_space = "DeviceRGB";
            } else if (name != NULL &&
                       (strcmp(name, "DeviceGray") == 0 ||
                        strcmp(name, "G") == 0)) {
                info->components = 1;
                info->color_space = "DeviceGray";
            } else if (name != NULL) {
                info->color_space = name;
            }
        } else if (resolved != NULL && resolved->kind == QW_PDF_ARRAY &&
                   resolved->value.array.count > 0u) {
            QwPdfObj *family =
                qw_pdf_array_get(document, resolved, 0u);
            const char *name = qw_pdf_obj_name(document, family);
            if (name != NULL) {
                info->color_space = name;
            }
        }
    }
    if (info->width == 0u || info->height == 0u) {
        info->reason = "image has invalid dimensions";
    } else if (qw_pe_truthy(document,
                           qw_pdf_stream_dict_get(document, image,
                                                  "ImageMask"))) {
        info->reason = "image masks are not supported for editing";
    } else if (qw_pdf_stream_dict_get(document, image, "SMask") != NULL) {
        info->reason = "soft masks (/SMask) are not supported for editing";
    } else if (qw_pdf_stream_dict_get(document, image, "Mask") != NULL) {
        info->reason = "explicit masks (/Mask) are not supported for editing";
    } else if (qw_pdf_stream_dict_get(document, image, "Decode") != NULL) {
        info->reason = "/Decode arrays are not supported for editing";
    } else if (qw_pe_indexed_colorspace(document, image)) {
        info->reason = qw_pe_indexed_validate(document, image, info);
    } else if (info->bits == 8) {
        if (info->components == 0) {
            info->reason =
                "only DeviceRGB and DeviceGray colour spaces are supported "
                "for editing";
        } else if ((filter_reason =
                        qw_pe_filter_reason(document, image)) != NULL) {
            info->reason = filter_reason;
        } else {
            info->editable = 1;
            info->reason = NULL;
        }
    } else if ((info->bits == 1 || info->bits == 2 || info->bits == 4) &&
               info->components == 1) {
        /* Low-bit DeviceGray (bilevel, 2-bit, 4-bit) is presented as an
         * expanded 8-bit Gray view with samples scaled to 0..255; the packed
         * source stream stays untouched until a replacement commits a
         * conventional 8-bit image.  1-bit DeviceGray may instead be coded by
         * a final CCITTFaxDecode stage (Group 4, Group 3 1D/2D) decoded
         * through the public quirewise-ccitt package; /ImageMask stencils
         * stay rejected above and other bit depths/filters keep their
         * rejection contracts. */
        if (qw_pe_image_jpeg_chain(document, image, NULL)) {
            info->reason =
                "only 8-bit image samples are supported for editing";
        } else if (qw_pe_ccitt_chain(document, image, NULL)) {
            if (info->bits != 1) {
                info->reason =
                    "CCITTFaxDecode requires 1-bit DeviceGray samples";
            } else if ((filter_reason = qw_pe_ccitt_params(document, image,
                                                           info)) != NULL) {
                info->reason = filter_reason;
            } else {
                info->lowbit_gray = 1;
                info->bits = 8;
                info->editable = 1;
                info->reason = NULL;
            }
        } else if ((filter_reason =
                        qw_pe_filter_reason(document, image)) != NULL) {
            info->reason = filter_reason;
        } else {
            info->lowbit_gray = 1;
            info->bits = 8;
            info->editable = 1;
            info->reason = NULL;
        }
    } else if (info->components == 0) {
        info->reason =
            "only DeviceRGB and DeviceGray colour spaces are supported for "
            "editing";
    } else {
        info->reason = "only 8-bit image samples are supported for editing";
    }
}

/* -------------------------------------------------------- content streams --- */

int qw_pe_resolve_contents(QwPdfDocument *document, QwPdfObj *page_dict,
                                  QwPdfObj ***out_streams, size_t *out_count,
                                  long long *out_container,
                                  int *out_supported) {
    QwPdfObj *contents = qw_pdf_dict_get(document, page_dict, "Contents");
    QwPdfObj **streams = NULL;
    size_t count = 0u;
    size_t index;
    *out_streams = NULL;
    *out_count = 0u;
    *out_container = 0;
    *out_supported = 1;
    if (contents == NULL) {
        return QW_STATUS_OK;
    }
    if (contents->kind == QW_PDF_STREAM) {
        streams = (QwPdfObj **)calloc(1u, sizeof(QwPdfObj *));
        if (streams == NULL) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        streams[0] = contents;
        count = 1u;
        *out_container = contents->object_number;
    } else if (contents->kind == QW_PDF_ARRAY) {
        count = contents->value.array.count;
        if (count > 0u) {
            streams = (QwPdfObj **)calloc(count, sizeof(QwPdfObj *));
            if (streams == NULL) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
        }
        for (index = 0u; index < count; index++) {
            QwPdfObj *item = qw_pdf_array_get(document, contents, index);
            if (item == NULL || item->kind != QW_PDF_STREAM) {
                *out_supported = 0;
                break;
            }
            streams[index] = item;
        }
        *out_container = contents->object_number;
    } else {
        *out_supported = 0;
    }
    *out_streams = streams;
    *out_count = count;
    return QW_STATUS_OK;
}

int qw_pe_read_stream_decoded(QwPdfDocument *document, QwPdfObj *stream,
                                     QwBuffer *out) {
    if (stream->stream_offset == 0u && stream->stream_decoded &&
        stream->stream_data != NULL) {
        return qw_buffer_append(out, stream->stream_data, stream->stream_size) ==
               QW_STATUS_OK;
    }
    {
        QwBuffer decoded;
        QwError error;
        int status;
        qw_buffer_init(&decoded);
        qw_error_clear(&error);
        status = qw_pdf_stream_decode(document, stream, &decoded, &error);
        if (status == QW_STATUS_OK) {
            status = qw_buffer_append(out, decoded.data, decoded.size);
        }
        qw_buffer_free(&decoded);
        return status == QW_STATUS_OK;
    }
}

int qw_pe_append_stream(QwPdfObj *stream, QwPdfEditDraw **draws,
                               size_t *count, size_t *capacity,
                               QwPdfEdit *edit, QwPdfObj *xobjects,
                               size_t page_index, size_t content_index,
                               long long page_object, long long contents_object,
                               long long resources_object,
                               long long xobject_dict_object,
                               size_t *page_draw_count) {
    QwPdfDocument *document = edit->document;
    QwBuffer decoded;
    QwPdfContentLexer lexer;
    int status = QW_STATUS_OK;
    int last_is_name = 0;
    const char *last_name = NULL;
    size_t last_name_start = 0u;

    qw_buffer_init(&decoded);
    if (!qw_pe_read_stream_decoded(document, stream, &decoded)) {
        qw_buffer_free(&decoded);
        return QW_STATUS_OK; /* an undecodable stream contributes no draws */
    }
    memset(&lexer, 0, sizeof(lexer));
    lexer.data = decoded.data;
    lexer.size = decoded.size;
    lexer.arena = edit->arena;
    while (lexer.position < lexer.size) {
        uint8_t c;
        qw_pdf_skip_space(&lexer);
        if (lexer.position >= lexer.size) {
            break;
        }
        c = lexer.data[lexer.position];
        if (c == '/') {
            size_t start = lexer.position;
            last_name = qw_pdf_read_name(&lexer);
            if (last_name == NULL) {
                status = QW_STATUS_ERR_OUT_OF_MEMORY;
                break;
            }
            last_name_start = start;
            last_is_name = 1;
            continue;
        }
        if (c == '(') {
            uint8_t *raw = NULL;
            size_t raw_size = 0u;
            if (!qw_pdf_read_literal(&lexer, &raw, &raw_size)) {
                break;
            }
            last_is_name = 0;
            last_name = NULL;
            continue;
        }
        if (c == '<' && lexer.position + 1u < lexer.size &&
            lexer.data[lexer.position + 1u] == '<') {
            if (!scan_skip_dict(&lexer, 0)) {
                break;
            }
            last_is_name = 0;
            last_name = NULL;
            continue;
        }
        if (c == '<') {
            uint8_t *raw = NULL;
            size_t raw_size = 0u;
            if (!qw_pdf_read_hex(&lexer, &raw, &raw_size)) {
                break;
            }
            last_is_name = 0;
            last_name = NULL;
            continue;
        }
        if (c == '[') {
            if (!scan_skip_array(&lexer, 0)) {
                break;
            }
            last_is_name = 0;
            last_name = NULL;
            continue;
        }
        if (c == ']' || c == '>' || c == ')' || c == '}' || c == '{') {
            lexer.position++;
            last_is_name = 0;
            last_name = NULL;
            continue;
        }
        {
            char token[64];
            size_t token_start = lexer.position;
            if (!qw_pdf_read_token_text(&lexer, token, sizeof(token))) {
                lexer.position++;
                last_is_name = 0;
                last_name = NULL;
                continue;
            }
            if (strcmp(token, "BI") == 0) {
                scan_skip_inline_image(&lexer);
                last_is_name = 0;
                last_name = NULL;
                continue;
            }
            if (strcmp(token, "Do") == 0 && last_is_name &&
                last_name != NULL) {
                QwPdfObj *resource =
                    qw_pdf_dict_get(document, xobjects, last_name);
                if (resource != NULL && resource->kind == QW_PDF_STREAM) {
                    QwPdfObj *subtype = qw_pdf_stream_dict_get(
                        document, resource, "Subtype");
                    const char *subtype_name =
                        qw_pdf_obj_name(document, subtype);
                    if (subtype_name != NULL &&
                        strcmp(subtype_name, "Image") == 0) {
                        QwPeImageInfo info;
                        QwPdfEditDraw *draw;
                        if (*count == *capacity) {
                            size_t grown_capacity =
                                *capacity != 0u ? *capacity * 2u : 16u;
                            QwPdfEditDraw *grown = (QwPdfEditDraw *)realloc(
                                *draws, grown_capacity * sizeof(QwPdfEditDraw));
                            if (grown == NULL) {
                                status = QW_STATUS_ERR_OUT_OF_MEMORY;
                                break;
                            }
                            *draws = grown;
                            *capacity = grown_capacity;
                        }
                        draw = &(*draws)[*count];
                        memset(draw, 0, sizeof(*draw));
                        qw_pe_describe_image(document, resource, &info);
                        draw->instance_id =
                            QW_PDF_EDIT_DRAW_ID(page_index, *page_draw_count);
                        draw->page_index = page_index;
                        draw->draw_index = *page_draw_count;
                        draw->content_index = content_index;
                        draw->content_offset = last_name_start;
                        draw->operator_offset = token_start;
                        draw->page_object = page_object;
                        draw->contents_object = contents_object;
                        draw->content_object = stream->object_number;
                        draw->resources_object = resources_object;
                        draw->xobject_dict_object = xobject_dict_object;
                        draw->image_object = resource->object_number;
                        draw->resource_name = qw_arena_strdup(edit->arena,
                                                              last_name);
                        draw->width = info.width;
                        draw->height = info.height;
                        draw->bits_per_component = info.bits;
                        draw->components = info.components;
                        draw->color_space = info.color_space;
                        draw->editable = info.editable;
                        draw->unsupported_reason = info.reason;
                        if (draw->resource_name == NULL) {
                            status = QW_STATUS_ERR_OUT_OF_MEMORY;
                            break;
                        }
                        (*page_draw_count)++;
                        (*count)++;
                    }
                }
                last_is_name = 0;
                last_name = NULL;
                continue;
            }
            last_is_name = 0;
            last_name = NULL;
        }
    }
    qw_buffer_free(&decoded);
    return status;
}

/* ------------------------------------------------------- stable draw slots --- */

int qw_pe_slot_find(const QwPdfEdit *edit, size_t page_index,
                           size_t content_index, size_t content_offset,
                           size_t *out_slot) {
    size_t index;
    for (index = 0u; index < edit->slot_count; index++) {
        const QwPeDrawSlot *slot = &edit->slots[index];
        if (slot->page_index == page_index &&
            slot->content_index == content_index &&
            slot->content_offset == content_offset) {
            if (out_slot != NULL) {
                *out_slot = slot->slot;
            }
            return 1;
        }
    }
    return 0;
}

QwStatus qw_pe_slot_add(QwPdfEdit *edit, size_t page_index,
                               size_t content_index, size_t content_offset,
                               size_t slot) {
    if (edit->slot_count == edit->slot_capacity) {
        size_t grown_capacity =
            edit->slot_capacity != 0u ? edit->slot_capacity * 2u : 16u;
        QwPeDrawSlot *grown = (QwPeDrawSlot *)realloc(
            edit->slots, grown_capacity * sizeof(QwPeDrawSlot));
        if (grown == NULL) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        edit->slots = grown;
        edit->slot_capacity = grown_capacity;
    }
    edit->slots[edit->slot_count].page_index = page_index;
    edit->slots[edit->slot_count].content_index = content_index;
    edit->slots[edit->slot_count].content_offset = content_offset;
    edit->slots[edit->slot_count].slot = slot;
    edit->slot_count++;
    return QW_STATUS_OK;
}

/* Assign each enumerated draw its stable per-page slot. Initial enumeration
 * assigns slots in document order; later rebuilds match surviving draws by
 * (page, content index, original token offset), which every D3 operation
 * preserves. Deleted slots stay in the registry so undo/redo restore the
 * original ids. Only an unreachable fallback (a future operation that does
 * not preserve offsets) allocates a new slot. */
QwStatus qw_pe_assign_stable_slots(QwPdfEdit *edit,
                                          QwPdfEditDraw *draws,
                                          size_t draw_count) {
    size_t index;
    if (!edit->slots_initialized) {
        edit->slots_initialized = 1;
        for (index = 0u; index < draw_count; index++) {
            size_t slot = draws[index].draw_index;
            QwStatus status =
                qw_pe_slot_add(edit, draws[index].page_index,
                               draws[index].content_index,
                               draws[index].content_offset, slot);
            if (status != QW_STATUS_OK) {
                return status;
            }
            draws[index].draw_index = slot;
            draws[index].instance_id = QW_PDF_EDIT_DRAW_ID(
                draws[index].page_index, slot);
        }
        return QW_STATUS_OK;
    }
    for (index = 0u; index < draw_count; index++) {
        size_t slot = 0u;
        if (!qw_pe_slot_find(edit, draws[index].page_index,
                             draws[index].content_index,
                             draws[index].content_offset, &slot)) {
            size_t j;
            size_t next_slot = 0u;
            for (j = 0u; j < edit->slot_count; j++) {
                if (edit->slots[j].page_index == draws[index].page_index &&
                    edit->slots[j].slot + 1u > next_slot) {
                    next_slot = edit->slots[j].slot + 1u;
                }
            }
            slot = next_slot;
            {
                QwStatus status =
                    qw_pe_slot_add(edit, draws[index].page_index,
                                   draws[index].content_index,
                                   draws[index].content_offset, slot);
                if (status != QW_STATUS_OK) {
                    return status;
                }
            }
        }
        draws[index].draw_index = slot;
        draws[index].instance_id =
            QW_PDF_EDIT_DRAW_ID(draws[index].page_index, slot);
    }
    return QW_STATUS_OK;
}

/* -------------------------------------------------------------- rebuild --- */

QwStatus qw_pe_rebuild(QwPdfEdit *edit, QwReport *report) {
    QwPdfDocument *document = edit->document;
    size_t page_count = qw_pdf_page_count(document);
    size_t page_index;
    QwPdfEditDraw *draws = NULL;
    size_t draw_count = 0u;
    size_t draw_capacity = 0u;
    QwStatus status = QW_STATUS_OK;

    (void)report;
    for (page_index = 0u; page_index < page_count; page_index++) {
        const QwPdfPage *page = qw_pdf_page(document, page_index);
        QwPdfObj *resources = NULL;
        QwPdfObj *xobjects = NULL;
        QwPdfObj **streams = NULL;
        size_t stream_count = 0u;
        long long contents_object = 0;
        int supported = 1;
        size_t content_index;
        size_t page_draw_count = 0u;
        long long resources_object = 0;
        long long xobjects_object = 0;

        if (page == NULL || page->dict == NULL) {
            continue;
        }
        if (qw_pe_resolve_contents(document, page->dict, &streams,
                                   &stream_count, &contents_object,
                                   &supported) != QW_STATUS_OK) {
            status = QW_STATUS_ERR_OUT_OF_MEMORY;
            break;
        }
        if (!supported || stream_count == 0u) {
            free(streams);
            continue;
        }
        resources = qw_pdf_resolve(document, page->resources);
        if (resources != NULL && resources->kind == QW_PDF_DICT) {
            resources_object = resources->object_number;
            xobjects = qw_pdf_dict_get(document, resources, "XObject");
            xobjects = qw_pdf_resolve(document, xobjects);
            if (xobjects == NULL || xobjects->kind != QW_PDF_DICT) {
                free(streams);
                continue;
            }
            xobjects_object = xobjects->object_number;
        } else {
            free(streams);
            continue;
        }
        for (content_index = 0u; content_index < stream_count;
             content_index++) {
            status = qw_pe_append_stream(
                streams[content_index], &draws, &draw_count, &draw_capacity,
                edit, xobjects, page_index, content_index,
                page->dict->object_number, contents_object, resources_object,
                xobjects_object, &page_draw_count);
            if (status != QW_STATUS_OK) {
                break;
            }
        }
        free(streams);
        if (status != QW_STATUS_OK) {
            break;
        }
    }
    if (status != QW_STATUS_OK) {
        free(draws);
        return status;
    }
    /* Sharing statistics are computed over all direct draws by image object
     * number. */
    {
        size_t i;
        for (i = 0u; i < draw_count; i++) {
            size_t j;
            size_t page_hits = 0u;
            size_t last_page = 0u;
            int have_page = 0;
            for (j = 0u; j < draw_count; j++) {
                if (draws[j].image_object != draws[i].image_object ||
                    draws[j].image_object == 0) {
                    continue;
                }
                draws[i].shared_draw_count++;
                if (!have_page || draws[j].page_index != last_page) {
                    page_hits++;
                    last_page = draws[j].page_index;
                    have_page = 1;
                }
            }
            draws[i].shared_page_count = page_hits;
        }
    }
    {
        QwStatus slot_status =
            qw_pe_assign_stable_slots(edit, draws, draw_count);
        if (slot_status != QW_STATUS_OK) {
            free(draws);
            return slot_status;
        }
    }
    free(edit->draws);
    edit->draws = draws;
    edit->draw_count = draw_count;
    edit->draw_capacity = draw_capacity;
    edit->draws_valid = 1;
    return QW_STATUS_OK;
}

QwStatus qw_pe_ensure_draws(QwPdfEdit *edit, QwReport *report) {
    if (edit->draws_valid) {
        return QW_STATUS_OK;
    }
    return qw_pe_rebuild(edit, report);
}
