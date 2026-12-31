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

/* ------------------------------------------------ delete / replace-all --- */

/*
 * Validate the `/Name Do` instruction region at name_offset/token_size.
 * The recorded operator must still be the literal two-byte `Do` token, at
 * least separated from the name by PDF whitespace only. This is used by
 * deletion (which blanks the region) and replace-all (which rewrites the name
 * with an equal-length token); malformed or drifted content is rejected
 * before any page mutation.
 */
int qw_pe_validate_do_region(const uint8_t *data, size_t size,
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
QwStatus qw_pe_validate_draw_rewrite_token(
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

/* ------------------------------------------------- ALG3 instance rotation --- */


void qw_pe_ctm_identity(double m[6]) {
    m[0] = 1.0;
    m[1] = 0.0;
    m[2] = 0.0;
    m[3] = 1.0;
    m[4] = 0.0;
    m[5] = 0.0;
}

/* Row-vector composition: a point mapped by `second` then `first` is
 * p x first x second, matching PDF `cm` concatenation. `out` may alias. */
void qw_pe_ctm_concat(const double first[6], const double second[6],
                             double out[6]) {
    double r[6];
    r[0] = first[0] * second[0] + first[1] * second[2];
    r[1] = first[0] * second[1] + first[1] * second[3];
    r[2] = first[2] * second[0] + first[3] * second[2];
    r[3] = first[2] * second[1] + first[3] * second[3];
    r[4] = first[4] * second[0] + first[5] * second[2] + second[4];
    r[5] = first[4] * second[1] + first[5] * second[3] + second[5];
    memcpy(out, r, sizeof(r));
}

/* Scan content-stream tokens tracking only q/Q/cm so the CTM immediately
 * before a recorded Do operator is known. Other operators are skipped with
 * their operands; strings/names/arrays/dicts are consumed safely. When
 * stop_at_target is set, scanning stops at stop_offset and *out_reached tells
 * whether a token starts exactly there. */
QwStatus qw_pe_scan_ctm(QwPeCtmState *state, const uint8_t *data,
                               size_t size, size_t stop_offset,
                               int stop_at_target, int *out_reached,
                               QwReport *report) {
    QwPdfContentLexer lexer;
    QwArena *arena;
    double numbers[6];
    size_t number_count = 0u;
    *out_reached = 0;
    arena = qw_arena_create(4096);
    if (arena == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot allocate rotation scan scratch memory");
    }
    memset(&lexer, 0, sizeof(lexer));
    lexer.data = data;
    lexer.size = size;
    lexer.arena = arena;
    while (lexer.position < lexer.size) {
        uint8_t c;
        qw_pdf_skip_space(&lexer);
        if (lexer.position >= lexer.size) {
            break;
        }
        if (stop_at_target) {
            if (lexer.position == stop_offset) {
                *out_reached = 1;
                break;
            }
            if (lexer.position > stop_offset) {
                qw_arena_destroy(arena);
                return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                                  "pdf/edit_content_unsupported",
                                  "the recorded Do operator offset falls "
                                  "inside a content token");
            }
        }
        c = data[lexer.position];
        if (c == '/') {
            if (qw_pdf_read_name(&lexer) == NULL) {
                break;
            }
            number_count = 0u;
            continue;
        }
        if (c == '(') {
            uint8_t *raw = NULL;
            size_t raw_size = 0u;
            if (!qw_pdf_read_literal(&lexer, &raw, &raw_size)) {
                break;
            }
            number_count = 0u;
            continue;
        }
        if (c == '<' && lexer.position + 1u < lexer.size &&
            data[lexer.position + 1u] == '<') {
            if (!scan_skip_dict(&lexer, 0)) {
                break;
            }
            number_count = 0u;
            continue;
        }
        if (c == '<') {
            uint8_t *raw = NULL;
            size_t raw_size = 0u;
            if (!qw_pdf_read_hex(&lexer, &raw, &raw_size)) {
                break;
            }
            number_count = 0u;
            continue;
        }
        if (c == '[') {
            if (!scan_skip_array(&lexer, 0)) {
                break;
            }
            number_count = 0u;
            continue;
        }
        if (c == ']' || c == '>' || c == ')' || c == '}' || c == '{') {
            lexer.position++;
            number_count = 0u;
            continue;
        }
        {
            double value;
            if (qw_pdf_read_number(&lexer, &value)) {
                if (number_count < 6u) {
                    numbers[number_count++] = value;
                } else {
                    memmove(numbers, numbers + 1, 5u * sizeof(double));
                    numbers[5] = value;
                }
                continue;
            }
        }
        {
            char token[64];
            if (!qw_pdf_read_token_text(&lexer, token, sizeof(token))) {
                lexer.position++;
                number_count = 0u;
                continue;
            }
            if (strcmp(token, "BI") == 0) {
                scan_skip_inline_image(&lexer);
                number_count = 0u;
                continue;
            }
            if (strcmp(token, "q") == 0) {
                if (state->depth < QW_PE_CTM_STACK_MAX) {
                    memcpy(state->stack[state->depth], state->ctm,
                           sizeof(state->ctm));
                    state->depth++;
                } else {
                    state->overflow = 1;
                }
            } else if (strcmp(token, "Q") == 0) {
                if (state->depth > 0u) {
                    state->depth--;
                    memcpy(state->ctm, state->stack[state->depth],
                           sizeof(state->ctm));
                }
            } else if (strcmp(token, "cm") == 0 && number_count >= 6u) {
                qw_pe_ctm_concat(numbers, state->ctm, state->ctm);
            }
            number_count = 0u;
        }
    }
    qw_arena_destroy(arena);
    if (state->overflow) {
        return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/edit_content_unsupported",
                          "page content q/Q nesting exceeds the rotation "
                          "scan limit");
    }
    if (stop_at_target && !*out_reached) {
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_content_unsupported",
                          "the recorded Do operator could not be located in "
                          "the page content");
    }
    return QW_STATUS_OK;
}

