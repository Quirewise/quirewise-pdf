/* PDF page-tree assembly and content buffering. */

#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "quirewise/pdf/internal/pdf_internal.h"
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

QW_PDF_LOCAL int qw_pdf_collect_pages(QwPdfDocument *document, QwPdfObj *node,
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
QW_PDF_LOCAL int qw_pdf_rebuild_page_tree(QwPdfDocument *document) {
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
