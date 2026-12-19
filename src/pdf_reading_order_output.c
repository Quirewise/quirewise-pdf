/*
 * Reading order: output records, text streams and diagnostics.
 * See pdf_reading_order.h for the contract.
 */

#include "pdf_reading_order_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ----------------------------------------------------------- text utils --- */

static char *ro_strdup_n(const char *text, size_t bytes) {
    char *copy = (char *)malloc(bytes + 1u);
    if (copy == NULL) return NULL;
    if (bytes > 0u && text != NULL) memcpy(copy, text, bytes);
    copy[bytes] = '\0';
    return copy;
}

typedef struct RoBuf {
    char *data;
    size_t size;
    size_t capacity;
    int failed;
} RoBuf;

static void ro_buf_init(RoBuf *buffer) {
    buffer->data = NULL;
    buffer->size = 0u;
    buffer->capacity = 0u;
    buffer->failed = 0;
}

static void ro_buf_free(RoBuf *buffer) {
    free(buffer->data);
    buffer->data = NULL;
    buffer->size = 0u;
    buffer->capacity = 0u;
}

static int ro_buf_reserve(RoBuf *buffer, size_t extra) {
    size_t need;
    size_t next;
    char *grown;
    if (buffer->failed) return 0;
    need = buffer->size + extra + 1u;
    if (need <= buffer->capacity) return 1;
    next = buffer->capacity == 0u ? 256u : buffer->capacity;
    while (next < need) {
        if (next > ((size_t)-1) / 2u) {
            buffer->failed = 1;
            return 0;
        }
        next *= 2u;
    }
    grown = (char *)realloc(buffer->data, next);
    if (grown == NULL) {
        buffer->failed = 1;
        return 0;
    }
    buffer->data = grown;
    buffer->capacity = next;
    return 1;
}

static void ro_buf_append(RoBuf *buffer, const char *text, size_t bytes) {
    if (buffer->failed || bytes == 0u) return;
    if (!ro_buf_reserve(buffer, bytes)) return;
    memcpy(buffer->data + buffer->size, text, bytes);
    buffer->size += bytes;
    buffer->data[buffer->size] = '\0';
}

static void ro_rect_union(QwPdfLayoutRect *rect,
                          const QwPdfLayoutRect *other, int *initialized) {
    if (!*initialized) {
        *rect = *other;
        *initialized = 1;
        return;
    }
    if (other->x0 < rect->x0) rect->x0 = other->x0;
    if (other->x1 > rect->x1) rect->x1 = other->x1;
    if (other->y0 < rect->y0) rect->y0 = other->y0;
    if (other->y1 > rect->y1) rect->y1 = other->y1;
}

/* --------------------------------------------------------- output build --- */

static char *ro_join_public_lines(const QwPdfReadingLine *lines,
                                  size_t first, size_t count,
                                  size_t *out_bytes) {
    RoBuf buffer;
    size_t index;
    ro_buf_init(&buffer);
    for (index = 0u; index < count; ++index) {
        if (index > 0u) ro_buf_append(&buffer, "\n", 1u);
        ro_buf_append(&buffer, lines[first + index].text,
                      lines[first + index].text_bytes);
    }
    if (buffer.failed) {
        ro_buf_free(&buffer);
        return NULL;
    }
    if (buffer.data == NULL) {
        buffer.data = ro_strdup_n("", 0u);
        if (buffer.data == NULL) return NULL;
    }
    if (out_bytes != NULL) *out_bytes = buffer.size;
    return buffer.data;
}