/* Effective CTM immediately before the draw's Do operator, carrying graphics
 * state across an array of /Contents streams in order. */
QwStatus qw_pe_ctm_at_draw(QwPdfEdit *edit, const QwPdfEditDraw *draw,
                                  double out_ctm[6], QwReport *report) {
    QwPdfDocument *document = edit->document;
    QwPdfPage *page = &document->pages[draw->page_index];
    QwPdfObj **streams = NULL;
    size_t stream_count = 0u;
    long long container_object = 0;
    int supported = 0;
    QwPeCtmState state;
    QwStatus status;
    size_t index;
    memset(&state, 0, sizeof(state));
    qw_pe_ctm_identity(state.ctm);
    status = qw_pe_resolve_contents(document, page->dict, &streams,
                                    &stream_count, &container_object,
                                    &supported);
    if (status != QW_STATUS_OK) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot inspect page content streams for rotation");
    }
    if (!supported || draw->content_index >= stream_count) {
        free(streams);
        return qw_pe_fail(report, QW_STATUS_ERR_UNSUPPORTED,
                          "pdf/edit_content_unsupported",
                          "the page /Contents is not a supported stream "
                          "array");
    }
    for (index = 0u; index <= draw->content_index; index++) {
        QwBuffer decoded;
        int last = index == draw->content_index;
        int reached = 0;
        qw_buffer_init(&decoded);
        if (!qw_pe_read_stream_decoded(document, streams[index], &decoded)) {
            qw_buffer_free(&decoded);
            free(streams);
            return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                              "pdf/edit_decode_failed",
                              "cannot decode a page content stream for "
                              "rotation");
        }
        status = qw_pe_scan_ctm(&state, decoded.data, decoded.size,
                                last ? draw->operator_offset : 0u, last,
                                &reached, report);
        qw_buffer_free(&decoded);
        if (status != QW_STATUS_OK) {
            free(streams);
            return status;
        }
    }
    free(streams);
    memcpy(out_ctm, state.ctm, sizeof(state.ctm));
    return QW_STATUS_OK;
}

int qw_pe_rotation_about_center(int degrees,
                                       int matrix[6]) {
    static const int rotations[4][6] = {
        {1, 0, 0, 1, 0, 0},
        {0, -1, 1, 0, 0, 1},
        {-1, 0, 0, -1, 1, 1},
        {0, 1, -1, 0, 1, 0},
    };
    int normalized = degrees % 360;
    if (normalized < 0) {
        normalized += 360;
    }
    if (normalized % 90 != 0) {
        return 0;
    }
    memcpy(matrix, rotations[normalized / 90], sizeof(rotations[0]));
    return 1;
}

/*
 * ALG3: rotate one drawn image instance clockwise about its own center by
 * wrapping that `/Name Do` instruction as
 *   q <rotation-about-(0.5,0.5)> cm /Name Do Q
 * in a cloned content stream (COW), leaving the image XObject, resources,
 * PDF /Rotate and every other page untouched. The wrapper's matrix acts on
 * the image's unit square before the existing CTM, so the instance rotates
 * about the center of its placed quad. When the CTM at the Do has negative
 * determinant (a mirrored placement) the local direction is negated so the
 * visual rotation remains clockwise on the page. The stable slot registry is
 * part of each history revision and migrates to the shifted token positions,
 * so instance ids survive rotation, later edits, undo/redo and reopen. One
 * undoable revision and one project-journal event are recorded.
 */
