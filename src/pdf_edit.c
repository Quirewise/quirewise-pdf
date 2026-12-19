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

struct QwPdfEdit {
    QwArena *arena;
    QwPdfDocument *document;
    QwPdfEditDraw *draws;
    size_t draw_count;
    size_t draw_capacity;
    int draws_valid;
};

/* --------------------------------------------------------- diagnostics ---- */

static QwStatus qw_pe_fail(QwReport *report, QwStatus status, const char *code,
                           const char *message) {
    if (report != NULL) {
        qw_report_add_error(report, status, code, message);
    }
    return status;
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
    status = qw_pe_rebuild(edit, report);
    if (status != QW_STATUS_OK) {
        free(edit->draws);
        qw_pdf_close(document);
        qw_arena_destroy(arena);
        return qw_pe_fail(report, status,
                          status == QW_STATUS_ERR_OUT_OF_MEMORY
                              ? "internal/out_of_memory"
                              : "pdf/edit_open_failed",
                          "cannot enumerate the document's direct image draws");
    }
    *out_edit = edit;
    return QW_STATUS_OK;
}

void qw_pdf_edit_close(QwPdfEdit *edit) {
    if (edit == NULL) {
        return;
    }
    free(edit->draws);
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
 * Choose a fresh resource name. When the original token was a plain regular
 * name we keep the replacement exactly as long as the token it replaces
 * (desired_length = token_size - 1), so image COW never shifts later content
 * bytes or text-source offsets. Extremely long names fall back to a short
 * unique ImEditN name.
 */
static int qw_pe_choose_resource_name(const QwPdfDict *xobjects,
                                      size_t desired_length, char *out,
                                      size_t capacity) {
    static const char digits[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    size_t suffix;
    if (desired_length >= 1u && desired_length <= 40u) {
        for (suffix = 1u; suffix < 36u * 36u * 36u * 36u; suffix++) {
            char candidate[64];
            char encoded[64];
            size_t n = 0u;
            size_t value = suffix;
            size_t i;
            do {
                encoded[n++] = digits[value % 36u];
                value /= 36u;
            } while (value != 0u && n < sizeof(encoded));
            if (n + 1u > desired_length ||
                desired_length + 1u > sizeof(candidate)) {
                break; /* no more candidates can fit this length */
            }
            memset(candidate, '0', desired_length);
            candidate[0] = 'Q';
            for (i = 0u; i < n; i++) {
                candidate[desired_length - 1u - i] = encoded[i];
            }
            candidate[desired_length] = '\0';
            if (qw_pe_dict_find(xobjects, candidate) < 0) {
                if (desired_length + 1u > capacity) {
                    return 0;
                }
                strcpy(out, candidate);
                return 1;
            }
        }
    }
    for (suffix = 1u; suffix < 100000u; suffix++) {
        char candidate[48];
        snprintf(candidate, sizeof(candidate), "ImEdit%zu", suffix);
        if (qw_pe_dict_find(xobjects, candidate) < 0) {
            if (strlen(candidate) + 1u > capacity) {
                return 0;
            }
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

QwStatus qw_pdf_edit_grayscale(QwPdfEdit *edit, uint64_t instance_id,
                               QwPdfEditChange *out_change,
                               QwReport *report) {
    QwPdfDocument *document;
    QwPdfEditDraw draw;
    QwPdfEditDraw *found = NULL;
    uint8_t *pixels = NULL;
    size_t pixel_size = 0u;
    uint8_t *gray_pixels = NULL;
    size_t index;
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
    QwStatus status;

    if (edit == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument", "edit must be non-NULL");
    }
    document = edit->document;
    memset(&change, 0, sizeof(change));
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
    if (target_stream == NULL || target_stream->object_number !=
                                     draw.content_object) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_content_unsupported",
                          "the draw no longer matches its content stream");
    }
    qw_buffer_init(&decoded_stream);
    if (!qw_pe_read_stream_decoded(document, target_stream, &decoded_stream)) {
        qw_buffer_free(&decoded_stream);
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_decode_failed",
                          "cannot decode the target content stream");
    }
    if (draw.content_offset >= decoded_stream.size ||
        decoded_stream.data[draw.content_offset] != '/') {
        qw_buffer_free(&decoded_stream);
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_content_unsupported",
                          "the recorded draw offset is not a name token");
    }
    memset(&lexer, 0, sizeof(lexer));
    lexer.data = decoded_stream.data;
    lexer.size = decoded_stream.size;
    lexer.position = draw.content_offset;
    lexer.arena = edit->arena;
    token_name = qw_pdf_read_name(&lexer);
    token_size = lexer.position - draw.content_offset;
    if (token_name == NULL || draw.resource_name == NULL ||
        strcmp(token_name, draw.resource_name) != 0 || token_size == 0u) {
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
                          "pdf/edit_content_unsupported",
                          "cannot allocate a fresh XObject resource name");
    }

    /* Build every replacement object before changing the live page. */
    new_image = qw_pe_new_image_stream(edit, draw.width, draw.height,
                                       draw.components, gray_pixels,
                                       pixel_size);
    if (new_image == NULL) {
        qw_buffer_free(&decoded_stream);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot allocate the edited image XObject");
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
    if (draw.content_offset > 0u) {
        if (qw_buffer_append(&new_content_buffer, decoded_stream.data,
                             draw.content_offset) != QW_STATUS_OK) {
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
                         decoded_stream.data + draw.content_offset + token_size,
                         decoded_stream.size - draw.content_offset -
                             token_size) != QW_STATUS_OK) {
        qw_buffer_free(&new_content_buffer);
        qw_buffer_free(&decoded_stream);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot build the edited content stream");
    }
    new_content_size = new_content_buffer.size;
    new_content_bytes = (uint8_t *)qw_arena_alloc(edit->arena,
                                                  new_content_size, 1);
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

    new_content_stream = qw_pe_new_stream(edit, new_content_bytes,
                                          new_content_size);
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
        new_contents->value.array.items[draw.content_index] =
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
    /* Register in a dependency-safe order; failures here leave the live page
     * untouched (only unreachable arena objects may remain). */
    if ((status = (QwStatus)qw_pe_register_object(edit, new_image)) !=
            QW_STATUS_OK ||
        (status = (QwStatus)qw_pe_register_object(edit, new_xobjects)) !=
            QW_STATUS_OK ||
        (status = (QwStatus)qw_pe_register_object(edit, new_resources)) !=
            QW_STATUS_OK ||
        (status = (QwStatus)qw_pe_register_object(edit, new_content_stream)) !=
            QW_STATUS_OK ||
        (original_contents->kind == QW_PDF_ARRAY &&
         (status = (QwStatus)qw_pe_register_object(edit, new_contents)) !=
             QW_STATUS_OK) ||
        (status = (QwStatus)qw_pe_register_object(edit, new_page)) !=
            QW_STATUS_OK) {
        return qw_pe_fail(report, status,
                          status == QW_STATUS_ERR_OUT_OF_MEMORY
                              ? "internal/out_of_memory"
                              : "pdf/edit_write_failed",
                          "cannot register the edited objects");
    }

    /* Commit the mutation: swap only the target page's page dict/resources
     * and content buffer. Every unselected page/object stays as it was. */
    page->dict = new_page;
    page->resources = new_resources;
    (void)qw_pe_refresh_page_content(edit, page);

    change.instance_id = instance_id;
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
    change.content_offset = draw.content_offset;
    if (out_change != NULL) {
        *out_change = change;
    }
    edit->draws_valid = 0;
    status = qw_pe_rebuild(edit, report);
    if (status != QW_STATUS_OK) {
        /* The mutation is committed; do not report the edit as failed after
         * changing the document. Draw enumeration will be retried lazily on
         * the next query (the count/order is unchanged by an edit). */
        edit->draws_valid = 0;
    }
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
