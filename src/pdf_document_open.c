#include <math.h>
#include <stdio.h>
#include <stdint.h>
#if defined(_WIN32)
#include <windows.h>
#endif
#include <stdlib.h>
#include <string.h>

#include "pdf_object_private.h"

/* ------------------------------------------------------------- pages ----- */

static int qw_pdf_push_page(QwPdfDocument *document, QwPdfPage *page) {
    if (document->page_count == document->page_capacity) {
        size_t capacity = document->page_capacity ? document->page_capacity * 2u : 16u;
        QwPdfPage *grown = (QwPdfPage *)qw_arena_zalloc(
            document->arena, capacity * sizeof(QwPdfPage), sizeof(void *));
        if (grown == NULL) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        if (document->pages != NULL) {
            memcpy(grown, document->pages,
                   document->page_count * sizeof(QwPdfPage));
        }
        document->pages = grown;
        document->page_capacity = capacity;
    }
    document->pages[document->page_count++] = *page;
    return QW_STATUS_OK;
}

static int qw_pdf_append_content(QwPdfDocument *document, QwPdfObj *contents,
                                 QwBuffer *out) {
    QwBuffer decoded;
    QwError error;
    int status;

    contents = qw_pdf_resolve(document, contents);
    if (contents == NULL) {
        return QW_STATUS_OK;
    }
    qw_error_clear(&error);
    if (contents->kind == QW_PDF_STREAM) {
        qw_buffer_init(&decoded);
        status = qw_pdf_stream_decode(document, contents, &decoded, &error);
        if (status != QW_STATUS_OK) {
            qw_buffer_free(&decoded);
            if (status == QW_STATUS_ERR_UNSUPPORTED && document->report != NULL) {
                qw_report_add_warning(document->report, "pdf/content_filter",
                                      "a page content stream uses an unsupported filter",
                                      NULL);
            }
            return status == QW_STATUS_ERR_UNSUPPORTED ? QW_STATUS_OK : status;
        }
        if (qw_buffer_append(out, decoded.data, decoded.size) != QW_STATUS_OK) {
            qw_buffer_free(&decoded);
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        qw_buffer_free(&decoded);
        qw_buffer_append_byte(out, '\n');
        return QW_STATUS_OK;
    }
    if (contents->kind == QW_PDF_ARRAY) {
        size_t i;
        for (i = 0; i < contents->value.array.count; i++) {
            status = qw_pdf_append_content(document,
                                           contents->value.array.items[i], out);
            if (status != QW_STATUS_OK) {
                return status;
            }
        }
    }
    return QW_STATUS_OK;
}

static int qw_pdf_collect_pages(QwPdfDocument *document, QwPdfObj *node,
                                QwPdfObj *inherited_media,
                                QwPdfObj *inherited_crop,
                                QwPdfObj *inherited_resources,
                                long long inherited_rotate, int depth) {
    QwPdfObj *type;
    QwPdfObj *kids;
    QwPdfObj *media = inherited_media;
    QwPdfObj *crop = inherited_crop;
    QwPdfObj *resources = inherited_resources;
    long long rotate = inherited_rotate;

    node = qw_pdf_resolve(document, node);
    if (node == NULL || node->kind != QW_PDF_DICT || depth > 64) {
        return QW_STATUS_OK;
    }
    if (document->limits.max_pages > 0 &&
        document->page_count >= document->limits.max_pages) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    type = qw_pdf_dict_get(document, node, "Type");
    {
        const char *type_name = qw_pdf_obj_name(document, type);
        QwPdfObj *local;
        local = qw_pdf_dict_get(document, node, "MediaBox");
        if (local != NULL) {
            media = local;
        }
        local = qw_pdf_dict_get(document, node, "CropBox");
        if (local != NULL) {
            crop = local;
        }
        local = qw_pdf_dict_get(document, node, "Resources");
        if (local != NULL) {
            resources = local;
        }
        local = qw_pdf_dict_get(document, node, "Rotate");
        if (local != NULL) {
            rotate = qw_pdf_obj_int(document, local, rotate);
        }
        if (type_name != NULL && strcmp(type_name, "Page") == 0) {
            QwPdfPage page;
            QwPdfObj *box[4];
            size_t i;
            memset(&page, 0, sizeof(page));
            page.dict = node;
            page.resources = resources;
            page.rotate = (int)rotate;
            page.media_x0 = 0;
            page.media_y0 = 0;
            page.media_x1 = 612;
            page.media_y1 = 792;
            if (media != NULL && media->kind == QW_PDF_ARRAY &&
                media->value.array.count == 4) {
                for (i = 0; i < 4; i++) {
                    box[i] = qw_pdf_array_get(document, media, i);
                }
                page.media_x0 = qw_pdf_obj_number(document, box[0], 0);
                page.media_y0 = qw_pdf_obj_number(document, box[1], 0);
                page.media_x1 = qw_pdf_obj_number(document, box[2], 612);
                page.media_y1 = qw_pdf_obj_number(document, box[3], 792);
            }
            /* The CropBox is the visible page rectangle when it is present
             * (matching MuPDF's page geometry). */
            if (crop != NULL && crop->kind == QW_PDF_ARRAY &&
                crop->value.array.count == 4) {
                double crop_x0;
                double crop_y0;
                double crop_x1;
                double crop_y1;
                for (i = 0; i < 4; i++) {
                    box[i] = qw_pdf_array_get(document, crop, i);
                }
                crop_x0 = qw_pdf_obj_number(document, box[0], page.media_x0);
                crop_y0 = qw_pdf_obj_number(document, box[1], page.media_y0);
                crop_x1 = qw_pdf_obj_number(document, box[2], page.media_x1);
                crop_y1 = qw_pdf_obj_number(document, box[3], page.media_y1);
                if (crop_x1 > crop_x0 && crop_y1 > crop_y0) {
                    page.has_crop = 1;
                    page.crop_x0 = crop_x0;
                    page.crop_y0 = crop_y0;
                    page.crop_x1 = crop_x1;
                    page.crop_y1 = crop_y1;
                }
            }
            qw_buffer_init(&page.content);
            /* While a document is locked its streams are still encrypted:
             * geometry stays readable, content does not. */
            if (!document->encrypted || qw_pdf_crypt_ready(document)) {
                if (qw_pdf_append_content(
                        document, qw_pdf_dict_get(document, node, "Contents"),
                        &page.content) != QW_STATUS_OK) {
                    qw_buffer_free(&page.content);
                    return QW_STATUS_ERR_FORMAT;
                }
            }
            {
                int push_status = qw_pdf_push_page(document, &page);
                if (push_status != QW_STATUS_OK) {
                    qw_buffer_free(&page.content);
                }
                return push_status;
            }
        }
        kids = qw_pdf_dict_get(document, node, "Kids");
        if (kids != NULL && kids->kind == QW_PDF_ARRAY) {
            size_t i;
            for (i = 0; i < kids->value.array.count; i++) {
                int status = qw_pdf_collect_pages(
                    document, kids->value.array.items[i], media, crop,
                    resources, rotate, depth + 1);
                if (status != QW_STATUS_OK) {
                    return status;
                }
            }
        }
    }
    return QW_STATUS_OK;
}

/* -------------------------------------------------------------- repair --- */

/* R3: rebuild the page list from orphan /Type /Page objects. */
static int qw_pdf_rebuild_page_tree(QwPdfDocument *document) {
    size_t i;
    size_t added = 0;
    for (i = 0; i < document->object_capacity; i++) {
        QwPdfObj *object = document->objects[i];
        QwPdfObj *type;
        QwPdfPage page;
        QwPdfObj *box[4];
        size_t b;
        const char *type_name;
        if (object == NULL || object->kind != QW_PDF_DICT) {
            continue;
        }
        type = qw_pdf_dict_get(document, object, "Type");
        type_name = qw_pdf_obj_name(document, type);
        if (type_name == NULL || strcmp(type_name, "Page") != 0) {
            continue;
        }
        memset(&page, 0, sizeof(page));
        page.dict = object;
        page.resources = qw_pdf_dict_get(document, object, "Resources");
        if (page.resources == NULL && document->root != NULL) {
            page.resources = qw_pdf_dict_get(document, document->root, "Resources");
        }
        page.media_x0 = 0;
        page.media_y0 = 0;
        page.media_x1 = 612;
        page.media_y1 = 792;
        {
            QwPdfObj *media = qw_pdf_dict_get(document, object, "MediaBox");
            if (media != NULL && media->kind == QW_PDF_ARRAY &&
                media->value.array.count == 4) {
                for (b = 0; b < 4; b++) {
                    box[b] = qw_pdf_array_get(document, media, b);
                }
                page.media_x0 = qw_pdf_obj_number(document, box[0], 0);
                page.media_y0 = qw_pdf_obj_number(document, box[1], 0);
                page.media_x1 = qw_pdf_obj_number(document, box[2], 612);
                page.media_y1 = qw_pdf_obj_number(document, box[3], 792);
            }
        }
        {
            QwPdfObj *rotate = qw_pdf_dict_get(document, object, "Rotate");
            page.rotate = (int)qw_pdf_obj_int(document, rotate, 0);
        }
        qw_buffer_init(&page.content);
        if (qw_pdf_append_content(document,
                                  qw_pdf_dict_get(document, object, "Contents"),
                                  &page.content) != QW_STATUS_OK) {
            qw_buffer_free(&page.content);
            continue;
        }
        if (qw_pdf_push_page(document, &page) != QW_STATUS_OK) {
            qw_buffer_free(&page.content);
            break;
        }
        added++;
    }
    if (added == 0) {
        return 0;
    }
    if (document->report != NULL) {
        char detail[128];
        snprintf(detail, sizeof(detail),
                 "rebuilt the page tree from %llu orphan page object(s)",
                 (unsigned long long)added);
        qw_report_add_warning(document->report, "pdf/pages_rebuilt", detail,
                              NULL);
        qw_report_add_repair_action(document->report, QW_REPAIR_R3,
                                    QW_DAMAGE_STRUCTURE,
                                    "pdf/rebuild_page_tree", detail, 0.8, 1);
    }
    return 1;
}


static int qw_pdf_scan_objects(QwPdfDocument *document) {
    size_t i;
    size_t found = 0;
    for (i = 0; i + 8u < document->size; i++) {
        size_t cursor = i;
        long long number = 0;
        long long generation = 0;
        int digits = 0;
        if (document->data[cursor] < '0' || document->data[cursor] > '9') {
            continue;
        }
        if (cursor > 0 && qw_pdf_is_regular(document->data[cursor - 1u])) {
            continue;
        }
        while (cursor < document->size && document->data[cursor] >= '0' &&
               document->data[cursor] <= '9' && digits < 10) {
            number = number * 10 + (document->data[cursor] - '0');
            cursor++;
            digits++;
        }
        if (digits == 0 || cursor >= document->size ||
            !qw_pdf_is_whitespace(document->data[cursor])) {
            continue;
        }
        {
            QwPdfLexer lexer;
            lexer.document = document;
            lexer.position = cursor;
            lexer.depth = 0;
            qw_pdf_skip_whitespace(&lexer);
            if (!qw_pdf_parse_integer(&lexer, &generation)) {
                continue;
            }
            qw_pdf_skip_whitespace(&lexer);
            if (!qw_pdf_match_keyword(&lexer, "obj")) {
                continue;
            }
            if (number < 0 || (size_t)number > 2000000) {
                continue;
            }
            if (qw_pdf_ensure_objects(document, (size_t)number) != QW_STATUS_OK ||
                qw_pdf_ensure_xref(document, (size_t)number) != QW_STATUS_OK) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            if (document->objects[number] == NULL) {
                if (qw_pdf_parse_indirect(document, i) == QW_STATUS_OK) {
                    found++;
                    document->xref[number].type = 1;
                    document->xref[number].offset = i;
                }
            }
            i = cursor;
        }
    }
    document->repaired_objects = found;
    return found > 0 ? QW_STATUS_OK : QW_STATUS_ERR_FORMAT;
}

/* --------------------------------------------------------------- open ---- */

static size_t qw_pdf_find_startxref(QwPdfDocument *document) {
    size_t start = document->size > 4096u ? document->size - 4096u : 0;
    size_t position = document->size;
    while (position > start) {
        position--;
        if (position + 9u <= document->size &&
            memcmp(document->data + position, "startxref", 9u) == 0) {
            QwPdfLexer lexer;
            long long offset = 0;
            lexer.document = document;
            lexer.position = position + 9u;
            lexer.depth = 0;
            qw_pdf_skip_whitespace(&lexer);
            if (qw_pdf_parse_integer(&lexer, &offset) && offset >= 0) {
                return (size_t)offset;
            }
            return (size_t)-1;
        }
    }
    return (size_t)-1;
}


static int qw_pdf_parse_xref_stream(QwPdfDocument *document, QwPdfObj *stream) {
    QwPdfObj *lengths;
    QwPdfObj *index_object;
    QwBuffer decoded;
    QwError error;
    size_t widths[3] = {0, 0, 0};
    size_t row_width = 0;
    size_t count = 0;
    size_t i;
    int status;

    lengths = qw_pdf_stream_dict_get(document, stream, "W");
    if (lengths == NULL || lengths->kind != QW_PDF_ARRAY ||
        lengths->value.array.count < 3) {
        return QW_STATUS_ERR_FORMAT;
    }
    for (i = 0; i < 3; i++) {
        widths[i] = (size_t)qw_pdf_obj_int(document,
                                           qw_pdf_array_get(document, lengths, i), 0);
        if (widths[i] > 8) {
            return QW_STATUS_ERR_FORMAT;
        }
        row_width += widths[i];
    }
    if (row_width == 0) {
        return QW_STATUS_ERR_FORMAT;
    }
    qw_error_clear(&error);
    qw_buffer_init(&decoded);
    status = qw_pdf_stream_decode(document, stream, &decoded, &error);
    if (status != QW_STATUS_OK) {
        qw_buffer_free(&decoded);
        return status;
    }
    count = decoded.size / row_width;
    index_object = qw_pdf_stream_dict_get(document, stream, "Index");
    /* An omitted /Index is equivalent to [0 /Size]. Both forms must
     * preserve type 2 entries, even if the catalog itself is uncompressed. */
    {
        int indexed = index_object != NULL && index_object->kind == QW_PDF_ARRAY;
        size_t pairs = indexed ? index_object->value.array.count / 2u : 1u;
        size_t entity = 0;
        for (i = 0; i < pairs; i++) {
            size_t first = indexed ? (size_t)qw_pdf_obj_int(
                document, qw_pdf_array_get(document, index_object, i * 2u), 0) : 0;
            size_t entries = indexed ? (size_t)qw_pdf_obj_int(
                document, qw_pdf_array_get(document, index_object, i * 2u + 1u), 0)
                : (size_t)qw_pdf_obj_int(document,
                    qw_pdf_stream_dict_get(document, stream, "Size"), (long long)count);
            size_t j;
            for (j = 0; j < entries && entity < count; j++, entity++) {
                size_t number = first + j;
                size_t type = widths[0] == 0 ? 1u : 0u;
                size_t offset = 0;
                size_t field = entity * row_width;
                size_t k;
                for (k = 0; k < widths[0]; k++) {
                    type = type * 256u + decoded.data[field++];
                }
                for (k = 0; k < widths[1]; k++) {
                    offset = offset * 256u + decoded.data[field++];
                }
                if (qw_pdf_ensure_xref(document, number) != QW_STATUS_OK ||
                    document->xref[number].type != 0) {
                    continue;
                }
                if (type == 1 && offset > 0) {
                    document->xref[number].type = 1;
                    document->xref[number].offset = offset;
                } else if (type == 2) {
                    size_t object_index = 0;
                    for (k = 0; k < widths[2]; k++) {
                        object_index = object_index * 256u + decoded.data[field++];
                    }
                    document->xref[number].type = 2;
                    document->xref[number].stream = offset;
                    document->xref[number].index = object_index;
                }
            }
        }
    }
    qw_buffer_free(&decoded);
    return QW_STATUS_OK;
}

static int qw_pdf_load_xref_chain(QwPdfDocument *document, size_t offset) {
    QwPdfObj *trailer = NULL;
    int depth = 0;
    while (offset != (size_t)-1 && depth < 64) {
        QwPdfLexer lexer;
        QwPdfObj *section;
        lexer.document = document;
        lexer.position = offset;
        lexer.depth = 0;
        qw_pdf_skip_whitespace(&lexer);
        if (lexer.position < document->size &&
            qw_pdf_match_keyword(&lexer, "xref")) {
            section = qw_pdf_parse_xref_section(document, offset, depth);
        } else {
            section = NULL;
        }
        if (section == NULL) {
            int status = qw_pdf_parse_indirect(document, offset);
            if (status != QW_STATUS_OK) {
                return QW_STATUS_ERR_FORMAT;
            }
            section = document->last_parsed;
            if (section != NULL && section->kind == QW_PDF_STREAM) {
                QwPdfObj *type = qw_pdf_stream_dict_get(document, section, "Type");
                if (qw_pdf_obj_name(document, type) != NULL &&
                    strcmp(qw_pdf_obj_name(document, type), "XRef") == 0) {
                    qw_pdf_parse_xref_stream(document, section);
                }
            }
        }
        if (section == NULL || (section->kind != QW_PDF_DICT &&
                                section->kind != QW_PDF_STREAM)) {
            return QW_STATUS_ERR_FORMAT;
        }
        if (trailer == NULL) {
            trailer = section;
        }
        {
            QwPdfObj *prev = qw_pdf_dict_get(document, section, "Prev");
            if (prev != NULL && prev->kind == QW_PDF_INT &&
                prev->value.integer >= 0) {
                offset = (size_t)prev->value.integer;
            } else {
                break;
            }
        }
        depth++;
    }
    document->trailer = trailer;
    return trailer != NULL ? QW_STATUS_OK : QW_STATUS_ERR_FORMAT;
}

static int qw_pdf_load_object_streams(QwPdfDocument *document) {
    size_t i;
    for (i = 0; i < document->object_capacity; i++) {
        QwPdfObj *object = document->objects[i];
        QwPdfObj *type;
        QwBuffer decoded;
        QwError error;
        size_t count;
        size_t first;
        size_t index;
        QwPdfLexer lexer;
        uint8_t *saved_data;
        size_t saved_size;

        if (object == NULL || object->kind != QW_PDF_STREAM) {
            continue;
        }
        type = qw_pdf_stream_dict_get(document, object, "Type");
        if (qw_pdf_obj_name(document, type) == NULL ||
            strcmp(qw_pdf_obj_name(document, type), "ObjStm") != 0) {
            continue;
        }
        count = (size_t)qw_pdf_obj_int(
            document, qw_pdf_stream_dict_get(document, object, "N"), 0);
        first = (size_t)qw_pdf_obj_int(
            document, qw_pdf_stream_dict_get(document, object, "First"), 0);
        if (count == 0 || first >= 0x7FFFFFFFu) {
            continue;
        }
        qw_error_clear(&error);
        qw_buffer_init(&decoded);
        if (qw_pdf_stream_decode(document, object, &decoded, &error) !=
            QW_STATUS_OK) {
            qw_buffer_free(&decoded);
            continue;
        }
        /* Object stream bodies are addressed inside the decoded buffer, so the
         * lexer has to see that buffer while they are parsed. */
        saved_data = document->data;
        saved_size = document->size;
        document->data = decoded.data;
        document->size = decoded.size;
        lexer.document = document;
        lexer.position = 0;
        lexer.depth = 0;
        {
            QwPdfLexer header;
            header.document = document;
            header.position = 0;
            header.depth = 0;
            for (index = 0; index < count; index++) {
                long long number = 0;
                long long offset = 0;
                qw_pdf_skip_whitespace(&header);
                if (!qw_pdf_parse_integer(&header, &number)) {
                    break;
                }
                qw_pdf_skip_whitespace(&header);
                if (!qw_pdf_parse_integer(&header, &offset)) {
                    break;
                }
                if (number < 0 || offset < 0) {
                    break;
                }
                {
                    size_t object_number = (size_t)number;
                    size_t object_offset = first + (size_t)offset;
                    QwPdfObj *value;
                    if (object_offset >= decoded.size) {
                        continue;
                    }
                    lexer.position = object_offset;
                    value = qw_pdf_parse_value(&lexer, 0);
                    if (value != NULL &&
                        qw_pdf_ensure_objects(document, object_number) ==
                            QW_STATUS_OK) {
                        if (object_number >= document->xref_capacity) {
                            qw_pdf_ensure_xref(document, object_number);
                        }
                        value->object_number = number;
                        value->generation = 0;
                        if (!qw_pdf_crypt_decrypt_tree(document, value, number,
                                                       0)) {
                            break;
                        }
                        if (document->objects[object_number] == NULL) {
                            document->objects[object_number] = value;
                            if (object_number < document->xref_capacity) {
                                document->xref[object_number].type = 2;
                            }
                        }
                    }
                }
            }
        }
        document->data = saved_data;
        document->size = saved_size;
        qw_buffer_free(&decoded);
    }
    return QW_STATUS_OK;
}

static int qw_pdf_load_all_object_streams(QwPdfDocument *document) {
    size_t i;
    for (i = 0; i < document->xref_capacity; i++) {
        QwPdfObj *object;
        QwPdfObj *type;
        if (document->xref[i].type != 1 || document->xref[i].offset == 0) {
            continue;
        }
        (void)qw_pdf_ensure_object(document, i);
        object = document->objects[i];
        if (object == NULL || object->kind != QW_PDF_STREAM) {
            continue;
        }
        type = qw_pdf_stream_dict_get(document, object, "Type");
        if (qw_pdf_obj_name(document, type) != NULL &&
            strcmp(qw_pdf_obj_name(document, type), "ObjStm") == 0) {
            (void)qw_pdf_load_one_object_stream(document, i);
        }
    }
    return QW_STATUS_OK;
}

int qw_pdf_load_one_object_stream(QwPdfDocument *document,
                                         size_t stream_number) {
    QwPdfObj *object;
    QwPdfObj *type;
    QwBuffer decoded;
    QwError error;
    size_t count;
    size_t first;
    size_t index;
    QwPdfLexer lexer;
    uint8_t *saved_data;
    size_t saved_size;

    if (stream_number >= document->xref_capacity) {
        return QW_STATUS_ERR_FORMAT;
    }
    if (document->objects[stream_number] == NULL &&
        document->xref[stream_number].type == 1) {
        (void)qw_pdf_parse_indirect(document,
                                    document->xref[stream_number].offset);
    }
    if (document->xref[stream_number].loaded) {
        return QW_STATUS_OK;
    }
    object = document->objects[stream_number];
    if (object == NULL || object->kind != QW_PDF_STREAM) {
        return QW_STATUS_ERR_FORMAT;
    }
    type = qw_pdf_stream_dict_get(document, object, "Type");
    if (qw_pdf_obj_name(document, type) == NULL ||
        strcmp(qw_pdf_obj_name(document, type), "ObjStm") != 0) {
        return QW_STATUS_ERR_FORMAT;
    }
    count = (size_t)qw_pdf_obj_int(
        document, qw_pdf_stream_dict_get(document, object, "N"), 0);
    first = (size_t)qw_pdf_obj_int(
        document, qw_pdf_stream_dict_get(document, object, "First"), 0);
    if (count == 0 || first >= 0x7FFFFFFFu) {
        document->xref[stream_number].loaded = 1;
        return QW_STATUS_OK;
    }
    qw_error_clear(&error);
    qw_buffer_init(&decoded);
    if (qw_pdf_stream_decode(document, object, &decoded, &error) !=
        QW_STATUS_OK) {
        qw_buffer_free(&decoded);
        return QW_STATUS_ERR_FORMAT;
    }
    saved_data = document->data;
    saved_size = document->size;
    document->data = decoded.data;
    document->size = decoded.size;
    lexer.document = document;
    lexer.position = 0;
    lexer.depth = 0;
    {
        QwPdfLexer header;
        header.document = document;
        header.position = 0;
        header.depth = 0;
        for (index = 0; index < count; index++) {
            long long number = 0;
            long long offset = 0;
            qw_pdf_skip_whitespace(&header);
            if (!qw_pdf_parse_integer(&header, &number)) {
                break;
            }
            qw_pdf_skip_whitespace(&header);
            if (!qw_pdf_parse_integer(&header, &offset)) {
                break;
            }
            if (number < 0 || offset < 0) {
                break;
            }
            {
                size_t object_number = (size_t)number;
                size_t object_offset = first + (size_t)offset;
                QwPdfObj *value;
                if (object_offset >= decoded.size) {
                    continue;
                }
                lexer.position = object_offset;
                value = qw_pdf_parse_value(&lexer, 0);
                if (value != NULL &&
                    qw_pdf_ensure_objects(document, object_number) ==
                        QW_STATUS_OK) {
                    if (object_number >= document->xref_capacity) {
                        (void)qw_pdf_ensure_xref(document, object_number);
                    }
                    value->object_number = number;
                    value->generation = 0;
                    if (!qw_pdf_crypt_decrypt_tree(document, value, number,
                                                   0)) {
                        break;
                    }
                    if (document->objects[object_number] == NULL) {
                        document->objects[object_number] = value;
                        if (object_number < document->xref_capacity) {
                            document->xref[object_number].type = 2;
                            document->xref[object_number].stream =
                                stream_number;
                            document->xref[object_number].index = index;
                        }
                    }
                }
            }
        }
    }
    document->data = saved_data;
    document->size = saved_size;
    qw_buffer_free(&decoded);
    document->xref[stream_number].loaded = 1;
    return QW_STATUS_OK;
}

int qw_pdf_open_ex(QwSource *source, const QwLimits *limits, int repair_level,
                   const char *password, int allow_locked, QwArena *arena,
                   QwPdfDocument **out_document, QwReport *report) {
    QwPdfDocument *document;
    QwBuffer buffer;
    QwError error;
    size_t startxref;
    int status;

    if (source == NULL || arena == NULL || out_document == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_document = NULL;
    qw_error_clear(&error);
    document = (QwPdfDocument *)qw_arena_zalloc(arena, sizeof(QwPdfDocument),
                                                sizeof(void *));
    if (document == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    document->arena = arena;
    document->repair_level = repair_level;
    document->report = report;
    if (limits != NULL) {
        document->limits = *limits;
    } else {
        qw_limits_init(&document->limits);
    }
    qw_limits_apply_defaults(&document->limits);

    qw_buffer_init(&buffer);
    status = qw_source_read_all(source, &buffer, &document->limits, &error);
    if (status != QW_STATUS_OK) {
        qw_buffer_free(&buffer);
        if (report != NULL) {
            qw_report_set_error(report, &error);
        }
        return status;
    }
    document->data = (uint8_t *)qw_arena_alloc(arena, buffer.size ? buffer.size : 1u, 1);
    if (document->data == NULL) {
        qw_buffer_free(&buffer);
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (buffer.size > 0) {
        memcpy(document->data, buffer.data, buffer.size);
    }
    document->size = buffer.size;
    qw_buffer_free(&buffer);
    if (document->size < 8u ||
        memcmp(document->data, "%PDF-", 5u) != 0) {
        qw_error_set(&error, QW_STATUS_ERR_FORMAT, "pdf/header",
                     "the input does not start with a PDF header");
        if (report != NULL) {
            qw_report_set_error(report, &error);
        }
        return QW_STATUS_ERR_FORMAT;
    }

    startxref = qw_pdf_find_startxref(document);
    status = QW_STATUS_ERR_FORMAT;
    if (startxref == 0 || startxref >= document->size) {
        startxref = (size_t)-1;
    }
    if (startxref != (size_t)-1) {
        status = qw_pdf_load_xref_chain(document, startxref);
    }
    if (status != QW_STATUS_OK) {
        if (repair_level < QW_REPAIR_R1) {
            qw_error_set(&error, QW_STATUS_ERR_FORMAT, "pdf/xref",
                         "the cross-reference table is missing or damaged");
            qw_error_set_remediation(
                &error, "read with repair level R1 to rebuild the xref table");
            if (report != NULL) {
                qw_report_set_error(report, &error);
            }
            return QW_STATUS_ERR_FORMAT;
        }
        if (qw_pdf_scan_objects(document) != QW_STATUS_OK) {
            qw_error_set(&error, QW_STATUS_ERR_FORMAT, "pdf/objects",
                         "no PDF objects could be recovered");
            if (report != NULL) {
                qw_report_set_error(report, &error);
            }
            return QW_STATUS_ERR_FORMAT;
        }
        if (report != NULL) {
            char detail[96];
            snprintf(detail, sizeof(detail),
                     "rebuilt the xref table by scanning %llu object(s)",
                     (unsigned long long)document->repaired_objects);
            qw_report_add_warning(report, "pdf/xref_rebuilt", detail, NULL);
            qw_report_add_repair_action(report, QW_REPAIR_R1,
                                        QW_DAMAGE_STRUCTURE,
                                        "pdf/rebuild_xref", detail, 0.9, 1);
        }
        if (document->trailer == NULL) {
            QwPdfObj *root = NULL;
            size_t i;
            for (i = 0; i < document->object_capacity; i++) {
                QwPdfObj *object = document->objects[i];
                QwPdfObj *type;
                if (object == NULL || object->kind != QW_PDF_DICT) {
                    continue;
                }
                type = qw_pdf_dict_get(document, object, "Type");
                if (qw_pdf_obj_name(document, type) != NULL &&
                    strcmp(qw_pdf_obj_name(document, type), "Catalog") == 0) {
                    root = object;
                    break;
                }
            }
            document->root = root;
        }
    }

    if (document->trailer != NULL) {
        QwPdfObj *encrypt =
            qw_pdf_dict_get(document, document->trailer, "Encrypt");
        if (encrypt != NULL) {
            size_t i;
            status = qw_pdf_crypt_setup(document, encrypt, document->trailer,
                                        password, &error, report);
            if (status != QW_STATUS_OK) {
                if (!(allow_locked && status == QW_STATUS_ERR_SECURITY)) {
                    if (report != NULL) {
                        qw_report_set_error(report, &error);
                    }
                    return status;
                }
                document->encrypted = 1;
            } else {
                document->encrypted = 1;
                for (i = 0; i < document->object_capacity; i++) {
                    if (document->objects[i] != NULL &&
                        !qw_pdf_crypt_decrypt_tree(
                            document, document->objects[i], (long long)i,
                            document->objects[i]->generation)) {
                        qw_error_set(&error, QW_STATUS_ERR_SECURITY,
                                     "pdf/decrypt",
                                     "an object could not be decrypted");
                        if (report != NULL) {
                            qw_report_set_error(report, &error);
                        }
                        return QW_STATUS_ERR_SECURITY;
                    }
                }
            }
        }
    }
    if (document->trailer != NULL) {
        QwPdfObj *root =
            qw_pdf_dict_get(document, document->trailer, "Root");
        if (document->root == NULL && root != NULL) {
            document->root = root;
        }
        document->info = qw_pdf_dict_get(document, document->trailer, "Info");
        if (qw_pdf_dict_get(document, document->trailer, "Encrypt") != NULL) {
            document->encrypted = 1;
        }
        if (document->root == NULL) {
            /* Some producers omit compressed objects from the xref stream.
             * Discover them by loading the object streams, then retry. */
            (void)qw_pdf_load_all_object_streams(document);
            document->root =
                qw_pdf_dict_get(document, document->trailer, "Root");
        }
    }
    if (document->root == NULL && repair_level >= QW_REPAIR_R3 &&
        qw_pdf_rebuild_page_tree(document)) {
        *out_document = document;
        return QW_STATUS_OK;
    }
    if (document->root == NULL) {
        qw_error_set(&error, QW_STATUS_ERR_FORMAT, "pdf/root",
                     "the document catalog could not be found");
        if (report != NULL) {
            qw_report_set_error(report, &error);
        }
        return QW_STATUS_ERR_FORMAT;
    }
    status = qw_pdf_collect_pages(
        document, qw_pdf_dict_get(document, document->root, "Pages"), NULL,
        NULL, NULL, 0, 0);
    if (status != QW_STATUS_OK) {
        size_t page_index;
        for (page_index = 0; page_index < document->page_count; page_index++) {
            qw_buffer_free(&document->pages[page_index].content);
        }
        document->page_count = 0;
        if (report != NULL) {
            qw_error_set(&error, (QwStatus)status, "pdf/pages",
                         "the page tree could not be read");
            qw_report_set_error(report, &error);
        }
        return status;
    }
    if (document->page_count == 0 && repair_level >= QW_REPAIR_R2) {
        if (report != NULL) {
            qw_report_add_warning(report, "pdf/no_pages",
                                  "no pages were recovered from the page tree",
                                  NULL);
        }
        if (repair_level >= QW_REPAIR_R3) {
            size_t object_index;
            for (object_index = 0; object_index < document->xref_capacity;
                 object_index++) {
                if (document->xref[object_index].type == 1 &&
                    document->xref[object_index].offset > 0) {
                    (void)qw_pdf_ensure_object(document, object_index);
                }
            }
            (void)qw_pdf_load_object_streams(document);
            qw_pdf_rebuild_page_tree(document);
        }
    }
    *out_document = document;
    return QW_STATUS_OK;
}

void qw_pdf_close(QwPdfDocument *document) {
    size_t i;
    if (document == NULL) {
        return;
    }
    for (i = 0; i < document->page_count; i++) {
        qw_buffer_free(&document->pages[i].content);
    }
    document->page_count = 0;
}

size_t qw_pdf_page_count(const QwPdfDocument *document) {
    return document == NULL ? 0 : document->page_count;
}

const QwPdfPage *qw_pdf_page(const QwPdfDocument *document, size_t index) {
    if (document == NULL || index >= document->page_count) {
        return NULL;
    }
    return &document->pages[index];
}

int qw_pdf_is_encrypted(const QwPdfDocument *document) {
    return document != NULL && document->encrypted;
}

QwPdfObj *qw_pdf_info(QwPdfDocument *document) {
    return document == NULL ? NULL : document->info;
}

int qw_pdf_open(QwSource *source, const QwLimits *limits, int repair_level,
                const char *password, QwArena *arena,
                QwPdfDocument **out_document, QwReport *report) {
    return qw_pdf_open_ex(source, limits, repair_level, password, 0, arena,
                          out_document, report);
}
