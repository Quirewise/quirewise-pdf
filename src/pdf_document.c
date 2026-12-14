/* PDF document/xref orchestration: scanning, xref loading and open/close. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/pdf/internal/pdf_internal.h"
#include "pdf_object_private.h"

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
