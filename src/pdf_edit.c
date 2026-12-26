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
#include "quirewise/pdf/internal/pdf_internal.h"
#include "pdf_page_scan_internal.h"
#include "pdf_edit_private.h"
#include "pdf_text_private.h"

typedef struct QwPeDrawSlot {
    size_t page_index;
    size_t content_index;
    size_t content_offset;
    size_t slot;
} QwPeDrawSlot;

/* One complete page mutable state stored in a revision checkpoint. */
typedef struct QwPePageState {
    QwPdfObj *dict;
    QwPdfObj *resources;
    QwBuffer content;
} QwPePageState;

typedef struct QwPeRevision {
    QwPePageState *pages;
    size_t page_count;
    uint64_t revision;
} QwPeRevision;

/* Bounded linear revision list. states[current] is the live state. */
typedef struct QwPeHistory {
    QwPeRevision *states;
    size_t count;
    size_t capacity;
    size_t current;
    size_t limit; /* max undoable steps */
    uint64_t next_revision;
    size_t dropped_state_count;
    size_t cleared_redo_count;
} QwPeHistory;

typedef struct QwPePageReplacement {
    size_t page_index;
    QwPdfObj *dict;
    QwPdfObj *resources;
} QwPePageReplacement;

/* Successful history-affecting events are journaled so a saved project can
 * replay the exact D3A semantics (including history bounds and redo branches)
 * over the retained base PDF. Type values are part of the D3B wire format. */
typedef enum QwPeEventType {
    QW_PE_EVENT_GRAYSCALE = 1,
    QW_PE_EVENT_REPLACE = 2,
    QW_PE_EVENT_DELETE = 3,
    QW_PE_EVENT_REPLACE_ALL = 4,
    QW_PE_EVENT_UNDO = 5,
    QW_PE_EVENT_REDO = 6,
    QW_PE_EVENT_HISTORY_LIMIT = 7
} QwPeEventType;

typedef struct QwPeJournalEvent {
    uint32_t type;
    uint32_t width;
    uint32_t height;
    uint64_t instance_id;
    uint64_t data_size; /* RGBA byte length, or history limit for type 7 */
    uint8_t *data;      /* owned malloc RGBA bytes for replace/replace-all */
} QwPeJournalEvent;

struct QwPdfEdit {
    QwArena *arena;
    QwPdfDocument *document;
    QwPdfEditDraw *draws;
    size_t draw_count;
    size_t draw_capacity;
    int draws_valid;
    QwPeDrawSlot *slots;
    size_t slot_count;
    size_t slot_capacity;
    int slots_initialized;
    QwPeHistory history;
    uint8_t *base_pdf;
    size_t base_size;
    QwPeJournalEvent *events;
    size_t event_count;
    size_t event_capacity;
};

/* Objects created by one write operation while it is validated/built. They
 * are registered in the parsed document only by the commit helper, after all
 * fallible preparation (content capture + history capacity) succeeded. */
typedef struct QwPeObjectBatch {
    QwPdfObj **objects;
    size_t count;
    size_t capacity;
} QwPeObjectBatch;

static QwStatus qw_pe_history_init(QwPdfEdit *edit, QwReport *report);
static void qw_pe_history_destroy(QwPdfEdit *edit);
static void qw_pe_journal_destroy(QwPdfEdit *edit);
static void qw_pe_batch_init(QwPeObjectBatch *batch);
static void qw_pe_batch_free(QwPeObjectBatch *batch);
static QwStatus qw_pe_batch_add(QwPeObjectBatch *batch, QwPdfObj *object,
                                 QwReport *report);
static QwStatus qw_pe_reserve_object_capacity(QwPdfEdit *edit,
                                               size_t additional,
                                               QwReport *report);
static QwStatus qw_pe_commit_page_replacements(
    QwPdfEdit *edit, const QwPePageReplacement *replacements,
    size_t replacement_count, QwPeObjectBatch *batch, QwReport *report);

/* --------------------------------------------------------- diagnostics ---- */

static QwStatus qw_pe_fail(QwReport *report, QwStatus status, const char *code,
                           const char *message) {
    if (report != NULL) {
        qw_report_add_error(report, status, code, message);
    }
    return status;
}

static void qw_pe_batch_init(QwPeObjectBatch *batch) {
    if (batch != NULL) {
        memset(batch, 0, sizeof(*batch));
    }
}

static void qw_pe_batch_free(QwPeObjectBatch *batch) {
    if (batch != NULL) {
        free(batch->objects);
        memset(batch, 0, sizeof(*batch));
    }
}

