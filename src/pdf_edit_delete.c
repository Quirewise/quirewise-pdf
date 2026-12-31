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


/* Build one affected page's cloned resources/XObject dictionaries, cloned
 * content stream(s) and new page dictionary for replace-all. All new content
 * streams rewrite only the affected `/Name` tokens to equal-length fresh
 * names, all bound to the single new shared image. */
QwStatus qw_pe_replace_all_build_page(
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