void ro_copy_warnings(QwPdfReadingOrder *order,
                             const QwWarning *warning) {
    QwWarning *grown;
    const char *code = warning != NULL && warning->code != NULL
                           ? warning->code
                           : "";
    const char *message = warning != NULL && warning->message != NULL
                              ? warning->message
                              : "";
    const char *location = warning != NULL && warning->location != NULL
                               ? warning->location
                               : "";
    size_t index;
    for (index = 0u; index < order->diagnostic_count; ++index) {
        const char *existing_code =
            order->diagnostics[index].code != NULL
                ? order->diagnostics[index].code
                : "";
        const char *existing_message =
            order->diagnostics[index].message != NULL
                ? order->diagnostics[index].message
                : "";
        if (strcmp(existing_code, code) == 0 &&
            strcmp(existing_message, message) == 0) {
            return;
        }
    }
    grown = (QwWarning *)realloc(order->diagnostics,
                                 (order->diagnostic_count + 1u) *
                                     sizeof(QwWarning));
    if (grown == NULL) return;
    order->diagnostics = grown;
    {
        char *code_copy = ro_strdup_n(code, strlen(code));
        char *message_copy = ro_strdup_n(message, strlen(message));
        char *location_copy = ro_strdup_n(location, strlen(location));
        char **strings_grown = (char **)realloc(
            order->diag_strings,
            (order->diag_string_count + 3u) * sizeof(char *));
        if (code_copy == NULL || message_copy == NULL ||
            location_copy == NULL || strings_grown == NULL) {
            free(code_copy);
            free(message_copy);
            free(location_copy);
            free(strings_grown);
            return;
        }
        order->diag_strings = strings_grown;
        order->diag_strings[order->diag_string_count++] = code_copy;
        order->diag_strings[order->diag_string_count++] = message_copy;
        order->diag_strings[order->diag_string_count++] = location_copy;
        order->diagnostics[order->diagnostic_count].code = code_copy;
        order->diagnostics[order->diagnostic_count].message = message_copy;
        order->diagnostics[order->diagnostic_count].location = location_copy;
        order->diagnostic_count++;
    }
}

static int ro_formula_flags_for_block(const RoBuild *build,
                                      const RoBlock *block,
                                      int *out_actual, int *out_unmapped) {
    size_t line_index;
    int actual = 0;
    int unmapped = 0;
    for (line_index = 0u; line_index < block->line_count; ++line_index) {
        const RoLine *line =
            &build->lines[build->order_lines[block->order_line_start +
                                             line_index]];
        size_t cluster_index;
        for (cluster_index = 0u; cluster_index < line->count;
             ++cluster_index) {
            const RoCluster *record =
                &build->clusters[line->clusters[cluster_index]];
            if (record->flags & RO_CLUSTER_ACTUAL_TEXT) actual = 1;
            if (record->flags & RO_CLUSTER_UNMAPPED) unmapped = 1;
        }
    }
    if (out_actual != NULL) *out_actual = actual;
    if (out_unmapped != NULL) *out_unmapped = unmapped;
    return actual;
}