static QwStatus qw_pe_batch_add(QwPeObjectBatch *batch, QwPdfObj *object,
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

static void qw_pe_journal_destroy(QwPdfEdit *edit) {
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

static QwStatus qw_pe_journal_reserve(QwPdfEdit *edit, size_t needed,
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
static void qw_pe_journal_append_owned(QwPdfEdit *edit,
                                       QwPeJournalEvent *event) {
    edit->events[edit->event_count] = *event;
    edit->event_count++;
    memset(event, 0, sizeof(*event));
}

static void qw_pe_journal_append_simple(QwPdfEdit *edit, uint32_t type,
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

static QwPdfObj *qw_pe_object(QwPdfDocument *document, long long number) {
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

static int qw_pe_register_object(QwPdfEdit *edit, QwPdfObj *object) {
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
static QwStatus qw_pe_reserve_object_capacity(QwPdfEdit *edit,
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

static QwPdfObj *qw_pe_new_name(QwPdfEdit *edit, const char *text) {
    QwPdfObj *object = qw_pdf_new_obj(edit->document->arena, QW_PDF_NAME);
    if (object != NULL) {
        object->value.name = qw_arena_strdup(edit->document->arena, text);
        if (object->value.name == NULL) {
            return NULL;
        }
    }
    return object;
}

static QwPdfObj *qw_pe_new_int(QwPdfEdit *edit, long long value) {
    QwPdfObj *object = qw_pdf_new_obj(edit->document->arena, QW_PDF_INT);
    if (object != NULL) {
        object->value.integer = value;
    }
    return object;
}

static QwPdfObj *qw_pe_clone_dict(QwPdfEdit *edit, QwPdfObj *source) {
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

static int qw_pe_dict_find(const QwPdfDict *dict, const char *key) {
    size_t index;
    for (index = 0u; index < dict->count; index++) {
        if (dict->entries[index].key != NULL &&
            strcmp(dict->entries[index].key, key) == 0) {
            return (int)index;
        }
    }
    return -1;
}

static int qw_pe_dict_set(QwPdfEdit *edit, QwPdfDict *dict, const char *key,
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

static QwPdfObj *qw_pe_new_stream(QwPdfEdit *edit, const uint8_t *data,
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

static QwPdfObj *qw_pe_new_image_stream(QwPdfEdit *edit, uint32_t width,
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

typedef struct QwPeImageInfo {
    uint32_t width;
    uint32_t height;
    int bits;
    int components;
    const char *color_space;
    int editable;
    const char *reason;
} QwPeImageInfo;

static int qw_pe_truthy(QwPdfDocument *document, QwPdfObj *object) {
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

static int qw_pe_filter_name_supported(const char *name) {
    if (name == NULL) {
        return 0;
    }
    return strcmp(name, "FlateDecode") == 0 || strcmp(name, "Fl") == 0 ||
           strcmp(name, "LZWDecode") == 0 || strcmp(name, "LZW") == 0 ||
           strcmp(name, "RunLengthDecode") == 0 || strcmp(name, "RL") == 0 ||
           strcmp(name, "ASCIIHexDecode") == 0 || strcmp(name, "AHx") == 0 ||
           strcmp(name, "ASCII85Decode") == 0 || strcmp(name, "A85") == 0;
}

static const char *qw_pe_filter_name_reason(const char *name) {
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

static const char *qw_pe_filter_reason(QwPdfDocument *document,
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
        return qw_pe_filter_name_reason(filter->value.name);
    }
    if (filter->kind == QW_PDF_ARRAY) {
        size_t index;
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

static void qw_pe_describe_image(QwPdfDocument *document, QwPdfObj *image,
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
    } else if (info->bits != 8) {
        info->reason = "only 8-bit image samples are supported for editing";
    } else if (info->components == 0) {
        info->reason =
            "only DeviceRGB and DeviceGray colour spaces are supported for "
            "editing";
    } else if ((filter_reason = qw_pe_filter_reason(document, image)) != NULL) {
        info->reason = filter_reason;
    } else {
        info->editable = 1;
        info->reason = NULL;
    }
}

/* -------------------------------------------------------- content streams --- */

static int qw_pe_resolve_contents(QwPdfDocument *document, QwPdfObj *page_dict,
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

static int qw_pe_read_stream_decoded(QwPdfDocument *document, QwPdfObj *stream,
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

static int qw_pe_append_stream(QwPdfObj *stream, QwPdfEditDraw **draws,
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

static int qw_pe_slot_find(const QwPdfEdit *edit, size_t page_index,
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

static QwStatus qw_pe_slot_add(QwPdfEdit *edit, size_t page_index,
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
static QwStatus qw_pe_assign_stable_slots(QwPdfEdit *edit,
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

static QwStatus qw_pe_rebuild(QwPdfEdit *edit, QwReport *report) {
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

static QwStatus qw_pe_ensure_draws(QwPdfEdit *edit, QwReport *report) {
    if (edit->draws_valid) {
        return QW_STATUS_OK;
    }
    return qw_pe_rebuild(edit, report);
}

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

static QwStatus qw_pe_decode_draw_pixels(QwPdfEdit *edit,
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
static int qw_pe_choose_resource_name(const QwPdfDict *xobjects,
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

static QwStatus qw_pe_refresh_page_content(QwPdfEdit *edit, QwPdfPage *page) {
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

typedef struct QwPePreparedPage {
    size_t page_index;
    QwPdfObj *dict;
    QwPdfObj *resources;
    QwBuffer content; /* decoded page content for the replacement page */
} QwPePreparedPage;

static void qw_pe_revision_clear(QwPeRevision *revision) {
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
    memset(revision, 0, sizeof(*revision));
}

static void qw_pe_history_destroy(QwPdfEdit *edit) {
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
static QwStatus qw_pe_capture_state(QwPdfEdit *edit, QwPeRevision *out,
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
        return QW_STATUS_OK;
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
    return QW_STATUS_OK;
}

static QwStatus qw_pe_history_reserve(QwPdfEdit *edit, size_t needed) {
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

static QwStatus qw_pe_history_init(QwPdfEdit *edit, QwReport *report) {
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
static void qw_pe_history_push_prepared(QwPdfEdit *edit, QwPeRevision *post,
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

static QwStatus qw_pe_commit_page_replacements(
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

static QwStatus qw_pe_apply_history_state(QwPdfEdit *edit,
                                          size_t target_index,
                                          QwReport *report) {
    QwPeHistory *history = &edit->history;
    QwPeRevision *state;
    QwBuffer *copies = NULL;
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
    }
    free(copies);
    history->current = target_index;
    edit->draws_valid = 0;
    status = qw_pe_rebuild(edit, report);
    if (status != QW_STATUS_OK) {
        edit->draws_valid = 0;
    }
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
static QwStatus qw_pe_cow_replace_one_draw(
    QwPdfEdit *edit, const QwPdfEditDraw *draw, const uint8_t *new_pixels,
    size_t new_pixel_size, int new_components, QwPdfEditChange *out_change,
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
    QwPdfObj *new_image;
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

    new_image = qw_pe_new_image_stream(edit, draw->width, draw->height,
                                       new_components, new_pixels,
                                       new_pixel_size);
    if (new_image == NULL) {
        qw_buffer_free(&decoded_stream);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot allocate the replacement image XObject");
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
    if (qw_buffer_append_byte(&new_content_buffer, '/') != QW_STATUS_OK ||
        qw_buffer_append(&new_content_buffer, new_name, strlen(new_name)) !=
            QW_STATUS_OK ||
        qw_buffer_append(&new_content_buffer,
                         decoded_stream.data + draw->content_offset + token_size,
                         decoded_stream.size - draw->content_offset -
                             token_size) != QW_STATUS_OK) {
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
    status = qw_pe_commit_page_replacements(edit, &replacement, 1u, &batch,
                                            report);
    qw_pe_batch_free(&batch);
    if (status != QW_STATUS_OK) {
        return status;
    }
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
    change.content_offset = draw->content_offset;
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
    status = qw_pe_cow_replace_one_draw(edit, &draw, gray_pixels, pixel_size,
                                        draw.components, out_change, report);
    if (status == QW_STATUS_OK) {
        qw_pe_journal_append_simple(edit, QW_PE_EVENT_GRAYSCALE, instance_id,
                                    0u);
    }
    return status;
}

/* Validate an opaque RGBA8 input block's shape/overflow/byte length without
 * touching the editor. Returns the pixel count and derived RGB byte count. */
static QwStatus qw_pe_rgba_shape(const QwPdfEditRgba8 *rgba,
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
static QwStatus qw_pe_rgba_to_rgb(QwPdfEdit *edit, const QwPdfEditRgba8 *rgba,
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
        status = qw_pe_cow_replace_one_draw(edit, &draw, rgb, rgb_size, 3,
                                            out_change, report);
        if (status == QW_STATUS_OK) {
            qw_pe_journal_append_owned(edit, &event);
        } else {
            free(event.data);
        }
        return status;
    }
}

/* ------------------------------------------------ delete / replace-all --- */

/*
 * Validate the `/Name Do` instruction region at name_offset/token_size.
 * The recorded operator must still be the literal two-byte `Do` token, at
 * least separated from the name by PDF whitespace only. This is used by
 * deletion (which blanks the region) and replace-all (which rewrites the name
 * with an equal-length token); malformed or drifted content is rejected
 * before any page mutation.
 */
static int qw_pe_validate_do_region(const uint8_t *data, size_t size,
                                    size_t name_offset, size_t token_size,
                                    size_t operator_offset) {
    size_t index;
    if (data == NULL || name_offset > size || token_size > size - name_offset ||
        operator_offset < name_offset ||
        operator_offset - name_offset < token_size ||
        operator_offset > size || size - operator_offset < 2u ||
        data[name_offset] != '/' ||
        data[operator_offset] != 'D' || data[operator_offset + 1u] != 'o') {
        return 0;
    }
    for (index = name_offset + token_size; index < operator_offset; index++) {
        uint8_t c = data[index];
        if (!(c == 0x00u || c == 0x09u || c == 0x0au || c == 0x0cu ||
              c == 0x0du || c == 0x20u)) {
            return 0;
        }
    }
    return 1;
}

/* Read-only validation of one affected draw's content token and Do region;
 * used by replace-all's all-references validation pass before any new object
 * is created. */
static QwStatus qw_pe_validate_draw_rewrite_token(
    QwPdfEdit *edit, const QwPdfEditDraw *draw, size_t *out_token_size,
    QwReport *report) {
    QwPdfDocument *document = edit->document;
    QwPdfPage *page = &document->pages[draw->page_index];
    QwPdfObj *resources = qw_pdf_resolve(document, page->resources);
    QwPdfObj *xobjects = resources != NULL && resources->kind == QW_PDF_DICT
                             ? qw_pdf_dict_get(document, resources, "XObject")
                             : NULL;
    QwPdfObj *contents = qw_pdf_dict_get(document, page->dict, "Contents");
    QwPdfObj **streams = NULL;
    size_t stream_count = 0u;
    long long container_object = 0;
    int supported = 0;
    QwPdfObj *stream;
    QwBuffer decoded;
    QwPdfContentLexer lexer;
    const char *token_name;
    size_t token_size;
    QwStatus status;

    memset(&decoded, 0, sizeof(decoded));
    xobjects = qw_pdf_resolve(document, xobjects);
    if (resources == NULL || resources->kind != QW_PDF_DICT ||
        xobjects == NULL || xobjects->kind != QW_PDF_DICT ||
        contents == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/edit_content_unsupported",
                          "the page content/resources shape cannot be cloned");
    }
    status = qw_pe_resolve_contents(document, page->dict, &streams,
                                    &stream_count, &container_object,
                                    &supported);
    if (status != QW_STATUS_OK) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot inspect page content streams");
    }
    if (!supported || draw->content_index >= stream_count) {
        free(streams);
        return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/edit_content_unsupported",
                          "the page /Contents is not a supported stream "
                          "array");
    }
    stream = streams[draw->content_index];
    free(streams);
    if (stream == NULL || stream->object_number != draw->content_object) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_content_unsupported",
                          "the draw no longer matches its content stream");
    }
    if (!qw_pe_read_stream_decoded(document, stream, &decoded)) {
        qw_buffer_free(&decoded);
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_decode_failed",
                          "cannot decode the affected content stream");
    }
    if (draw->content_offset >= decoded.size ||
        decoded.data[draw->content_offset] != '/') {
        qw_buffer_free(&decoded);
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_content_unsupported",
                          "the recorded draw offset is not a name token");
    }
    memset(&lexer, 0, sizeof(lexer));
    lexer.data = decoded.data;
    lexer.size = decoded.size;
    lexer.position = draw->content_offset;
    lexer.arena = edit->arena;
    token_name = qw_pdf_read_name(&lexer);
    token_size = lexer.position - draw->content_offset;
    if (token_name == NULL || draw->resource_name == NULL ||
        strcmp(token_name, draw->resource_name) != 0 || token_size == 0u ||
        !qw_pe_validate_do_region(decoded.data, decoded.size,
                                  draw->content_offset, token_size,
                                  draw->operator_offset)) {
        qw_buffer_free(&decoded);
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_content_unsupported",
                          "the recorded /Name Do instruction no longer "
                          "matches the affected draw");
    }
    qw_buffer_free(&decoded);
    if (out_token_size != NULL) {
        *out_token_size = token_size;
    }
    return QW_STATUS_OK;
}

QwStatus qw_pdf_edit_delete_draw(QwPdfEdit *edit, uint64_t instance_id,
                                 QwPdfEditChange *out_change,
                                 QwReport *report) {
    QwPdfDocument *document;
    QwPdfEditDraw draw;
    QwPdfEditDraw *found = NULL;
    QwPdfPage *page;
    QwPdfObj *resources;
    QwPdfObj *xobjects;
    QwPdfObj *original_contents;
    QwPdfObj *target_stream;
    QwPdfObj **streams = NULL;
    size_t stream_count = 0u;
    long long container_object = 0;
    int contents_supported = 0;
    QwBuffer decoded;
    QwPdfContentLexer lexer;
    const char *token_name;
    size_t token_size;
    size_t erase_start;
    size_t erase_end;
    size_t index;
    QwBuffer new_buffer;
    uint8_t *new_bytes;
    size_t new_size;
    QwPdfObj *new_xobjects;
    QwPdfObj *new_resources;
    QwPdfObj *new_content_stream;
    QwPdfObj *new_contents;
    QwPdfObj *new_page;
    QwPdfEditChange change;
    QwPePageReplacement replacement;
    QwPeObjectBatch batch;
    QwStatus status;

    memset(&decoded, 0, sizeof(decoded));
    memset(&new_buffer, 0, sizeof(new_buffer));
    memset(&change, 0, sizeof(change));
    if (edit == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument", "edit must be non-NULL");
    }
    if (qw_pe_ensure_draws(edit, report) != QW_STATUS_OK) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot enumerate draws before deleting");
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
    document = edit->document;
    page = &document->pages[draw.page_index];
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
        draw.content_index >= stream_count) {
        free(streams);
        return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/edit_content_unsupported",
                          "the page content/resources are not the supported "
                          "stream/array-of-streams plus dictionary shape");
    }
    target_stream = streams[draw.content_index];
    free(streams);
    if (target_stream == NULL ||
        target_stream->object_number != draw.content_object) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_content_unsupported",
                          "the draw no longer matches its content stream");
    }
    if (!qw_pe_read_stream_decoded(document, target_stream, &decoded)) {
        qw_buffer_free(&decoded);
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_decode_failed",
                          "cannot decode the target content stream");
    }
    if (draw.content_offset >= decoded.size ||
        decoded.data[draw.content_offset] != '/') {
        qw_buffer_free(&decoded);
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_content_unsupported",
                          "the recorded draw offset is not a name token");
    }
    memset(&lexer, 0, sizeof(lexer));
    lexer.data = decoded.data;
    lexer.size = decoded.size;
    lexer.position = draw.content_offset;
    lexer.arena = edit->arena;
    token_name = qw_pdf_read_name(&lexer);
    token_size = lexer.position - draw.content_offset;
    if (token_name == NULL || draw.resource_name == NULL ||
        strcmp(token_name, draw.resource_name) != 0 || token_size == 0u) {
        qw_buffer_free(&decoded);
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_content_unsupported",
                          "the recorded resource name does not match the "
                          "content token");
    }
    if (!qw_pe_validate_do_region(decoded.data, decoded.size,
                                  draw.content_offset, token_size,
                                  draw.operator_offset)) {
        qw_buffer_free(&decoded);
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_content_unsupported",
                          "the recorded /Name Do instruction cannot be "
                          "neutralized safely");
    }
    erase_start = draw.content_offset;
    erase_end = draw.operator_offset + 2u;
    qw_buffer_init(&new_buffer);
    if (qw_buffer_append(&new_buffer, decoded.data, decoded.size) !=
        QW_STATUS_OK) {
        qw_buffer_free(&new_buffer);
        qw_buffer_free(&decoded);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot build the deleted-draw content stream");
    }
    for (index = erase_start; index < erase_end; index++) {
        new_buffer.data[index] = 0x20u;
    }
    new_bytes =
        (uint8_t *)qw_arena_alloc(edit->arena, new_buffer.size, 1);
    if (new_bytes == NULL) {
        qw_buffer_free(&new_buffer);
        qw_buffer_free(&decoded);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot retain the deleted-draw content stream");
    }
    memcpy(new_bytes, new_buffer.data, new_buffer.size);
    new_size = new_buffer.size;
    qw_buffer_free(&new_buffer);
    qw_buffer_free(&decoded);

    new_content_stream = qw_pe_new_stream(edit, new_bytes, new_size);
    if (new_content_stream == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot allocate the deleted-draw content stream");
    }
    if (original_contents->kind == QW_PDF_STREAM) {
        new_contents = new_content_stream;
    } else if (original_contents->kind == QW_PDF_ARRAY) {
        size_t item;
        new_contents = qw_pdf_new_obj(document->arena, QW_PDF_ARRAY);
        if (new_contents == NULL) {
            return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot allocate the deleted-draw content array");
        }
        new_contents->value.array.count = original_contents->value.array.count;
        new_contents->value.array.items = (QwPdfObj **)qw_arena_alloc(
            document->arena,
            new_contents->value.array.count * sizeof(QwPdfObj *),
            sizeof(void *));
        if (new_contents->value.array.items == NULL) {
            return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot clone the deleted-draw content array");
        }
        for (item = 0u; item < new_contents->value.array.count; item++) {
            new_contents->value.array.items[item] =
                original_contents->value.array.items[item];
        }
        new_contents->value.array.items[draw.content_index] =
            new_content_stream;
    } else {
        return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/edit_content_unsupported",
                          "the page /Contents is not a stream or array");
    }
    new_xobjects = qw_pe_clone_dict(edit, xobjects);
    new_resources = qw_pe_clone_dict(edit, resources);
    new_page = qw_pe_clone_dict(edit, page->dict);
    if (new_xobjects == NULL || new_resources == NULL || new_page == NULL ||
        qw_pe_dict_set(edit, &new_resources->value.dict, "XObject",
                       new_xobjects) != QW_STATUS_OK ||
        qw_pe_dict_set(edit, &new_page->value.dict, "Resources",
                       new_resources) != QW_STATUS_OK ||
        qw_pe_dict_set(edit, &new_page->value.dict, "Contents",
                       new_contents) != QW_STATUS_OK) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot clone the deleted-draw page/resources");
    }
    qw_pe_batch_init(&batch);
    if ((status = qw_pe_batch_add(&batch, new_xobjects, report)) !=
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
    replacement.page_index = draw.page_index;
    replacement.dict = new_page;
    replacement.resources = new_resources;
    status = qw_pe_journal_reserve(edit, edit->event_count + 1u, report);
    if (status != QW_STATUS_OK) {
        qw_pe_batch_free(&batch);
        return status;
    }
    status = qw_pe_commit_page_replacements(edit, &replacement, 1u, &batch,
                                            report);
    qw_pe_batch_free(&batch);
    if (status != QW_STATUS_OK) {
        return status;
    }
    qw_pe_journal_append_simple(edit, QW_PE_EVENT_DELETE, instance_id, 0u);
    change.instance_id = instance_id;
    change.new_image_object = 0;
    change.new_resource_name[0] = '\0';
    change.new_page_object = new_page->object_number;
    change.new_content_object = new_content_stream->object_number;
    change.new_contents_object =
        original_contents->kind == QW_PDF_STREAM
            ? new_content_stream->object_number
            : new_contents->object_number;
    change.new_resources_object = new_resources->object_number;
    change.new_xobject_dict_object = new_xobjects->object_number;
    change.content_offset = draw.content_offset;
    if (out_change != NULL) {
        *out_change = change;
    }
    return QW_STATUS_OK;
}

typedef struct QwPeNameRebind {
    const char *old_name;
    size_t token_size;
    char new_name[160];
} QwPeNameRebind;

/* Build one affected page's cloned resources/XObject dictionaries, cloned
 * content stream(s) and new page dictionary for replace-all. All new content
 * streams rewrite only the affected `/Name` tokens to equal-length fresh
 * names, all bound to the single new shared image. */
static QwStatus qw_pe_replace_all_build_page(
    QwPdfEdit *edit, size_t page_index, const size_t *affected,
    size_t affected_count, QwPdfObj *new_image,
    QwPePageReplacement *out_replacement, QwPeObjectBatch *batch,
    QwReport *report) {
    QwPdfDocument *document = edit->document;
    QwPdfPage *page = &document->pages[page_index];
    QwPdfObj *resources = qw_pdf_resolve(document, page->resources);
    QwPdfObj *xobjects = resources != NULL && resources->kind == QW_PDF_DICT
                             ? qw_pdf_dict_get(document, resources, "XObject")
                             : NULL;
    QwPdfObj *original_contents = qw_pdf_dict_get(document, page->dict,
                                                  "Contents");
    QwPdfObj **streams = NULL;
    size_t stream_count = 0u;
    long long container_object = 0;
    int supported = 0;
    QwPdfObj *new_xobjects = NULL;
    QwPdfObj *new_resources = NULL;
    QwPdfObj *new_page = NULL;
    QwPdfObj *new_contents = NULL;
    QwPdfObj **new_streams = NULL;
    QwBuffer *stream_buffers = NULL;
    uint8_t *touched = NULL;
    QwPeNameRebind *rebinds = NULL;
    size_t rebind_count = 0u;
    size_t draw_on_page_count = 0u;
    size_t index;
    size_t ci;
    QwStatus status = QW_STATUS_OK;
    const char *fail_code = NULL;
    const char *fail_message = NULL;

    memset(out_replacement, 0, sizeof(*out_replacement));
    xobjects = qw_pdf_resolve(document, xobjects);
    if (resources == NULL || resources->kind != QW_PDF_DICT ||
        xobjects == NULL || xobjects->kind != QW_PDF_DICT ||
        original_contents == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/edit_content_unsupported",
                          "an affected page has an unsupported content/"
                          "resource shape");
    }
    status = qw_pe_resolve_contents(document, page->dict, &streams,
                                    &stream_count, &container_object,
                                    &supported);
    if (status != QW_STATUS_OK) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot inspect an affected page's content streams");
    }
    if (!supported || stream_count == 0u) {
        free(streams);
        return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/edit_content_unsupported",
                          "an affected page /Contents is not a supported "
                          "stream array");
    }
    for (index = 0u; index < affected_count; index++) {
        if (edit->draws[affected[index]].page_index == page_index) {
            draw_on_page_count++;
        }
    }
    stream_buffers =
        (QwBuffer *)calloc(stream_count, sizeof(QwBuffer));
    touched = (uint8_t *)calloc(stream_count, 1u);
    rebinds = (QwPeNameRebind *)calloc(draw_on_page_count != 0u
                                           ? draw_on_page_count
                                           : 1u,
                                       sizeof(QwPeNameRebind));
    new_streams = (QwPdfObj **)calloc(stream_count, sizeof(QwPdfObj *));
    if (stream_buffers == NULL || touched == NULL || rebinds == NULL ||
        new_streams == NULL) {
        fail_code = "internal/out_of_memory";
        fail_message = "cannot allocate replace-all page scratch state";
        status = QW_STATUS_ERR_OUT_OF_MEMORY;
        goto cleanup;
    }
    for (ci = 0u; ci < stream_count; ci++) {
        qw_buffer_init(&stream_buffers[ci]);
    }
    new_xobjects = qw_pe_clone_dict(edit, xobjects);
    new_resources = qw_pe_clone_dict(edit, resources);
    new_page = qw_pe_clone_dict(edit, page->dict);
    if (new_xobjects == NULL || new_resources == NULL || new_page == NULL) {
        status = QW_STATUS_ERR_OUT_OF_MEMORY;
        fail_code = "internal/out_of_memory";
        fail_message = "cannot clone the affected page/resources dictionaries";
        goto cleanup;
    }
    /* Rewrite every affected draw on this page. */
    for (index = 0u; index < affected_count; index++) {
        const QwPdfEditDraw *draw = &edit->draws[affected[index]];
        QwPdfContentLexer lexer;
        const char *token_name;
        size_t token_size;
        size_t r;
        QwPeNameRebind *rebind = NULL;
        if (draw->page_index != page_index) {
            continue;
        }
        ci = draw->content_index;
        if (ci >= stream_count || streams[ci] == NULL ||
            streams[ci]->object_number != draw->content_object) {
            status = QW_STATUS_ERR_FORMAT;
            fail_code = "pdf/edit_content_unsupported";
            fail_message = "an affected draw no longer matches its content "
                           "stream";
            goto cleanup;
        }
        if (!touched[ci]) {
            if (!qw_pe_read_stream_decoded(document, streams[ci],
                                           &stream_buffers[ci])) {
                status = QW_STATUS_ERR_FORMAT;
                fail_code = "pdf/edit_decode_failed";
                fail_message = "cannot decode an affected content stream";
                goto cleanup;
            }
            touched[ci] = 1u;
        }
        if (draw->content_offset >= stream_buffers[ci].size ||
            stream_buffers[ci].data[draw->content_offset] != '/') {
            status = QW_STATUS_ERR_FORMAT;
            fail_code = "pdf/edit_content_unsupported";
            fail_message = "an affected draw offset is not a name token";
            goto cleanup;
        }
        memset(&lexer, 0, sizeof(lexer));
        lexer.data = stream_buffers[ci].data;
        lexer.size = stream_buffers[ci].size;
        lexer.position = draw->content_offset;
        lexer.arena = edit->arena;
        token_name = qw_pdf_read_name(&lexer);
        token_size = lexer.position - draw->content_offset;
        if (token_name == NULL || draw->resource_name == NULL ||
            strcmp(token_name, draw->resource_name) != 0 || token_size == 0u ||
            !qw_pe_validate_do_region(stream_buffers[ci].data,
                                      stream_buffers[ci].size,
                                      draw->content_offset, token_size,
                                      draw->operator_offset)) {
            status = QW_STATUS_ERR_FORMAT;
            fail_code = "pdf/edit_content_unsupported";
            fail_message = "an affected /Name Do instruction cannot be "
                           "rewritten safely";
            goto cleanup;
        }
        for (r = 0u; r < rebind_count; r++) {
            if (rebinds[r].token_size == token_size &&
                strcmp(rebinds[r].old_name, draw->resource_name) == 0) {
                rebind = &rebinds[r];
                break;
            }
        }
        if (rebind == NULL) {
            char fresh[160];
            if (!qw_pe_choose_resource_name(&new_xobjects->value.dict,
                                            token_size > 1u ? token_size - 1u
                                                            : 0u,
                                            fresh, sizeof(fresh))) {
                status = QW_STATUS_ERR_RESOURCE_LIMIT;
                fail_code = QW_PDF_EDIT_RESOURCE_NAME_ERROR;
                fail_message = "no fresh same-length resource name is "
                               "available for an affected image token";
                goto cleanup;
            }
            if (qw_pe_dict_set(edit, &new_xobjects->value.dict, fresh,
                               new_image) != QW_STATUS_OK) {
                status = QW_STATUS_ERR_OUT_OF_MEMORY;
                fail_code = "internal/out_of_memory";
                fail_message = "cannot bind the fresh replace-all resource";
                goto cleanup;
            }
            rebind = &rebinds[rebind_count++];
            rebind->old_name = draw->resource_name;
            rebind->token_size = token_size;
            strcpy(rebind->new_name, fresh);
        }
        /* Equal-length name rewrite leaves this and every later offset
         * untouched. */
        stream_buffers[ci].data[draw->content_offset] = '/';
        memcpy(stream_buffers[ci].data + draw->content_offset + 1u,
               rebind->new_name, strlen(rebind->new_name));
    }
    if (qw_pe_dict_set(edit, &new_resources->value.dict, "XObject",
                       new_xobjects) != QW_STATUS_OK ||
        qw_pe_dict_set(edit, &new_page->value.dict, "Resources",
                       new_resources) != QW_STATUS_OK) {
        status = QW_STATUS_ERR_OUT_OF_MEMORY;
        fail_code = "internal/out_of_memory";
        fail_message = "cannot install the cloned replace-all resources";
        goto cleanup;
    }
    if (original_contents->kind == QW_PDF_STREAM) {
        new_streams[0] =
            qw_pe_new_stream(edit, stream_buffers[0].data,
                             stream_buffers[0].size);
        if (new_streams[0] == NULL) {
            status = QW_STATUS_ERR_OUT_OF_MEMORY;
            fail_code = "internal/out_of_memory";
            fail_message = "cannot allocate an affected content stream";
            goto cleanup;
        }
        new_contents = new_streams[0];
    } else if (original_contents->kind == QW_PDF_ARRAY) {
        size_t item;
        new_contents = qw_pdf_new_obj(document->arena, QW_PDF_ARRAY);
        if (new_contents == NULL) {
            status = QW_STATUS_ERR_OUT_OF_MEMORY;
            fail_code = "internal/out_of_memory";
            fail_message = "cannot allocate the affected content array";
            goto cleanup;
        }
        new_contents->value.array.count = original_contents->value.array.count;
        new_contents->value.array.items = (QwPdfObj **)qw_arena_alloc(
            document->arena,
            new_contents->value.array.count * sizeof(QwPdfObj *),
            sizeof(void *));
        if (new_contents->value.array.items == NULL) {
            status = QW_STATUS_ERR_OUT_OF_MEMORY;
            fail_code = "internal/out_of_memory";
            fail_message = "cannot clone the affected content array";
            goto cleanup;
        }
        for (item = 0u; item < new_contents->value.array.count; item++) {
            new_contents->value.array.items[item] =
                original_contents->value.array.items[item];
        }
        for (ci = 0u; ci < stream_count; ci++) {
            if (!touched[ci]) {
                continue;
            }
            new_streams[ci] =
                qw_pe_new_stream(edit, stream_buffers[ci].data,
                                 stream_buffers[ci].size);
            if (new_streams[ci] == NULL) {
                status = QW_STATUS_ERR_OUT_OF_MEMORY;
                fail_code = "internal/out_of_memory";
                fail_message = "cannot allocate an affected content stream";
                goto cleanup;
            }
            new_contents->value.array.items[ci] = new_streams[ci];
        }
    } else {
        status = QW_STATUS_ERR_UNSUPPORTED;
        fail_code = "pdf/edit_content_unsupported";
        fail_message = "an affected page /Contents is not a stream or array";
        goto cleanup;
    }
    if (qw_pe_dict_set(edit, &new_page->value.dict, "Contents",
                       new_contents) != QW_STATUS_OK) {
        status = QW_STATUS_ERR_OUT_OF_MEMORY;
        fail_code = "internal/out_of_memory";
        fail_message = "cannot install the cloned replace-all content";
        goto cleanup;
    }
    /* Batch all new page-level objects; the caller commits/registers them
     * only after every affected page has been built and pre-commit state has
     * been retained successfully. */
    for (ci = 0u; ci < stream_count; ci++) {
        if (new_streams[ci] == NULL) {
            continue;
        }
        status = qw_pe_batch_add(batch, new_streams[ci], NULL);
        if (status != QW_STATUS_OK) {
            fail_code = status == QW_STATUS_ERR_OUT_OF_MEMORY
                            ? "internal/out_of_memory"
                            : "pdf/edit_write_failed";
            fail_message = "cannot batch an affected content stream";
            goto cleanup;
        }
    }
    if (original_contents->kind == QW_PDF_ARRAY) {
        status = qw_pe_batch_add(batch, new_contents, NULL);
        if (status != QW_STATUS_OK) {
            fail_code = status == QW_STATUS_ERR_OUT_OF_MEMORY
                            ? "internal/out_of_memory"
                            : "pdf/edit_write_failed";
            fail_message = "cannot batch the affected content array";
            goto cleanup;
        }
    }
    if ((status = qw_pe_batch_add(batch, new_xobjects, NULL)) !=
            QW_STATUS_OK ||
        (status = qw_pe_batch_add(batch, new_resources, NULL)) !=
            QW_STATUS_OK ||
        (status = qw_pe_batch_add(batch, new_page, NULL)) != QW_STATUS_OK) {
        fail_code = status == QW_STATUS_ERR_OUT_OF_MEMORY
                        ? "internal/out_of_memory"
                        : "pdf/edit_write_failed";
        fail_message = "cannot batch the replace-all page objects";
        goto cleanup;
    }
    out_replacement->page_index = page_index;
    out_replacement->dict = new_page;
    out_replacement->resources = new_resources;
    status = QW_STATUS_OK;
    fail_code = NULL;
    fail_message = NULL;

cleanup:
    if (stream_buffers != NULL) {
        for (ci = 0u; ci < stream_count; ci++) {
            qw_buffer_free(&stream_buffers[ci]);
        }
    }
    free(stream_buffers);
    free(touched);
    free(rebinds);
    free(new_streams);
    free(streams);
    if (fail_code != NULL) {
        return qw_pe_fail(report, status, fail_code, fail_message);
    }
    return status;
}

QwStatus qw_pdf_edit_replace_all_rgba8(
    QwPdfEdit *edit, uint64_t instance_id, const QwPdfEditRgba8 *rgba,
    QwPdfEditReplaceAllInfo *out_info, QwReport *report) {
    QwPdfEditDraw target;
    QwPdfEditDraw *found = NULL;
    size_t *affected = NULL;
    size_t affected_count = 0u;
    size_t index;
    uint64_t pixel_count = 0u;
    size_t rgb_size = 0u;
    uint8_t *rgb = NULL;
    QwPdfObj *new_image = NULL;
    QwPePageReplacement *replacements = NULL;
    size_t replacement_count = 0u;
    QwPeObjectBatch batch;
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
                          "cannot enumerate draws before replace-all");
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
    target = *found;
    if (target.image_object <= 0) {
        return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/edit_image_unsupported",
                          "the target draw has no indirect image object to "
                          "replace globally");
    }
    affected = (size_t *)calloc(edit->draw_count != 0u ? edit->draw_count
                                                       : 1u,
                                sizeof(size_t));
    if (affected == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot allocate the affected draw list");
    }
    for (index = 0u; index < edit->draw_count; index++) {
        if (edit->draws[index].image_object == target.image_object) {
            affected[affected_count++] = index;
        }
    }
    if (affected_count == 0u) {
        free(affected);
        return qw_pe_fail(report, QW_STATUS_ERR_INTERNAL,
                          "pdf/edit_invalid_argument",
                          "the target image has no affected draws");
    }
    /* Validate every affected reference before allocating/registering any
     * new PDF object or touching any page. */
    for (index = 0u; index < affected_count; index++) {
        const QwPdfEditDraw *draw = &edit->draws[affected[index]];
        if (!draw->editable) {
            char message[256];
            snprintf(message, sizeof(message),
                     "draw %llu image object %lld is not editable: %s",
                     (unsigned long long)draw->instance_id,
                     draw->image_object,
                     draw->unsupported_reason != NULL
                         ? draw->unsupported_reason
                         : "unsupported image kind");
            free(affected);
            return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                              "pdf/edit_image_unsupported", message);
        }
        if (draw->width != rgba->width || draw->height != rgba->height) {
            char message[224];
            snprintf(message, sizeof(message),
                     "RGBA8 block is %ux%u but affected draw %llu image is "
                     "%ux%u; all references must keep the original "
                     "dimensions",
                     rgba->width, rgba->height,
                     (unsigned long long)draw->instance_id, draw->width,
                     draw->height);
            free(affected);
            return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                              QW_PDF_EDIT_SIZE_ERROR, message);
        }
    }
    for (index = 0u; index < affected_count; index++) {
        status = qw_pe_validate_draw_rewrite_token(
            edit, &edit->draws[affected[index]], NULL, report);
        if (status != QW_STATUS_OK) {
            free(affected);
            return status;
        }
    }
    status = qw_pe_rgba_to_rgb(edit, rgba, pixel_count, &rgb, &rgb_size,
                               report);
    if (status != QW_STATUS_OK) {
        free(affected);
        return status;
    }
    new_image = qw_pe_new_image_stream(edit, rgba->width, rgba->height, 3,
                                       rgb, rgb_size);
    if (new_image == NULL) {
        free(affected);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot allocate the shared replacement image");
    }
    qw_pe_batch_init(&batch);
    status = qw_pe_batch_add(&batch, new_image, report);
    if (status != QW_STATUS_OK) {
        free(affected);
        return status;
    }
    replacements = (QwPePageReplacement *)calloc(
        edit->draw_count != 0u ? edit->draw_count : 1u,
        sizeof(QwPePageReplacement));
    if (replacements == NULL) {
        qw_pe_batch_free(&batch);
        free(affected);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot allocate the affected page plan");
    }
    for (index = 0u; index < edit->draw_count; index++) {
        size_t p;
        int already = 0;
        /* Iterate pages in page-index order; each distinct affected page is
         * built once. */
        for (p = 0u; p < affected_count; p++) {
            if (affected[p] != index) {
                continue;
            }
            already = 0;
            for (p = 0u; p < replacement_count; p++) {
                if (replacements[p].page_index == edit->draws[index].page_index) {
                    already = 1;
                    break;
                }
            }
            if (!already) {
                QwPePageReplacement replacement;
                status = qw_pe_replace_all_build_page(
                    edit, edit->draws[index].page_index, affected,
                    affected_count, new_image, &replacement, &batch, report);
                if (status != QW_STATUS_OK) {
                    qw_pe_batch_free(&batch);
                    free(replacements);
                    free(affected);
                    return status;
                }
                replacements[replacement_count++] = replacement;
            }
            break;
        }
    }
    if (replacement_count == 0u) {
        qw_pe_batch_free(&batch);
        free(replacements);
        free(affected);
        return qw_pe_fail(report, QW_STATUS_ERR_INTERNAL,
                          "pdf/edit_invalid_argument",
                          "no affected pages were planned");
    }
    {
        QwPeJournalEvent event;
        memset(&event, 0, sizeof(event));
        event.type = QW_PE_EVENT_REPLACE_ALL;
        event.width = rgba->width;
        event.height = rgba->height;
        event.instance_id = instance_id;
        event.data_size = (uint64_t)rgba->size;
        event.data = (uint8_t *)malloc(rgba->size);
        if (event.data == NULL) {
            qw_pe_batch_free(&batch);
            free(replacements);
            free(affected);
            return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot retain RGBA bytes for replace-all "
                              "journal");
        }
        memcpy(event.data, rgba->pixels, rgba->size);
        status = qw_pe_journal_reserve(edit, edit->event_count + 1u, report);
        if (status != QW_STATUS_OK) {
            free(event.data);
            qw_pe_batch_free(&batch);
            free(replacements);
            free(affected);
            return status;
        }
        status = qw_pe_commit_page_replacements(edit, replacements,
                                                replacement_count, &batch,
                                                report);
        qw_pe_batch_free(&batch);
        if (status != QW_STATUS_OK) {
            free(event.data);
            free(replacements);
            free(affected);
            return status;
        }
        qw_pe_journal_append_owned(edit, &event);
    }
    if (out_info != NULL) {
        memset(out_info, 0, sizeof(*out_info));
        out_info->instance_id = instance_id;
        out_info->old_image_object = target.image_object;
        out_info->new_image_object = new_image->object_number;
        out_info->affected_draw_count = affected_count;
        out_info->affected_page_count = replacement_count;
        out_info->revision = edit->history.next_revision - 1u;
    }
    free(replacements);
    free(affected);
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

/* ========================================================================
 * PDF-D3B: self-contained versioned edit project (base PDF + journal)
 * ======================================================================== */

static uint32_t qw_pe_read_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t qw_pe_read_u64(const uint8_t *p) {
    return (uint64_t)qw_pe_read_u32(p) |
           ((uint64_t)qw_pe_read_u32(p + 4) << 32);
}

static void qw_pe_write_u32(uint8_t *p, uint32_t value) {
    p[0] = (uint8_t)(value & 0xffu);
    p[1] = (uint8_t)((value >> 8) & 0xffu);
    p[2] = (uint8_t)((value >> 16) & 0xffu);
    p[3] = (uint8_t)((value >> 24) & 0xffu);
}

static void qw_pe_write_u64(uint8_t *p, uint64_t value) {
    qw_pe_write_u32(p, (uint32_t)(value & 0xffffffffu));
    qw_pe_write_u32(p + 4, (uint32_t)(value >> 32));
}

static uint32_t qw_pe_crc32_update(uint32_t crc, const uint8_t *data,
                                   size_t size) {
    /* Reflected IEEE CRC-32, two nibbles per byte. This keeps the full
     * byte-wise validation and the same polynomial while avoiding eight
     * branches/shifts per input byte on project open and save. */
    static const uint32_t nibble[16] = {
        0x00000000u, 0x1db71064u, 0x3b6e20c8u, 0x26d930acu,
        0x76dc4190u, 0x6b6b51f4u, 0x4db26158u, 0x5005713cu,
        0xedb88320u, 0xf00f9344u, 0xd6d6a3e8u, 0xcb61b38cu,
        0x9b64c2b0u, 0x86d3d2d4u, 0xa00ae278u, 0xbdbdf21cu
    };
    size_t index;
    for (index = 0u; index < size; index++) {
        crc = (crc >> 4) ^ nibble[(crc ^ data[index]) & 0x0fu];
        crc = (crc >> 4) ^ nibble[(crc ^ (data[index] >> 4)) & 0x0fu];
    }
    return crc;
}

/* IEEE CRC-32 over the whole blob with the four CRC field bytes at offset 64
 * treated as zero. The caller guarantees size >= 80. */
static uint32_t qw_pe_project_crc(const uint8_t *data, size_t size) {
    static const uint8_t zeros[4] = {0u, 0u, 0u, 0u};
    uint32_t crc = 0xffffffffu;
    crc = qw_pe_crc32_update(crc, data, 64u);
    crc = qw_pe_crc32_update(crc, zeros, sizeof(zeros));
    crc = qw_pe_crc32_update(crc, data + 68u, size - 68u);
    return ~crc;
}

static int qw_pe_event_fields_valid(const QwPeJournalEvent *event) {
    if (event == NULL) {
        return 0;
    }
    switch (event->type) {
        case QW_PE_EVENT_GRAYSCALE:
        case QW_PE_EVENT_DELETE:
            return event->width == 0u && event->height == 0u &&
                   event->data_size == 0u && event->data == NULL;
        case QW_PE_EVENT_REPLACE:
        case QW_PE_EVENT_REPLACE_ALL:
            return event->width != 0u && event->height != 0u &&
                   event->data_size ==
                       (uint64_t)event->width * (uint64_t)event->height * 4u &&
                   event->data != NULL;
        case QW_PE_EVENT_UNDO:
        case QW_PE_EVENT_REDO:
            return event->instance_id == 0u && event->width == 0u &&
                   event->height == 0u && event->data_size == 0u &&
                   event->data == NULL;
        case QW_PE_EVENT_HISTORY_LIMIT:
            return event->instance_id == 0u && event->width == 0u &&
                   event->height == 0u &&
                   event->data_size <= QW_PDF_EDIT_HISTORY_MAX_LIMIT &&
                   event->data == NULL;
        default:
            return 0;
    }
}

QwStatus qw_pdf_edit_save_project(const QwPdfEdit *edit,
                                  QwBuffer *out_project, QwReport *report) {
    QwPdfEditHistoryInfo history;
    QwBuffer out;
    uint8_t header[QW_PDF_EDIT_PROJECT_HEADER_SIZE];
    uint8_t footer[QW_PDF_EDIT_PROJECT_FOOTER_SIZE];
    uint8_t *record = NULL;
    size_t index;
    size_t journal_size = 0u;
    size_t total_size;
    size_t payload_size;
    uint32_t crc;
    QwStatus status;

    if (out_project == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "out_project must be non-NULL");
    }
    memset(out_project, 0, sizeof(*out_project));
    if (edit == NULL || edit->base_pdf == NULL || edit->base_size == 0u) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "edit with a retained base PDF is required");
    }
    if (edit->event_count > QW_PDF_EDIT_PROJECT_MAX_EVENTS) {
        return qw_pe_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                          QW_PDF_EDIT_PROJECT_ERROR_LIMIT,
                          "editor journal exceeds the maximum event count");
    }
    if (edit->base_size >
        (size_t)QW_PDF_EDIT_PROJECT_MAX_SIZE - QW_PDF_EDIT_PROJECT_HEADER_SIZE -
            QW_PDF_EDIT_PROJECT_FOOTER_SIZE) {
        return qw_pe_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                          QW_PDF_EDIT_PROJECT_ERROR_LIMIT,
                          "base PDF is too large for the project format");
    }
    for (index = 0u; index < edit->event_count; index++) {
        const QwPeJournalEvent *event = &edit->events[index];
        size_t add;
        uint64_t payload_bytes =
            (event->type == QW_PE_EVENT_REPLACE ||
             event->type == QW_PE_EVENT_REPLACE_ALL)
                ? event->data_size
                : 0u;
        if (!qw_pe_event_fields_valid(event)) {
            return qw_pe_fail(report, QW_STATUS_ERR_INTERNAL,
                              QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                              "editor journal contains an invalid event");
        }
        if (journal_size > (size_t)QW_PDF_EDIT_PROJECT_MAX_SIZE -
                                QW_PDF_EDIT_PROJECT_EVENT_HEADER_SIZE ||
            payload_bytes >
                (uint64_t)((size_t)QW_PDF_EDIT_PROJECT_MAX_SIZE -
                           journal_size -
                           QW_PDF_EDIT_PROJECT_EVENT_HEADER_SIZE)) {
            return qw_pe_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                              QW_PDF_EDIT_PROJECT_ERROR_LIMIT,
                              "project journal exceeds the size limit");
        }
        add = (size_t)payload_bytes + QW_PDF_EDIT_PROJECT_EVENT_HEADER_SIZE;
        journal_size += add;
    }
    if (journal_size > (size_t)QW_PDF_EDIT_PROJECT_MAX_SIZE -
                           QW_PDF_EDIT_PROJECT_HEADER_SIZE -
                           QW_PDF_EDIT_PROJECT_FOOTER_SIZE -
                           edit->base_size) {
        return qw_pe_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                          QW_PDF_EDIT_PROJECT_ERROR_LIMIT,
                          "project blob exceeds the size limit");
    }
    total_size = QW_PDF_EDIT_PROJECT_HEADER_SIZE + edit->base_size +
                 journal_size + QW_PDF_EDIT_PROJECT_FOOTER_SIZE;
    payload_size = edit->base_size + journal_size +
                   QW_PDF_EDIT_PROJECT_FOOTER_SIZE;
    status = qw_pdf_edit_history_info(edit, &history);
    if (status != QW_STATUS_OK) {
        return qw_pe_fail(report, status, "pdf/edit_invalid_argument",
                          "cannot read editor history state");
    }

    qw_buffer_init(&out);
    if (qw_buffer_reserve(&out, total_size) != QW_STATUS_OK) {
        qw_buffer_free(&out);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot allocate the project output buffer");
    }
    memset(header, 0, sizeof(header));
    memcpy(header, QW_PDF_EDIT_PROJECT_MAGIC, 8u);
    qw_pe_write_u32(header + 8u, QW_PDF_EDIT_PROJECT_VERSION);
    qw_pe_write_u32(header + 12u, QW_PDF_EDIT_PROJECT_ENDIAN_MARKER);
    qw_pe_write_u32(header + 16u, QW_PDF_EDIT_PROJECT_HEADER_SIZE);
    qw_pe_write_u32(header + 20u, 0u);
    qw_pe_write_u64(header + 24u, (uint64_t)total_size);
    qw_pe_write_u64(header + 32u, (uint64_t)edit->base_size);
    qw_pe_write_u64(header + 40u, (uint64_t)edit->event_count);
    qw_pe_write_u64(header + 48u, (uint64_t)payload_size);
    qw_pe_write_u32(header + 56u, QW_PDF_EDIT_PROJECT_FOOTER_SIZE);
    qw_pe_write_u32(header + 60u,
                    (uint32_t)(sizeof(void *) * 8u));
    qw_pe_write_u32(header + 64u, 0u);
    qw_pe_write_u32(header + 68u, 0u);
    qw_pe_write_u64(header + 72u, 0u);

    record = (uint8_t *)calloc(1u, QW_PDF_EDIT_PROJECT_EVENT_HEADER_SIZE);
    if (record == NULL) {
        qw_buffer_free(&out);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot allocate the project event header");
    }
    if (qw_buffer_append(&out, header, sizeof(header)) != QW_STATUS_OK ||
        qw_buffer_append(&out, edit->base_pdf, edit->base_size) !=
            QW_STATUS_OK) {
        status = QW_STATUS_ERR_OUT_OF_MEMORY;
        goto fail;
    }
    for (index = 0u; index < edit->event_count; index++) {
        const QwPeJournalEvent *event = &edit->events[index];
        memset(record, 0, QW_PDF_EDIT_PROJECT_EVENT_HEADER_SIZE);
        qw_pe_write_u32(record + 0u, event->type);
        qw_pe_write_u32(record + 4u, event->width);
        qw_pe_write_u32(record + 8u, event->height);
        qw_pe_write_u32(record + 12u, 0u);
        qw_pe_write_u64(record + 16u, event->instance_id);
        qw_pe_write_u64(record + 24u, event->data_size);
        if (qw_buffer_append(&out, record,
                             QW_PDF_EDIT_PROJECT_EVENT_HEADER_SIZE) !=
                QW_STATUS_OK ||
            ((event->type == QW_PE_EVENT_REPLACE ||
              event->type == QW_PE_EVENT_REPLACE_ALL) &&
             event->data_size != 0u &&
             qw_buffer_append(&out, event->data,
                              (size_t)event->data_size) != QW_STATUS_OK)) {
            status = QW_STATUS_ERR_OUT_OF_MEMORY;
            goto fail;
        }
    }
    memset(footer, 0, sizeof(footer));
    qw_pe_write_u64(footer + 0u, (uint64_t)history.history_limit);
    qw_pe_write_u64(footer + 8u, (uint64_t)history.undo_depth);
    qw_pe_write_u64(footer + 16u, (uint64_t)history.redo_depth);
    qw_pe_write_u64(footer + 24u, (uint64_t)history.state_count);
    qw_pe_write_u64(footer + 32u, history.revision);
    qw_pe_write_u64(footer + 40u, history.next_revision);
    qw_pe_write_u64(footer + 48u, (uint64_t)history.dropped_state_count);
    qw_pe_write_u64(footer + 56u, (uint64_t)history.cleared_redo_count);
    if (qw_buffer_append(&out, footer, sizeof(footer)) != QW_STATUS_OK) {
        status = QW_STATUS_ERR_OUT_OF_MEMORY;
        goto fail;
    }
    if (out.size != total_size) {
        status = QW_STATUS_ERR_INTERNAL;
        goto fail;
    }
    crc = qw_pe_project_crc(out.data, out.size);
    qw_pe_write_u32(out.data + 64u, crc);
    free(record);
    *out_project = out;
    return QW_STATUS_OK;