QwStatus qw_pdf_edit_rotate_draw(QwPdfEdit *edit, uint64_t instance_id,
                                 int degrees, QwPdfEditChange *out_change,
                                 QwReport *report) {
    QwPdfDocument *document;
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
    size_t token_size = 0u;
    QwPdfEditDraw *found = NULL;
    QwPdfEditDraw draw;
    size_t index;
    double ctm[6];
    double determinant;
    int normalized;
    int visual_degrees;
    int matrix[6];
    char prefix[96];
    size_t prefix_len;
    size_t suffix_len = 2u;
    size_t erase_end;
    QwBuffer new_buffer;
    uint8_t *new_bytes;
    size_t new_size;
    QwPdfObj *new_content_stream;
    QwPdfObj *new_contents;
    QwPdfObj *new_page;
    QwPdfEditChange change;
    QwPePageReplacement replacement;
    QwPeObjectBatch batch;
    QwPeDrawSlot *old_slots = NULL;
    QwStatus status;

    memset(&decoded, 0, sizeof(decoded));
    memset(&new_buffer, 0, sizeof(new_buffer));
    memset(&change, 0, sizeof(change));
    if (edit == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument", "edit must be non-NULL");
    }
    if (degrees % 90 != 0) {
        return qw_pe_fail(report, QW_STATUS_ERR_INVALID_ARGUMENT,
                          "pdf/edit_invalid_argument",
                          "draw rotation must be a multiple of 90 degrees");
    }
    if (qw_pe_ensure_draws(edit, report) != QW_STATUS_OK) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot enumerate draws before rotation");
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
    streams = NULL;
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
        decoded.data[draw.content_offset] != '/' ||
        draw.operator_offset > decoded.size ||
        decoded.size - draw.operator_offset < 2u ||
        decoded.data[draw.operator_offset] != 'D' ||
        decoded.data[draw.operator_offset + 1u] != 'o') {
        qw_buffer_free(&decoded);
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_content_unsupported",
                          "the recorded draw offsets do not point at /Name Do");
    }
    memset(&lexer, 0, sizeof(lexer));
    lexer.data = decoded.data;
    lexer.size = decoded.size;
    lexer.position = draw.content_offset;
    lexer.arena = edit->arena;
    token_name = qw_pdf_read_name(&lexer);
    token_size = lexer.position - draw.content_offset;
    if (token_name == NULL || draw.resource_name == NULL ||
        strcmp(token_name, draw.resource_name) != 0 || token_size == 0u ||
        !qw_pe_validate_do_region(decoded.data, decoded.size,
                                  draw.content_offset, token_size,
                                  draw.operator_offset)) {
        qw_buffer_free(&decoded);
        return qw_pe_fail(report, QW_STATUS_ERR_FORMAT,
                          "pdf/edit_content_unsupported",
                          "the recorded /Name Do instruction does not match "
                          "the draw");
    }
    status = qw_pe_ctm_at_draw(edit, &draw, ctm, report);
    if (status != QW_STATUS_OK) {
        qw_buffer_free(&decoded);
        return status;
    }
    normalized = degrees % 360;
    if (normalized < 0) {
        normalized += 360;
    }
    visual_degrees = normalized;
    determinant = ctm[0] * ctm[3] - ctm[1] * ctm[2];
    if (determinant < 0.0 && visual_degrees != 0) {
        visual_degrees = 360 - visual_degrees;
    }
    if (!qw_pe_rotation_about_center(visual_degrees, matrix)) {
        qw_buffer_free(&decoded);
        return qw_pe_fail(report, QW_STATUS_ERR_INTERNAL,
                          "pdf/edit_invalid_argument",
                          "cannot form the draw rotation matrix");
    }
    snprintf(prefix, sizeof(prefix), "q %d %d %d %d %d %d cm ", matrix[0],
             matrix[1], matrix[2], matrix[3], matrix[4], matrix[5]);
    prefix_len = strlen(prefix);
    erase_end = draw.operator_offset + 2u;
    qw_buffer_init(&new_buffer);
    if (qw_buffer_reserve(&new_buffer,
                          decoded.size + prefix_len + suffix_len) !=
            QW_STATUS_OK ||
        qw_buffer_append(&new_buffer, decoded.data, draw.content_offset) !=
            QW_STATUS_OK ||
        qw_buffer_append(&new_buffer, (const uint8_t *)prefix, prefix_len) !=
            QW_STATUS_OK ||
        qw_buffer_append(&new_buffer, decoded.data + draw.content_offset,
                         erase_end - draw.content_offset) != QW_STATUS_OK ||
        qw_buffer_append(&new_buffer, (const uint8_t *)" Q", suffix_len) !=
            QW_STATUS_OK ||
        qw_buffer_append(&new_buffer, decoded.data + erase_end,
                         decoded.size - erase_end) != QW_STATUS_OK) {
        qw_buffer_free(&new_buffer);
        qw_buffer_free(&decoded);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot build the rotated-draw content stream");
    }
    new_size = new_buffer.size;
    new_bytes = (uint8_t *)qw_arena_alloc(edit->arena, new_size, 1);
    if (new_bytes == NULL) {
        qw_buffer_free(&new_buffer);
        qw_buffer_free(&decoded);
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot retain the rotated-draw content stream");
    }
    memcpy(new_bytes, new_buffer.data, new_size);
    qw_buffer_free(&new_buffer);
    qw_buffer_free(&decoded);

    new_content_stream = qw_pe_new_stream(edit, new_bytes, new_size);
    if (new_content_stream == NULL) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot allocate the rotated-draw content stream");
    }
    if (original_contents->kind == QW_PDF_STREAM) {
        new_contents = new_content_stream;
    } else {
        size_t item;
        new_contents = qw_pdf_new_obj(document->arena, QW_PDF_ARRAY);
        if (new_contents == NULL) {
            return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot allocate the rotated-draw content "
                              "array");
        }
        new_contents->value.array.count = original_contents->value.array.count;
        new_contents->value.array.items = (QwPdfObj **)qw_arena_alloc(
            document->arena,
            new_contents->value.array.count * sizeof(QwPdfObj *),
            sizeof(void *));
        if (new_contents->value.array.items == NULL) {
            return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot clone the rotated-draw content array");
        }
        for (item = 0u; item < new_contents->value.array.count; item++) {
            new_contents->value.array.items[item] =
                original_contents->value.array.items[item];
        }
        new_contents->value.array.items[draw.content_index] =
            new_content_stream;
    }
    new_page = qw_pe_clone_dict(edit, page->dict);
    if (new_page == NULL ||
        qw_pe_dict_set(edit, &new_page->value.dict, "Contents",
                       new_contents) != QW_STATUS_OK) {
        return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "internal/out_of_memory",
                          "cannot clone the rotated-draw page dictionary");
    }
    qw_pe_batch_init(&batch);
    if ((status = qw_pe_batch_add(&batch, new_content_stream, report)) !=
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
    replacement.resources = page->resources;
    status = qw_pe_journal_reserve(edit, edit->event_count + 1u, report);
    if (status != QW_STATUS_OK) {
        qw_pe_batch_free(&batch);
        return status;
    }
    /* Migrate the stable slot registry to the shifted token offsets. The
     * registry is part of every history revision, so undo/redo restore the
     * matching offsets; this avoids ambiguous alias keys when one draw's new
     * offset equals another draw's previous offset. */
    if (edit->slot_count != 0u) {
        old_slots = (QwPeDrawSlot *)malloc(edit->slot_count *
                                           sizeof(QwPeDrawSlot));
        if (old_slots == NULL) {
            qw_pe_batch_free(&batch);
            return qw_pe_fail(report, QW_STATUS_ERR_OUT_OF_MEMORY,
                              "internal/out_of_memory",
                              "cannot snapshot stable draw slots for "
                              "rotation");
        }
        memcpy(old_slots, edit->slots,
               edit->slot_count * sizeof(QwPeDrawSlot));
    }
    for (index = 0u; index < edit->draw_count; index++) {
        const QwPdfEditDraw *other = &edit->draws[index];
        size_t new_offset;
        size_t s;
        if (other->page_index != draw.page_index ||
            other->content_index != draw.content_index) {
            continue;
        }
        new_offset = other->content_offset;
        if (other->content_offset >= erase_end) {
            new_offset += prefix_len + suffix_len;
        } else if (other->content_offset >= draw.content_offset) {
            new_offset += prefix_len;
        }
        if (new_offset != other->content_offset && old_slots != NULL) {
            for (s = 0u; s < edit->slot_count; s++) {
                if (old_slots[s].page_index == other->page_index &&
                    old_slots[s].content_index == other->content_index &&
                    old_slots[s].content_offset ==
                        other->content_offset) {
                    edit->slots[s].content_offset = new_offset;
                    break;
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
    {
        QwPeJournalEvent event;
        memset(&event, 0, sizeof(event));
        event.type = QW_PE_EVENT_ROTATE_DRAW;
        event.instance_id = instance_id;
        event.data_size = (uint64_t)normalized;
        qw_pe_journal_append_owned(edit, &event);
    }
    change.instance_id = instance_id;
    change.new_image_object = 0;
    change.new_resource_name[0] = '\0';
    change.new_page_object = new_page->object_number;
    change.new_content_object = new_content_stream->object_number;
    change.new_contents_object =
        original_contents->kind == QW_PDF_STREAM
            ? new_content_stream->object_number
            : new_contents->object_number;
    change.new_resources_object = 0;
    change.new_xobject_dict_object = 0;
    change.content_offset = draw.content_offset + prefix_len;
    if (out_change != NULL) {
        *out_change = change;
    }
    return QW_STATUS_OK;
}