int ro_build_output(RoBuild *build, QwPdfReadingOrder *order,
                           QwError *error) {
    const QwPdfLayoutSnapshot *layout = build->layout;
    size_t cluster_count = build->cluster_count;
    size_t line_count = build->line_count;
    size_t block_count = build->block_count;
    size_t para_count = build->para_count;
    size_t final_line_count = build->order_line_count;
    uint32_t *cluster_order = NULL;
    uint32_t *original_index = NULL;
    size_t *line_cluster_first = NULL;
    size_t *line_text_off = NULL;
    size_t *line_text_len = NULL;
    size_t *final_block_of_block = NULL;
    size_t *final_para_of_para = NULL;
    size_t *final_para_order = NULL;
    size_t *line_final_block = NULL;
    size_t *line_final_para = NULL;
    size_t *cluster_off = NULL;
    size_t *cluster_len = NULL;
    uint8_t *emitted = NULL;
    uint8_t *seen = NULL;
    RoBuf order_text;
    size_t used = 0u;
    size_t index;
    int actual_spans =
        build->layout_matches_analysis && build->analysis != NULL
            ? (int)build->actual_text_count
            : 0;
    int reordered = 0;
    int status = QW_STATUS_OK;
    uint32_t *orig_order = NULL;

    ro_buf_init(&order_text);
    cluster_order = (uint32_t *)calloc(cluster_count > 0u ? cluster_count : 1u,
                                       sizeof(uint32_t));
    original_index =
        (uint32_t *)calloc(cluster_count > 0u ? cluster_count : 1u,
                           sizeof(uint32_t));
    cluster_off = (size_t *)calloc(cluster_count > 0u ? cluster_count : 1u,
                                   sizeof(size_t));
    cluster_len = (size_t *)calloc(cluster_count > 0u ? cluster_count : 1u,
                                   sizeof(size_t));
    line_cluster_first = (size_t *)calloc(final_line_count > 0u
                                              ? final_line_count
                                              : 1u,
                                          sizeof(size_t));
    line_text_off = (size_t *)calloc(final_line_count > 0u ? final_line_count
                                                           : 1u,
                                     sizeof(size_t));
    line_text_len = (size_t *)calloc(final_line_count > 0u ? final_line_count
                                                           : 1u,
                                     sizeof(size_t));
    seen = (uint8_t *)calloc(cluster_count > 0u ? cluster_count : 1u, 1u);
    if (actual_spans > 0) {
        emitted = (uint8_t *)calloc((size_t)actual_spans, 1u);
    }
    if (cluster_order == NULL || original_index == NULL || cluster_off == NULL ||
        cluster_len == NULL || line_cluster_first == NULL ||
        line_text_off == NULL || line_text_len == NULL || seen == NULL ||
        (actual_spans > 0 && emitted == NULL)) {
        status = ro_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                              QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                              "cannot allocate reading-order output arrays");
        goto done;
    }
    /* 1. Reading-order cluster permutation and effective text. */
    for (index = 0u; index < final_line_count; ++index) {
        size_t line_index = build->final_lines[index];
        const RoLine *line = &build->lines[line_index];
        size_t cluster_index;
        const QwPdfLayoutCluster *k1;
        line_cluster_first[index] = used;
        line_text_off[index] = order_text.size;
        for (cluster_index = 0u; cluster_index < line->count;
             ++cluster_index) {
            uint32_t cluster_id = line->clusters[cluster_index];
            const RoCluster *record = &build->clusters[cluster_id];
            size_t position = used++;
            cluster_order[position] = cluster_id;
            seen[cluster_id] = 1u;
            k1 = qw_pdf_layout_cluster(layout, cluster_id);
            if (k1 != NULL) {
                original_index[cluster_id] = k1->logical_index;
            } else {
                original_index[cluster_id] = cluster_id;
            }
            cluster_off[position] = order_text.size;
            if (actual_spans > 0 && record->actual_text_span > 0u &&
                record->actual_text_span <= (uint32_t)actual_spans) {
                uint32_t span_id = record->actual_text_span;
                if (!emitted[span_id - 1u]) {
                    const QwPdfActualTextSpan *span =
                        qw_pdf_page_analysis_actual_text(build->analysis,
                                                         span_id - 1u);
                    emitted[span_id - 1u] = 1u;
                    if (span != NULL && span->text != NULL) {
                        ro_buf_append(&order_text, span->text,
                                      strlen(span->text));
                    }
                }
            } else if (k1 != NULL) {
                const uint32_t *unicode =
                    qw_pdf_layout_unicode(layout, k1->unicode_offset,
                                          k1->unicode_count);
                uint32_t scalar_index;
                for (scalar_index = 0u;
                     unicode != NULL && scalar_index < k1->unicode_count;
                     ++scalar_index) {
                    char encoded[4];
                    uint32_t written;
                    if (!ro_valid_scalar(unicode[scalar_index])) continue;
                    written = ro_utf8_encode(unicode[scalar_index], encoded);
                    ro_buf_append(&order_text, encoded, (size_t)written);
                }
            }
            cluster_len[position] = order_text.size - cluster_off[position];
        }
        line_text_len[index] = order_text.size - line_text_off[index];
    }
    if (order_text.failed) {
        status = ro_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                              QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                              "cannot build reading-order text");
        goto done;
    }
    if (used != cluster_count) {
        /* Safety net: append clusters that did not reach the line order. */
        uint32_t *missing;
        size_t missing_count = 0u;
        missing = (uint32_t *)malloc((cluster_count + 1u) * sizeof(uint32_t));
        if (missing == NULL) {
            status = ro_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                  QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                  "cannot allocate missing cluster list");
            goto done;
        }
        for (index = 0u; index < cluster_count; ++index) {
            if (!seen[index]) missing[missing_count++] = (uint32_t)index;
        }
        for (index = 0u; index < missing_count; ++index) {
            uint32_t cluster_id = missing[index];
            const QwPdfLayoutCluster *k1 =
                qw_pdf_layout_cluster(layout, cluster_id);
            size_t position = used++;
            cluster_order[position] = cluster_id;
            cluster_off[position] = order_text.size;
            original_index[cluster_id] =
                k1 != NULL ? k1->logical_index : cluster_id;
            if (k1 != NULL) {
                const uint32_t *unicode =
                    qw_pdf_layout_unicode(layout, k1->unicode_offset,
                                          k1->unicode_count);
                uint32_t scalar_index;
                for (scalar_index = 0u;
                     unicode != NULL && scalar_index < k1->unicode_count;
                     ++scalar_index) {
                    char encoded[4];
                    uint32_t written;
                    if (!ro_valid_scalar(unicode[scalar_index])) continue;
                    written = ro_utf8_encode(unicode[scalar_index], encoded);
                    ro_buf_append(&order_text, encoded, (size_t)written);
                }
            }
            cluster_len[position] = order_text.size - cluster_off[position];
        }
        free(missing);
    }
    /* 2. Reordered flag: reading order vs original logical order. */
    if (cluster_count > 1u) {
        typedef struct RoOrigKey {
            uint32_t id;
            uint32_t logical;
            uint32_t paint;
        } RoOrigKey;
        RoOrigKey *keys =
            (RoOrigKey *)malloc(cluster_count * sizeof(RoOrigKey));
        if (keys == NULL) {
            status = ro_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                  QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                  "cannot allocate original order keys");
            goto done;
        }
        for (index = 0u; index < cluster_count; ++index) {
            const QwPdfLayoutCluster *k1 =
                qw_pdf_layout_cluster(layout, (uint32_t)index);
            keys[index].id = (uint32_t)index;
            keys[index].logical = k1 != NULL ? k1->logical_index
                                             : (uint32_t)index;
            keys[index].paint = k1 != NULL ? k1->paint_index
                                           : (uint32_t)index;
        }
        /* Stable insertion sort by logical then paint. */
        for (index = 1u; index < cluster_count; ++index) {
            RoOrigKey value = keys[index];
            size_t at = index;
            while (at > 0u &&
                   (keys[at - 1u].logical > value.logical ||
                    (keys[at - 1u].logical == value.logical &&
                     keys[at - 1u].paint > value.paint))) {
                keys[at] = keys[at - 1u];
                --at;
            }
            keys[at] = value;
        }
        orig_order = (uint32_t *)malloc(cluster_count * sizeof(uint32_t));
        if (orig_order == NULL) {
            free(keys);
            status = ro_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                  QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                  "cannot allocate original order");
            goto done;
        }
        for (index = 0u; index < cluster_count; ++index) {
            orig_order[index] = keys[index].id;
        }
        for (index = 0u; index < cluster_count; ++index) {
            if (orig_order[index] != cluster_order[index]) {
                reordered = 1;
                break;
            }
        }
        free(keys);
    }
    /* 3. Final block/paragraph/line maps. */
    final_block_of_block = (size_t *)calloc(block_count > 0u ? block_count : 1u,
                                            sizeof(size_t));
    final_para_of_para = (size_t *)calloc(para_count > 0u ? para_count : 1u,
                                          sizeof(size_t));
    final_para_order = (size_t *)calloc(para_count > 0u ? para_count : 1u,
                                        sizeof(size_t));
    line_final_block = (size_t *)malloc((line_count > 0u ? line_count : 1u) *
                                        sizeof(size_t));
    line_final_para = (size_t *)malloc((line_count > 0u ? line_count : 1u) *
                                       sizeof(size_t));
    if (final_block_of_block == NULL || final_para_of_para == NULL ||
        final_para_order == NULL || line_final_block == NULL ||
        line_final_para == NULL) {
        status = ro_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                              QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                              "cannot allocate final index maps");
        goto done;
    }
    for (index = 0u; index < line_count; ++index) {
        line_final_block[index] = (size_t)-1;
        line_final_para[index] = (size_t)-1;
    }
    {
        size_t final_para_index = 0u;
        size_t block_pos;
        for (block_pos = 0u; block_pos < block_count; ++block_pos) {
            size_t block_index = build->block_order[block_pos];
            const RoBlock *block = &build->blocks[block_index];
            size_t para_index;
            final_block_of_block[block_index] = block_pos;
            for (para_index = block->para_start;
                 para_index < block->para_start + block->para_count;
                 ++para_index) {
                const RoPara *para = &build->paras[para_index];
                size_t k;
                final_para_of_para[para_index] = final_para_index;
                final_para_order[final_para_index] = para_index;
                final_para_index++;
                for (k = 0u; k < para->line_count; ++k) {
                    size_t line_index =
                        build->order_lines[para->order_line_start + k];
                    line_final_block[line_index] = block_pos;
                    line_final_para[line_index] =
                        final_para_of_para[para_index];
                }
            }
        }
    }
    /* 4. Public lines. */
    order->lines = (QwPdfReadingLine *)calloc(
        line_count > 0u ? line_count : 1u, sizeof(QwPdfReadingLine));
    if (order->lines == NULL) {
        status = ro_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                              QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                              "cannot allocate reading-order lines");
        goto done;
    }
    for (index = 0u; index < final_line_count; ++index) {
        size_t line_index = build->final_lines[index];
        const RoLine *source = &build->lines[line_index];
        QwPdfReadingLine *line = &order->lines[index];
        line->line_index = index;
        line->block = line_final_block[line_index] != (size_t)-1
                          ? line_final_block[line_index]
                          : 0u;
        line->paragraph = line_final_para[line_index] != (size_t)-1
                              ? line_final_para[line_index]
                              : 0u;
        line->cluster_first = line_cluster_first[index];
        line->cluster_count = source->count;
        line->bbox = source->bbox;
        line->ink_bbox = source->ink;
        line->origin_x = source->origin_x;
        line->origin_y = source->origin_y;
        line->direction_x = source->dir_x;
        line->direction_y = source->dir_y;
        line->flags = source->flags;
        line->writing_mode = source->writing_mode;
        line->direction = source->direction;
        line->paint_first = source->paint_first;
        line->paint_last = source->paint_last;
        line->text = ro_strdup_n(order_text.data != NULL
                                     ? order_text.data + line_text_off[index]
                                     : "",
                                 line_text_len[index]);
        if (line->text == NULL) {
            status = ro_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                  QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                  "cannot allocate line text");
            goto done;
        }
        line->text_bytes = line_text_len[index];
    }
    /* 5. Public blocks. */
    order->blocks = (QwPdfReadingBlock *)calloc(
        block_count > 0u ? block_count : 1u, sizeof(QwPdfReadingBlock));
    if (order->blocks == NULL) {
        status = ro_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                              QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                              "cannot allocate reading-order blocks");
        goto done;
    }
    {
        size_t block_pos;
        for (block_pos = 0u; block_pos < block_count; ++block_pos) {
            const RoBlock *block = &build->blocks[build->block_order[block_pos]];
            QwPdfReadingBlock *out = &order->blocks[block_pos];
            out->kind = block->kind;
            out->flags = block->flags;
            out->confidence = block->confidence;
            out->order_source = block->order_source;
            out->block_index = block_pos;
            out->line_first = block->final_line_start;
            out->line_count = block->line_count;
            out->paragraph_first = final_para_of_para[block->para_start];
            out->paragraph_count = block->para_count;
            out->bbox = block->bbox;
            out->ink_bbox = block->has_ink ? block->ink : block->bbox;
            out->copyable = block->copyable;
            out->column = block->column;
            if (block->kind == QW_PDF_READING_BLOCK_FORMULA) {
                int actual = 0;
                int unmapped = 0;
                ro_formula_flags_for_block(build, block, &actual, &unmapped);
                if (actual) {
                    out->flags |=
                        QW_PDF_READING_BLOCK_FLAG_ACTUAL_TEXT_FORMULA;
                }
                if (unmapped) {
                    out->flags |=
                        QW_PDF_READING_BLOCK_FLAG_UNMAPPED_FORMULA;
                }
            }
            if (out->line_count > 0u) {
                out->cluster_first = order->lines[out->line_first].cluster_first;
                {
                    size_t k;
                    size_t total_clusters = 0u;
                    for (k = 0u; k < out->line_count; ++k) {
                        total_clusters +=
                            order->lines[out->line_first + k].cluster_count;
                    }
                    out->cluster_count = total_clusters;
                }
            }
            out->text = ro_join_public_lines(order->lines, out->line_first,
                                             out->line_count,
                                             &out->text_bytes);
            if (out->text == NULL) {
                status = ro_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                      QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                      "cannot allocate block text");
                goto done;
            }
        }
    }
    /* 6. Public paragraphs. */
    order->paragraphs = (QwPdfReadingParagraph *)calloc(
        para_count > 0u ? para_count : 1u, sizeof(QwPdfReadingParagraph));
    if (order->paragraphs == NULL) {
        status = ro_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                              QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                              "cannot allocate reading-order paragraphs");
        goto done;
    }
    for (index = 0u; index < para_count; ++index) {
        size_t para_index = final_para_order[index];
        const RoPara *para = &build->paras[para_index];
        const RoBlock *block = &build->blocks[para->block];
        QwPdfReadingParagraph *out = &order->paragraphs[index];
        out->kind = block->kind;
        out->flags = para->flags;
        out->confidence = para->confidence;
        out->paragraph_index = index;
        out->block = final_block_of_block[para->block];
        out->line_first = para->final_line_start;
        out->line_count = para->line_count;
        out->bbox = para->bbox;
        if (out->line_count > 0u) {
            size_t k;
            size_t total_clusters = 0u;
            out->cluster_first = order->lines[out->line_first].cluster_first;
            for (k = 0u; k < out->line_count; ++k) {
                total_clusters +=
                    order->lines[out->line_first + k].cluster_count;
            }
            out->cluster_count = total_clusters;
        }
        out->text = ro_join_public_lines(order->lines, out->line_first,
                                         out->line_count, &out->text_bytes);
        if (out->text == NULL) {
            status = ro_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                  QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                  "cannot allocate paragraph text");
            goto done;
        }
    }
    /* 7. Formula spans (display blocks and inline runs). */
    {
        size_t capacity = block_count + line_count * 2u + 8u;
        size_t count = 0u;
        size_t block_pos;
        order->formulas = (QwPdfReadingFormulaSpan *)calloc(
            capacity, sizeof(QwPdfReadingFormulaSpan));
        if (order->formulas == NULL) {
            status = ro_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                  QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                  "cannot allocate formula spans");
            goto done;
        }
        for (block_pos = 0u; block_pos < block_count; ++block_pos) {
            const QwPdfReadingBlock *block = &order->blocks[block_pos];
            if (block->kind == QW_PDF_READING_BLOCK_FORMULA) {
                QwPdfReadingFormulaSpan *span;
                int actual = 0;
                int unmapped = 0;
                const RoBlock *source =
                    &build->blocks[build->block_order[block_pos]];
                ro_formula_flags_for_block(build, source, &actual, &unmapped);
                if (count == capacity) break;
                span = &order->formulas[count];
                memset(span, 0, sizeof(*span));
                span->flags = QW_PDF_READING_FORMULA_FLAG_DISPLAY;
                if (!block->copyable) {
                    span->flags |=
                        QW_PDF_READING_FORMULA_FLAG_GEOMETRY_ONLY;
                }
                if (actual) {
                    span->flags |=
                        QW_PDF_READING_FORMULA_FLAG_ACTUAL_TEXT;
                }
                if (unmapped) {
                    span->flags |= QW_PDF_READING_FORMULA_FLAG_UNMAPPED;
                }
                span->copyable = (uint32_t)block->copyable;
                span->formula_index = count;
                span->block = block_pos;
                span->line = QW_PDF_READING_ORDER_NO_INDEX;
                span->cluster_first = block->cluster_first;
                span->cluster_count = block->cluster_count;
                span->bbox = block->bbox;
                span->ink_bbox = block->ink_bbox;
                span->text = ro_strdup_n(block->text, block->text_bytes);
                if (span->text == NULL) {
                    status = ro_set_error(
                        error, QW_STATUS_ERR_OUT_OF_MEMORY,
                        QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                        "cannot allocate formula text");
                    goto done;
                }
                span->text_bytes = block->text_bytes;
                count++;
                continue;
            }
            if (block->kind == QW_PDF_READING_BLOCK_TABLE ||
                block->kind == QW_PDF_READING_BLOCK_HEADER ||
                block->kind == QW_PDF_READING_BLOCK_FOOTER ||
                block->kind == QW_PDF_READING_BLOCK_ARTIFACT ||
                block->kind == QW_PDF_READING_BLOCK_FOOTNOTE) {
                continue;
            }
            {
                size_t line_ord;
                for (line_ord = 0u; line_ord < block->line_count;
                     ++line_ord) {
                    size_t line_index = block->line_first + line_ord;
                    const QwPdfReadingLine *line =
                        &order->lines[line_index];
                    size_t start = 0u;
                    while (start < line->cluster_count) {
                        size_t start_pos = line->cluster_first + start;
                        uint32_t cluster_id = cluster_order[start_pos];
                        const RoCluster *record =
                            &build->clusters[cluster_id];
                        int candidate =
                            (record->flags & RO_CLUSTER_WHITESPACE) == 0u &&
                            ((record->flags & RO_CLUSTER_MATH) != 0u ||
                             (record->flags & RO_CLUSTER_UNMAPPED) != 0u);
                        size_t end;
                        size_t run_math = 0u;
                        int any_unmapped = 0;
                        int any_actual = 0;
                        QwPdfReadingFormulaSpan *span;
                        int initialized = 0;
                        int ink_initialized = 0;
                        RoBuf text;
                        if (!candidate) {
                            start++;
                            continue;
                        }
                        end = start;
                        while (end < line->cluster_count) {
                            size_t run_pos = line->cluster_first + end;
                            const RoCluster *item =
                                &build->clusters[cluster_order[run_pos]];
                            if ((item->flags & RO_CLUSTER_WHITESPACE) != 0u ||
                                ((item->flags & RO_CLUSTER_MATH) == 0u &&
                                 (item->flags & RO_CLUSTER_UNMAPPED) == 0u)) {
                                break;
                            }
                            if (item->flags & RO_CLUSTER_MATH) run_math++;
                            if (item->flags & RO_CLUSTER_UNMAPPED) {
                                any_unmapped = 1;
                            }
                            if (item->flags & RO_CLUSTER_ACTUAL_TEXT) {
                                any_actual = 1;
                            }
                            end++;
                        }
                        if (!(run_math > 0u || end - start >= 2u)) {
                            start = end;
                            continue;
                        }
                        if (count == capacity) break;
                        span = &order->formulas[count];
                        memset(span, 0, sizeof(*span));
                        ro_buf_init(&text);
                        {
                            size_t scan;
                            for (scan = start; scan < end; ++scan) {
                                size_t reading = line->cluster_first + scan;
                                ro_buf_append(
                                    &text,
                                    order_text.data != NULL
                                        ? order_text.data +
                                              cluster_off[reading]
                                        : "",
                                    cluster_len[reading]);
                            }
                        }
                        if (text.failed) {
                            ro_buf_free(&text);
                            status = ro_set_error(
                                error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                "cannot allocate inline formula text");
                            goto done;
                        }
                        span->flags = QW_PDF_READING_FORMULA_FLAG_INLINE;
                        if (any_actual) {
                            span->flags |=
                                QW_PDF_READING_FORMULA_FLAG_ACTUAL_TEXT;
                        }
                        if (any_unmapped) {
                            span->flags |=
                                QW_PDF_READING_FORMULA_FLAG_UNMAPPED;
                        }
                        span->copyable = text.size > 0u ? 1u : 0u;
                        if (!span->copyable) {
                            span->flags |=
                                QW_PDF_READING_FORMULA_FLAG_GEOMETRY_ONLY;
                        }
                        span->formula_index = count;
                        span->block = block_pos;
                        span->line = line_index;
                        span->cluster_first = line->cluster_first + start;
                        span->cluster_count = end - start;
                        {
                            size_t scan;
                            for (scan = start; scan < end; ++scan) {
                                size_t reading = line->cluster_first + scan;
                                const RoCluster *record2 =
                                    &build->clusters[cluster_order[reading]];
                                ro_rect_union(&span->bbox, &record2->bbox,
                                              &initialized);
                                if (record2->ink_valid) {
                                    ro_rect_union(&span->ink_bbox,
                                                  &record2->ink,
                                                  &ink_initialized);
                                }
                            }
                            if (!ink_initialized) {
                                span->ink_bbox = span->bbox;
                            }
                        }
                        span->text = ro_strdup_n(
                            text.data != NULL ? text.data : "", text.size);
                        if (span->text == NULL) {
                            ro_buf_free(&text);
                            status = ro_set_error(
                                error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                "cannot allocate inline formula text");
                            goto done;
                        }
                        span->text_bytes = text.size;
                        ro_buf_free(&text);
                        count++;
                        start = end;
                    }
                }
            }
        }
        order->formula_count = count;
    }
    /* 8. Text streams. */
    {
        int variant;
        for (variant = 0; variant < 4; ++variant) {
            int paragraph_breaks = (variant & 1) != 0;
            int body_only = (variant & 2) != 0;
            RoBuf buffer;
            size_t block_pos;
            int any_line = 0;
            ro_buf_init(&buffer);
            for (block_pos = 0u; block_pos < block_count; ++block_pos) {
                const QwPdfReadingBlock *block = &order->blocks[block_pos];
                size_t para_ord;
                if (body_only &&
                    (block->kind == QW_PDF_READING_BLOCK_HEADER ||
                     block->kind == QW_PDF_READING_BLOCK_FOOTER ||
                     block->kind == QW_PDF_READING_BLOCK_ARTIFACT)) {
                    continue;
                }
                if (block->kind == QW_PDF_READING_BLOCK_FORMULA &&
                    !block->copyable) {
                    continue;
                }
                for (para_ord = 0u; para_ord < block->paragraph_count;
                     ++para_ord) {
                    const QwPdfReadingParagraph *para =
                        &order->paragraphs[block->paragraph_first + para_ord];
                    size_t line_ord;
                    for (line_ord = 0u; line_ord < para->line_count;
                         ++line_ord) {
                        const QwPdfReadingLine *line =
                            &order->lines[para->line_first + line_ord];
                        if (any_line) {
                            if (paragraph_breaks && line_ord == 0u) {
                                ro_buf_append(&buffer, "\n\n", 2u);
                            } else {
                                ro_buf_append(&buffer, "\n", 1u);
                            }
                        }
                        ro_buf_append(&buffer, line->text, line->text_bytes);
                        any_line = 1;
                    }
                }
            }
            if (buffer.failed) {
                ro_buf_free(&buffer);
                status = ro_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                      QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                      "cannot build reading-order text");
                goto done;
            }
            if (buffer.data == NULL) {
                buffer.data = ro_strdup_n("", 0u);
                if (buffer.data == NULL) {
                    status = ro_set_error(
                        error, QW_STATUS_ERR_OUT_OF_MEMORY,
                        QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                        "cannot allocate text buffer");
                    goto done;
                }
            }
            order->text_variants[variant] = buffer.data;
            order->text_bytes[variant] = buffer.size;
        }
    }
    /* 9. Diagnostics from the page analysis and the semantic extraction. */
    if (build->analysis != NULL) {
        size_t warning_index;
        size_t warning_count =
            qw_pdf_page_analysis_diagnostic_count(build->analysis);
        for (warning_index = 0u; warning_index < warning_count;
             ++warning_index) {
            ro_copy_warnings(order,
                             qw_pdf_page_analysis_diagnostic(build->analysis,
                                                             warning_index));
        }
    }
    if (build->analysis == NULL) {
        /* No analysis: semantic diagnostics are not reachable from here. */
    }
    /* 10. Summary. */
    order->cluster_order = cluster_order;
    cluster_order = NULL;
    order->original_index = original_index;
    original_index = NULL;
    order->layout = layout;
    order->analysis = build->analysis;
    order->info.struct_size = sizeof(order->info);
    order->info.model_version_major = QW_PDF_READING_ORDER_MODEL_VERSION_MAJOR;
    order->info.model_version_minor = QW_PDF_READING_ORDER_MODEL_VERSION_MINOR;
    order->info.model_version_patch = QW_PDF_READING_ORDER_MODEL_VERSION_PATCH;
    order->info.abi_version = QW_PDF_READING_ORDER_ABI_VERSION;
    order->info.page_index = build->page_index;
    order->info.page_count = build->page_count;
    order->info.flags = build->page_flags;
    if (reordered) {
        order->info.flags |= QW_PDF_READING_ORDER_FLAG_REORDERED;
    }
    order->info.order_source = build->order_source;
    order->info.confidence = build->confidence;
    order->info.column_count = build->column_count;
    order->info.line_count = (uint32_t)line_count;
    order->info.block_count = (uint32_t)block_count;
    order->info.paragraph_count = (uint32_t)para_count;
    order->info.cluster_count = (uint32_t)cluster_count;
    order->info.formula_span_count = (uint32_t)order->formula_count;
    order->info.structure_element_count =
        (uint32_t)build->structure_element_count;
    order->info.diagnostic_count = (uint32_t)order->diagnostic_count;
    order->info.crop_box = build->frame;
    order->info.page_width = build->page_width;
    order->info.page_height = build->page_height;
    order->info.rotation = build->page_info.rotation;
    order->info.user_unit = build->page_info.user_unit > 0.0
                                ? build->page_info.user_unit
                                : 1.0;