fail:
    free(record);
    qw_buffer_free(&out);
    memset(out_project, 0, sizeof(*out_project));
    return qw_pe_fail(report, status,
                      status == QW_STATUS_ERR_OUT_OF_MEMORY
                          ? "internal/out_of_memory"
                          : QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                      "cannot serialize the edit project");
}

QwStatus qw_pdf_edit_open_project(const uint8_t *data, size_t size,
                                  const QwLimits *limits, QwReport *report,
                                  QwPdfEdit **out_edit) {
    uint32_t version;
    uint32_t endian;
    uint32_t header_size;
    uint32_t flags;
    uint32_t footer_size;
    uint32_t abi_word_bits;
    uint32_t stored_crc;
    uint64_t total_size;
    uint64_t base_size;
    uint64_t event_count;
    uint64_t payload_size;
    const uint8_t *base;
    const uint8_t *cursor;
    const uint8_t *journal_end;
    const uint8_t *footer;
    QwPdfEdit *edit = NULL;
    QwStatus status = QW_STATUS_OK;
    size_t index;

    if (out_edit != NULL) {
        *out_edit = NULL;
    }
    if (data == NULL || size == 0u || out_edit == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "project data, size and out_edit must be valid");
    }
    if (size < 8u) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          QW_PDF_EDIT_PROJECT_ERROR_TRUNCATED,
                          "project blob is shorter than its magic");
    }
    if (memcmp(data, QW_PDF_EDIT_PROJECT_MAGIC, 8u) != 0) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          QW_PDF_EDIT_PROJECT_ERROR_BAD_MAGIC,
                          "project blob has an unrecognized magic");
    }
    if (size < QW_PDF_EDIT_PROJECT_HEADER_SIZE) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          QW_PDF_EDIT_PROJECT_ERROR_TRUNCATED,
                          "project blob is shorter than its header");
    }
    if (size > (size_t)QW_PDF_EDIT_PROJECT_MAX_SIZE) {
        return qw_pe_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                          QW_PDF_EDIT_PROJECT_ERROR_LIMIT,
                          "project blob exceeds the supported size limit");
    }
    version = qw_pe_read_u32(data + 8u);
    if (version != QW_PDF_EDIT_PROJECT_VERSION) {
        return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          QW_PDF_EDIT_PROJECT_ERROR_UNSUPPORTED_VERSION,
                          "project format version is not supported");
    }
    endian = qw_pe_read_u32(data + 12u);
    if (endian != QW_PDF_EDIT_PROJECT_ENDIAN_MARKER) {
        return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          QW_PDF_EDIT_PROJECT_ERROR_UNSUPPORTED_ABI,
                          "project endianness does not match this reader");
    }
    header_size = qw_pe_read_u32(data + 16u);
    flags = qw_pe_read_u32(data + 20u);
    total_size = qw_pe_read_u64(data + 24u);
    base_size = qw_pe_read_u64(data + 32u);
    event_count = qw_pe_read_u64(data + 40u);
    payload_size = qw_pe_read_u64(data + 48u);
    footer_size = qw_pe_read_u32(data + 56u);
    abi_word_bits = qw_pe_read_u32(data + 60u);
    stored_crc = qw_pe_read_u32(data + 64u);
    if (header_size != QW_PDF_EDIT_PROJECT_HEADER_SIZE ||
        flags != 0u || qw_pe_read_u32(data + 68u) != 0u ||
        qw_pe_read_u64(data + 72u) != 0u) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                          "unsupported project header flags/reserved fields");
    }
    if (abi_word_bits != (uint32_t)(sizeof(void *) * 8u)) {
        return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          QW_PDF_EDIT_PROJECT_ERROR_UNSUPPORTED_ABI,
                          "project ABI word size does not match this reader");
    }
    if (footer_size != QW_PDF_EDIT_PROJECT_FOOTER_SIZE) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                          "project footer size is invalid");
    }
    if (total_size > (uint64_t)size) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          QW_PDF_EDIT_PROJECT_ERROR_TRUNCATED,
                          "project blob is shorter than its declared size");
    }
    if (total_size != (uint64_t)size) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                          "project blob has trailing bytes or a tampered "
                          "total size");
    }
    if (payload_size != total_size - QW_PDF_EDIT_PROJECT_HEADER_SIZE ||
        base_size == 0u || base_size > payload_size ||
        payload_size - base_size < QW_PDF_EDIT_PROJECT_FOOTER_SIZE) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                          "project payload/base/footer lengths are invalid");
    }
    if (event_count > QW_PDF_EDIT_PROJECT_MAX_EVENTS) {
        return qw_pe_fail(report, QW_STATUS_ERR_RESOURCE_LIMIT,
                          QW_PDF_EDIT_PROJECT_ERROR_LIMIT,
                          "project event count exceeds the supported limit");
    }
    if (stored_crc != qw_pe_project_crc(data, size)) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                          "project payload CRC does not match");
    }
    base = data + QW_PDF_EDIT_PROJECT_HEADER_SIZE;
    cursor = base + (size_t)base_size;
    journal_end = cursor + (size_t)(payload_size - base_size -
                                    QW_PDF_EDIT_PROJECT_FOOTER_SIZE);
    footer = journal_end;

    /* The base PDF is opened with caller limits; replay then runs the same
     * public operations that produced the original editor. */
    status = qw_pdf_edit_open(base, (size_t)base_size, limits, report, &edit);
    if (status != QW_STATUS_OK || edit == NULL) {
        if (edit != NULL) {
            qw_pdf_edit_close(edit);
        }
        if (report != NULL && !qw_report_failed(report)) {
            return qw_pe_fail(report, status != QW_STATUS_OK
                                          ? status
                                          : QW_STATUS_ERR_FORMAT,
                              QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                              "project base PDF could not be opened");
        }
        return status != QW_STATUS_OK ? status : QW_STATUS_ERR_FORMAT;
    }
    for (index = 0u; index < (size_t)event_count; index++) {
        uint32_t type;
        uint32_t width;
        uint32_t height;
        uint32_t reserved;
        uint64_t instance_id;
        uint64_t data_size;
        const uint8_t *event_data = NULL;
        const uint8_t *next;
        size_t payload_bytes = 0u;
        if ((size_t)(journal_end - cursor) <
            QW_PDF_EDIT_PROJECT_EVENT_HEADER_SIZE) {
            status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                QW_PDF_EDIT_PROJECT_ERROR_TRUNCATED,
                                "project journal ends inside an event header");
            goto replay_fail;
        }
        type = qw_pe_read_u32(cursor + 0u);
        width = qw_pe_read_u32(cursor + 4u);
        height = qw_pe_read_u32(cursor + 8u);
        reserved = qw_pe_read_u32(cursor + 12u);
        instance_id = qw_pe_read_u64(cursor + 16u);
        data_size = qw_pe_read_u64(cursor + 24u);
        next = cursor + QW_PDF_EDIT_PROJECT_EVENT_HEADER_SIZE;
        if (reserved != 0u) {
            status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                "project journal event has reserved data");
            goto replay_fail;
        }
        if (type == QW_PE_EVENT_REPLACE || type == QW_PE_EVENT_REPLACE_ALL) {
            uint64_t expected;
            if (width == 0u || height == 0u ||
                (uint64_t)width * (uint64_t)height > (uint64_t)SIZE_MAX / 4u) {
                status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                    QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                    "project replace event dimensions are "
                                    "invalid");
                goto replay_fail;
            }
            expected = (uint64_t)width * (uint64_t)height * 4u;
            if (data_size != expected ||
                data_size > (uint64_t)(journal_end - next)) {
                status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                    data_size > (uint64_t)(journal_end - next)
                                        ? QW_PDF_EDIT_PROJECT_ERROR_TRUNCATED
                                        : QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                    "project replace event data length is "
                                    "invalid");
                goto replay_fail;
            }
            event_data = next;
            payload_bytes = (size_t)data_size;
        } else if (type == QW_PE_EVENT_GRAYSCALE ||
                   type == QW_PE_EVENT_DELETE) {
            if (width != 0u || height != 0u || data_size != 0u) {
                status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                    QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                    "project draw event carries unexpected "
                                    "fields");
                goto replay_fail;
            }
        } else if (type == QW_PE_EVENT_UNDO || type == QW_PE_EVENT_REDO) {
            if (instance_id != 0u || width != 0u || height != 0u ||
                data_size != 0u) {
                status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                    QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                    "project history event carries "
                                    "unexpected fields");
                goto replay_fail;
            }
        } else if (type == QW_PE_EVENT_HISTORY_LIMIT) {
            if (instance_id != 0u || width != 0u || height != 0u ||
                data_size > QW_PDF_EDIT_HISTORY_MAX_LIMIT) {
                status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                    QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                    "project history-limit event is invalid");
                goto replay_fail;
            }
        } else {
            status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                QW_PDF_EDIT_PROJECT_ERROR_INVALID_EVENT,
                                "project journal contains an unknown event "
                                "type");
            goto replay_fail;
        }
        if ((size_t)(journal_end - next) < payload_bytes) {
            status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                QW_PDF_EDIT_PROJECT_ERROR_TRUNCATED,
                                "project event data exceeds the journal");
            goto replay_fail;
        }
        cursor = next + payload_bytes;
        switch (type) {
            case QW_PE_EVENT_GRAYSCALE:
                status = qw_pdf_edit_grayscale(edit, instance_id, NULL, NULL);
                break;
            case QW_PE_EVENT_REPLACE: {
                QwPdfEditRgba8 block;
                memset(&block, 0, sizeof(block));
                block.width = width;
                block.height = height;
                block.pixels = event_data;
                block.size = (size_t)data_size;
                status = qw_pdf_edit_replace_draw_rgba8(
                    edit, instance_id, &block, NULL, NULL);
                break;
            }
            case QW_PE_EVENT_DELETE:
                status = qw_pdf_edit_delete_draw(edit, instance_id, NULL, NULL);
                break;
            case QW_PE_EVENT_REPLACE_ALL: {
                QwPdfEditRgba8 block;
                memset(&block, 0, sizeof(block));
                block.width = width;
                block.height = height;
                block.pixels = event_data;
                block.size = (size_t)data_size;
                status = qw_pdf_edit_replace_all_rgba8(
                    edit, instance_id, &block, NULL, NULL);
                break;
            }
            case QW_PE_EVENT_UNDO:
                status = qw_pdf_edit_undo(edit, NULL);
                break;
            case QW_PE_EVENT_REDO:
                status = qw_pdf_edit_redo(edit, NULL);
                break;
            case QW_PE_EVENT_HISTORY_LIMIT:
                status = qw_pdf_edit_set_history_limit(
                    edit, (size_t)data_size, NULL);
                break;
            default:
                status = QW_STATUS_ERR_FORMAT;
                break;
        }
        if (status != QW_STATUS_OK) {
            if (status == QW_STATUS_ERR_OUT_OF_MEMORY) {
                (void)qw_pe_fail(report, status, "internal/out_of_memory",
                                 "out of memory replaying project journal");
            } else {
                (void)qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                 QW_PDF_EDIT_PROJECT_ERROR_INVALID_EVENT,
                                 "a project journal event could not be "
                                 "replayed");
            }
            goto replay_fail;
        }
    }
    if (cursor != journal_end) {
        status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                            QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                            "project journal has trailing unconsumed bytes");
        goto replay_fail;
    }
    {
        QwPdfEditHistoryInfo actual;
        QwPdfEditHistoryInfo expected;
        memset(&expected, 0, sizeof(expected));
        expected.history_limit = (size_t)qw_pe_read_u64(footer + 0u);
        expected.undo_depth = (size_t)qw_pe_read_u64(footer + 8u);
        expected.redo_depth = (size_t)qw_pe_read_u64(footer + 16u);
        expected.state_count = (size_t)qw_pe_read_u64(footer + 24u);
        expected.revision = qw_pe_read_u64(footer + 32u);
        expected.next_revision = qw_pe_read_u64(footer + 40u);
        expected.dropped_state_count = (size_t)qw_pe_read_u64(footer + 48u);
        expected.cleared_redo_count = (size_t)qw_pe_read_u64(footer + 56u);
        if (qw_pdf_edit_history_info(edit, &actual) != QW_STATUS_OK ||
            edit->event_count != (size_t)event_count ||
            memcmp(&actual, &expected, sizeof(actual)) != 0) {
            status = qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                QW_PDF_EDIT_PROJECT_ERROR_CORRUPT,
                                "project history footer does not match the "
                                "replayed journal state");
            goto replay_fail;
        }
    }
    *out_edit = edit;
    return QW_STATUS_OK;

replay_fail:
    if (edit != NULL) {
        qw_pdf_edit_close(edit);
    }
    if (out_edit != NULL) {
        *out_edit = NULL;
    }
    return status;
}