done:
    ro_buf_free(&order_text);
    free(cluster_order);
    free(original_index);
    free(cluster_off);
    free(cluster_len);
    free(line_cluster_first);
    free(line_text_off);
    free(line_text_len);
    free(final_block_of_block);
    free(final_para_of_para);
    free(final_para_order);
    free(line_final_block);
    free(line_final_para);
    free(emitted);
    free(seen);
    free(orig_order);
    return status;
}

/* ------------------------------------------------------- work teardown --- */

void ro_build_teardown(RoBuild *build) {
    size_t index;
    free(build->clusters);
    for (index = 0u; index < build->line_count; ++index) {
        free(build->lines[index].clusters);
        free(build->lines[index].text);
    }
    free(build->lines);
    for (index = 0u; index < build->table_count; ++index) {
        free(build->tables[index].cells);
        free(build->tables[index].row_first);
        free(build->tables[index].row_count);
    }
    free(build->tables);
    free(build->images);
    for (index = 0u; index < build->span_group_count; ++index) {
        free(build->span_groups[index].lines);
    }
    free(build->span_groups);
    free(build->order_lines);
    free(build->final_lines);
    free(build->blocks);
    free(build->paras);
    free(build->block_order);
    free(build->col_x0);
    free(build->col_x1);
    free(build->gutter_x0);
    free(build->gutter_x1);
    free(build->span_owner);
    memset(build, 0, sizeof(*build));
}
