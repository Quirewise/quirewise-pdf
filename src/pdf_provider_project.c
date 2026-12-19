/* PDF provider Flow emission: maps the reading-order and analysis records into core Flow blocks
 * (headings, paragraphs, captions, footnotes, tables, figures), folds soft
 * continuation headings and cross-page continuations, records the losses the
 * IR cannot express, and provides the per-page entry point. Record building
 * lives in pdf_provider_project_records.c. */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/internal/pdf_internal.h"
#include "quirewise/pdf/pdf_page_analysis.h"
#include "quirewise/pdf/pdf_reading_order.h"
#include "pdf_provider_project.h"
#include "pdf_provider_project_internal.h"
#include "pdf_reading_order_internal.h"
/* --------------------------------------------------------- flow output --- */

static QwBlock *qw_proj_add_flow_text(QwPdfProviderFlow *flow,
                                      const QwProjBlock *src,
                                      QwArena *arena) {
    QwBlock *block = qw_flow_section_add_block(flow->section, src->flow_kind);
    QwRun *run;
    if (block == NULL) {
        return NULL;
    }
    block->bbox = src->bbox;
    block->has_bbox = 1;
    block->has_confidence = 1;
    block->confidence = src->src != NULL
                            ? qw_proj_confidence(src->src->confidence)
                            : 0.5;
    if (src->flow_kind == QW_BLOCK_HEADING) {
        block->heading_level = src->heading_level > 0 ? src->heading_level : 1;
    }
    run = qw_block_add_run(block);
    if (run == NULL) {
        return NULL;
    }
    run->text = qw_arena_strdup(arena, src->text != NULL ? src->text : "");
    if (run->text == NULL) {
        return NULL;
    }
    run->has_bbox = 1;
    run->bbox = src->bbox;
    if (src->style.valid) {
        if (src->style.font_name != NULL) {
            run->style.font_name = qw_arena_strdup(arena,
                                                   src->style.font_name);
        }
        run->style.font_size = src->style.font_size;
        run->style.color = src->style.color;
        run->style.flags = src->style.flags;
        run->has_confidence = 1;
        run->confidence = block->confidence;
    }
    return block;
}

static QwBlock *qw_proj_add_flow_table(QwPdfProviderFlow *flow,
                                       const QwProjBlock *src,
                                       QwArena *arena) {
    QwBlock *block =
        qw_flow_section_add_block(flow->section, QW_BLOCK_TABLE);
    size_t cell;
    if (block == NULL) {
        return NULL;
    }
    if (qw_block_init_table(block, src->rows, src->cols, 0) != QW_STATUS_OK) {
        return NULL;
    }
    for (cell = 0u; cell < block->table.cell_count; cell++) {
        QwCell *target = &block->table.cells[cell];
        if (src->cells[cell] != NULL) {
            target->text = qw_arena_strdup(arena, src->cells[cell]);
            if (target->text == NULL) {
                return NULL;
            }
        }
    }
    block->table.bbox = src->bbox;
    block->table.has_bbox = 1;
    block->table.has_confidence = 1;
    block->table.confidence = src->src != NULL
                                  ? qw_proj_confidence(src->src->confidence)
                                  : 0.5;
    block->bbox = src->bbox;
    block->has_bbox = 1;
    block->has_confidence = 1;
    block->confidence = block->table.confidence;
    return block;
}

static QwBlock *qw_proj_add_flow_image(QwPdfProviderFlow *flow,
                                       const QwProjImage *image,
                                       QwArena *arena) {
    QwBlock *block =
        qw_flow_section_add_block(flow->section, QW_BLOCK_FIGURE);
    QwImage value;
    (void)arena;
    if (block == NULL) {
        return NULL;
    }
    memset(&value, 0, sizeof(value));
    value.media_type = image->media_type;
    value.name = image->name;
    value.href = image->name;
    value.data = image->data;
    value.size = image->size;
    value.pixel_width = image->pixel_width;
    value.pixel_height = image->pixel_height;
    if (qw_block_set_figure(block, &value, NULL) != QW_STATUS_OK) {
        return NULL;
    }
    block->bbox = image->bbox;
    block->has_bbox = 1;
    block->has_confidence = 1;
    block->confidence = 0.60;
    return block;
}

static QwStatus qw_proj_merge_into_tail(QwPdfProviderFlow *flow, QwArena *arena,
                                        const char *text, size_t text_bytes,
                                        const QwBBox *bbox) {
    QwBlock *tail;
    QwRun *last_run;
    const char *previous;
    size_t previous_bytes;
    int hyphen;
    QwBuffer buffer;
    char *merged;

    if (flow->tail_block == NULL) {
        return QW_STATUS_ERR_INTERNAL;
    }
    tail = flow->tail_block;
    if (tail->run_count == 0u) {
        return QW_STATUS_ERR_INTERNAL;
    }
    last_run = &tail->runs[tail->run_count - 1u];
    previous = last_run->text != NULL ? last_run->text : "";
    previous_bytes = strlen(previous);
    hyphen = ro_text_ends_hyphen(previous, previous_bytes);
    qw_buffer_init(&buffer);
    if (qw_buffer_append(&buffer, previous, previous_bytes) != QW_STATUS_OK ||
        qw_proj_append_piece(&buffer, text, text_bytes, hyphen) !=
            QW_STATUS_OK) {
        qw_buffer_free(&buffer);
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    merged = qw_arena_strndup(arena, (const char *)buffer.data, buffer.size);
    qw_buffer_free(&buffer);
    if (merged == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    last_run->text = merged;
    qw_proj_union_bbox(&tail->bbox, bbox);
    return QW_STATUS_OK;
}

static int qw_proj_emit_images_at(QwPdfProviderFlow *flow, QwArena *arena,
                                  const QwProjImage *images, size_t image_count,
                                  size_t position, int *out_error) {
    size_t index;
    *out_error = 0;
    for (index = 0u; index < image_count; index++) {
        if (images[index].insertion == position) {
            QwBlock *image_block =
                qw_proj_add_flow_image(flow, &images[index], arena);
            if (image_block == NULL) {
                *out_error = 1;
                return 0;
            }
            flow->tail_block = image_block;
            flow->tail_paragraph = 0;
            flow->tail_mergeable = 0;
            flow->tail_continues_next = 0;
        }
    }
    return 1;
}

static int qw_proj_emit_flow(QwPdfProviderFlow *flow, QwArena *arena,
                             const QwProjBlock *blocks, size_t block_count,
                             const QwProjImage *images, size_t image_count) {
    size_t index;
    int merge_first = 0;
    int error = 0;

    if (flow->have_page && flow->tail_paragraph &&
        flow->tail_continues_next && block_count > 0u &&
        blocks[0].has_text && !blocks[0].is_table &&
        blocks[0].t14_kind == QW_PDF_READING_BLOCK_PARAGRAPH &&
        blocks[0].src != NULL &&
        (blocks[0].src->flags &
         QW_PDF_READING_BLOCK_FLAG_CONTINUES_PREVIOUS_PAGE) != 0u) {
        merge_first = 1;
    }
    if (flow->have_page && !merge_first) {
        QwBlock *page_break =
            qw_flow_section_add_block(flow->section, QW_BLOCK_PAGE_BREAK);
        if (page_break == NULL) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        flow->tail_block = page_break;
        flow->tail_paragraph = 0;
        flow->tail_mergeable = 0;
        flow->tail_continues_next = 0;
    }
    for (index = 0u; index < block_count; index++) {
        const QwProjBlock *src = &blocks[index];
        int defer_images = merge_first && index == 0u;
        if (!defer_images &&
            !qw_proj_emit_images_at(flow, arena, images, image_count, index,
                                    &error)) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        if (!src->has_text || src->geometry_only) {
            if (defer_images) {
                merge_first = 0;
                if (!qw_proj_emit_images_at(flow, arena, images, image_count,
                                            0u, &error)) {
                    return QW_STATUS_ERR_OUT_OF_MEMORY;
                }
            }
            continue;
        }
        if (defer_images) {
            QwStatus status = qw_proj_merge_into_tail(
                flow, arena, src->text, src->text_bytes, &src->bbox);
            if (status != QW_STATUS_OK) {
                return status;
            }
            flow->tail_paragraph = 1;
            flow->tail_mergeable =
                src->t14_kind == QW_PDF_READING_BLOCK_PARAGRAPH &&
                !qw_proj_ends_terminal(src->text, src->text_bytes);
            flow->tail_continues_next =
                src->src != NULL &&
                        (src->src->flags &
                         QW_PDF_READING_BLOCK_FLAG_CONTINUES_NEXT_PAGE) != 0u
                    ? 1
                    : 0;
            merge_first = 0;
            if (!qw_proj_emit_images_at(flow, arena, images, image_count, 0u,
                                        &error)) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            continue;
        }
        /* A short heading-like line directly following an unterminated body
         * paragraph is a wrapped/emphasised continuation (for example the
         * second line of a TeX test page): fold it into that paragraph. The
         * reading-order heuristics classify short all-caps lines and larger second lines
         * as headings; structure-tagged and numbered headings keep their role. */
        if (src->flow_kind == QW_BLOCK_HEADING && flow->tail_paragraph &&
            flow->tail_mergeable && src->src != NULL &&
            (src->src->flags &
             (QW_PDF_READING_BLOCK_FLAG_STRUCTURE_ORDERED |
              QW_PDF_READING_BLOCK_FLAG_STRUCTURE_TAGGED |
              QW_PDF_READING_BLOCK_FLAG_STRUCTURE_ROLE)) == 0u &&
            !qw_proj_starts_numbered(src->text, src->text_bytes)) {
            QwStatus status = qw_proj_merge_into_tail(
                flow, arena, src->text, src->text_bytes, &src->bbox);
            if (status != QW_STATUS_OK) {
                return status;
            }
            {
                QwBlock *tail = flow->tail_block;
                const char *merged =
                    tail != NULL && tail->run_count > 0u &&
                            tail->runs[tail->run_count - 1u].text != NULL
                        ? tail->runs[tail->run_count - 1u].text
                        : "";
                flow->tail_mergeable =
                    !qw_proj_ends_terminal(merged, strlen(merged));
            }
            flow->tail_paragraph = 1;
            flow->tail_continues_next =
                src->src != NULL &&
                        (src->src->flags &
                         QW_PDF_READING_BLOCK_FLAG_CONTINUES_NEXT_PAGE) != 0u
                    ? 1
                    : 0;
            continue;
        }
        if (src->is_table) {
            QwBlock *table = qw_proj_add_flow_table(flow, src, arena);
            if (table == NULL) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            flow->tail_block = table;
            flow->tail_paragraph = 0;
            flow->tail_mergeable = 0;
            flow->tail_continues_next = 0;
        } else {
            QwBlock *text_block = qw_proj_add_flow_text(flow, src, arena);
            if (text_block == NULL) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            flow->tail_block = text_block;
            flow->tail_paragraph =
                src->flow_kind == QW_BLOCK_PARAGRAPH ? 1 : 0;
            flow->tail_mergeable =
                flow->tail_paragraph &&
                src->t14_kind == QW_PDF_READING_BLOCK_PARAGRAPH &&
                !qw_proj_ends_terminal(src->text, src->text_bytes);
            flow->tail_continues_next =
                flow->tail_paragraph && src->src != NULL &&
                        (src->src->flags &
                         QW_PDF_READING_BLOCK_FLAG_CONTINUES_NEXT_PAGE) != 0u
                    ? 1
                    : 0;
        }
    }
    if (!qw_proj_emit_images_at(flow, arena, images, image_count,
                                block_count, &error)) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    flow->have_page = 1;
    return QW_STATUS_OK;
}

/* Legacy text fallback: used when the page analysis marks every cluster
 * hidden as out-of-page Type 3 text (a known geometry gap for Type 3
 * CharProc text) while the legacy projection still carries the visible text.
 * Lines are grouped by baseline; each line becomes a paragraph. */
static QwStatus qw_proj_emit_legacy_fallback(QwPdfProviderFlow *flow,
                                             const QwPdfPageText *legacy,
                                             const QwPdfPage *page,
                                             QwArena *arena, QwReport *report,
                                             size_t page_index) {
    size_t *order;
    size_t count = 0u;
    size_t index;
    size_t cursor;
    char message[256];
    char location[32];
    QwBBox dummy;

    if (legacy == NULL || legacy->run_count == 0u) {
        return QW_STATUS_OK;
    }
    order = (size_t *)malloc(legacy->run_count * sizeof(size_t));
    if (order == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    for (index = 0u; index < legacy->run_count; index++) {
        const QwPdfTextRun *run = &legacy->runs[index];
        if (run->is_image || run->text == NULL || run->text[0] == '\0') {
            continue;
        }
        /* Insertion sort: top-to-bottom (PDF y up: larger y first), then
         * left-to-right. */
        {
            size_t at = count;
            while (at > 0u) {
                const QwPdfTextRun *prev = &legacy->runs[order[at - 1u]];
                double prev_y = prev->bbox.y1;
                double run_y = run->bbox.y1;
                if (prev_y > run_y + 2.0 ||
                    (fabs(prev_y - run_y) <= 2.0 &&
                     prev->bbox.x0 <= run->bbox.x0)) {
                    break;
                }
                order[at] = order[at - 1u];
                at--;
            }
            order[at] = index;
            count++;
        }
    }
    if (count == 0u) {
        free(order);
        return QW_STATUS_OK;
    }
    if (flow->have_page) {
        QwBlock *page_break =
            qw_flow_section_add_block(flow->section, QW_BLOCK_PAGE_BREAK);
        if (page_break == NULL) {
            free(order);
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        flow->tail_block = page_break;
        flow->tail_paragraph = 0;
        flow->tail_mergeable = 0;
        flow->tail_continues_next = 0;
    }
    memset(&dummy, 0, sizeof(dummy));
    cursor = 0u;
    while (cursor < count) {
        const QwPdfTextRun *first = &legacy->runs[order[cursor]];
        double baseline = first->bbox.y0;
        QwBuffer buffer;
        QwBBox bbox = first->bbox;
        size_t next = cursor + 1u;
        QwBlock *block;
        QwRun *run;
        size_t start;
        size_t end;

        qw_buffer_init(&buffer);
        while (next < count) {
            const QwPdfTextRun *candidate = &legacy->runs[order[next]];
            if (fabs(candidate->bbox.y0 - baseline) > 2.0) {
                break;
            }
            qw_proj_union_bbox(&bbox, &candidate->bbox);
            next++;
        }
        for (index = cursor; index < next; index++) {
            const QwPdfTextRun *run_text = &legacy->runs[order[index]];
            (void)qw_buffer_append_cstr(&buffer, run_text->text);
        }
        qw_proj_trim_bounds((const char *)buffer.data, buffer.size, &start,
                            &end);
        if (start >= end) {
            qw_buffer_free(&buffer);
            cursor = next;
            continue;
        }
        block = qw_flow_section_add_block(flow->section, QW_BLOCK_PARAGRAPH);
        if (block == NULL) {
            qw_buffer_free(&buffer);
            free(order);
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        run = qw_block_add_run(block);
        if (run == NULL) {
            qw_buffer_free(&buffer);
            free(order);
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        run->text = qw_arena_strndup(arena,
                                     (const char *)buffer.data + start,
                                     end - start);
        qw_buffer_free(&buffer);
        if (run->text == NULL) {
            free(order);
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        qw_proj_to_ir_bbox(page, &bbox);
        block->bbox = bbox;
        block->has_bbox = 1;
        block->has_confidence = 1;
        block->confidence = 0.60;
        run->has_bbox = 1;
        run->bbox = bbox;
        flow->tail_block = block;
        flow->tail_paragraph = 1;
        flow->tail_mergeable = 0;
        flow->tail_continues_next = 0;
        cursor = next;
    }
    (void)dummy;
    free(order);
    flow->have_page = 1;
    if (report != NULL) {
        snprintf(location, sizeof(location), "page %zu", page_index + 1u);
        snprintf(message, sizeof(message),
                 "all searchable clusters on the page are hidden as "
                 "out-of-page Type 3 text; the legacy text projection is used "
                 "so the visible Type 3 text is not lost");
        (void)qw_report_add_warning(report, "pdf/provider/text_fallback",
                                    message, location);
    }
    return QW_STATUS_OK;
}

/* ----------------------------------------------------- losses/warnings --- */

static void qw_proj_record_losses(QwReport *report, size_t page_index,
                                  const QwPdfReadingOrderInfo *info,
                                  const QwPdfPageAnalysisInfo *ainfo,
                                  const QwProjClusters *clusters,
                                  size_t formula_geometry, size_t formula_text,
                                  size_t script_clusters, size_t nonbody,
                                  size_t continued, int order_uncertain,
                                  int fallback_used) {
    char detail[448];
    char message[320];
    char location[32];
    size_t page = page_index + 1u;

    if (report == NULL) {
        return;
    }
    snprintf(location, sizeof(location), "page %zu", page);
    if (formula_geometry > 0u) {
        snprintf(detail, sizeof(detail),
                 "page %zu: %zu formula span(s) are geometry-only and have no "
                 "Unicode or ActualText mapping; the text projection keeps "
                 "their geometry/order and emits no text or LaTeX",
                 page, formula_geometry);
        (void)qw_report_add_loss(report, QW_FEATURE_FORMULA,
                                 QW_LOSS_CONTENT, detail);
    }
    if (formula_text > 0u) {
        snprintf(detail, sizeof(detail),
                 "page %zu: %zu mapped formula span(s) are emitted as plain "
                 "text; formula markup/semantics are not represented in the IR",
                 page, formula_text);
        (void)qw_report_add_loss(report, QW_FEATURE_FORMULA,
                                 QW_LOSS_STRUCTURAL, detail);
    }
    if (clusters->hidden_omitted > 0u || clusters->unknown_omitted > 0u ||
        clusters->unmapped_visible > 0u) {
        snprintf(detail, sizeof(detail),
                 "page %zu: %zu hidden, %zu unknown-visibility and %zu "
                 "unmapped text cluster(s) are not part of the searchable text "
                 "projection (visible text plus hidden OCR)",
                 page, clusters->hidden_omitted, clusters->unknown_omitted,
                 clusters->unmapped_visible);
        (void)qw_report_add_loss(report, QW_FEATURE_TEXT, QW_LOSS_CONTENT,
                                 detail);
    }
    if (clusters->dedup_hidden > 0u || clusters->ocr_selected > 0u) {
        snprintf(detail, sizeof(detail),
                 "page %zu: %zu hidden duplicate text cluster(s) were "
                 "deduplicated against the visible copy and %zu hidden OCR "
                 "cluster(s) are emitted as searchable text; the IR has no "
                 "visibility/OCR flag",
                 page, clusters->dedup_hidden, clusters->ocr_selected);
        (void)qw_report_add_loss(report, QW_FEATURE_TEXT, QW_LOSS_STRUCTURAL,
                                 detail);
    }
    if (nonbody > 0u || continued > 0u || order_uncertain || fallback_used) {
        snprintf(detail, sizeof(detail),
                 "page %zu: %zu running header/footer/artifact block(s) are "
                 "flattened to paragraphs, %zu cross-page paragraph "
                 "continuation(s) are merged, and reading-order uncertainty "
                 "flags are not represented%s; flow targets reflow the fixed "
                 "layout",
                 page, nonbody, continued,
                 fallback_used ? " (legacy text fallback used for Type 3 "
                                 "out-of-page text)"
                               : "");
        (void)qw_report_add_loss(report, QW_FEATURE_LAYOUT, QW_LOSS_STRUCTURAL,
                                 detail);
    }
    if ((ainfo->flags & QW_PDF_PAGE_FLAG_HAS_VECTOR_PAINT) != 0u) {
        snprintf(detail, sizeof(detail),
                 "page %zu: vector painting (paths, shadings, patterns or "
                 "annotation appearances) is not projected into the IR; only "
                 "text, real source images, tables and captions are "
                 "represented",
                 page);
        (void)qw_report_add_loss(report, QW_FEATURE_LAYOUT, QW_LOSS_CONTENT,
                                 detail);
    }
    if (script_clusters > 0u) {
        snprintf(detail, sizeof(detail),
                 "page %zu: %zu reduced-size/script cluster(s) are emitted as "
                 "baseline text; superscript/subscript formatting is not "
                 "represented",
                 page, script_clusters);
        (void)qw_report_add_loss(report, QW_FEATURE_STYLE, QW_LOSS_STRUCTURAL,
                                 detail);
    }
    if (order_uncertain) {
        const char *flags = "";
        if ((info->flags & QW_PDF_READING_ORDER_FLAG_AMBIGUOUS_COLUMNS) != 0u) {
            flags = "AMBIGUOUS_COLUMNS";
        } else if ((info->flags &
                    QW_PDF_READING_ORDER_FLAG_STRUCTURE_CONFLICT) != 0u) {
            flags = "STRUCTURE_CONFLICT";
        }
        snprintf(message, sizeof(message),
                 "reading order is uncertain (%s, ORDER_UNCERTAIN; "
                 "confidence %s); the projection keeps the content-stream "
                 "paint order where the page is ambiguous",
                 flags[0] != '\0' ? flags : "ORDER_UNCERTAIN",
                 qw_proj_confidence(info->confidence) >= 0.6 ? "medium" : "low");
        (void)qw_report_add_warning(report, "pdf/provider/order_uncertain",
                                    message, location);
    }
}

/* ------------------------------------------------------------ entry ------- */

QW_PDF_PROVIDER_LOCAL int qw_pdf_provider_project_page(
    QwPdfProviderFlow *flow, QwPdfDocument *document, const QwPdfPage *page,
    const QwPdfPageText *legacy, size_t page_index, QwArena *arena,
    QwReport *report) {
    QwPdfReadingOrder *order = NULL;
    const QwPdfPageAnalysis *analysis;
    const QwPdfLayoutSnapshot *layout;
    QwPdfReadingOrderInfo info;
    QwPdfPageAnalysisInfo ainfo;
    QwProjClusters clusters;
    QwProjLines lines;
    QwProjBlock *blocks = NULL;
    size_t block_count = 0u;
    QwProjImage *images = NULL;
    size_t image_count = 0u;
    size_t formula_geometry = 0u;
    size_t formula_text = 0u;
    size_t script_clusters = 0u;
    size_t nonbody = 0u;
    size_t continued = 0u;
    size_t index;
    int order_uncertain = 0;
    int fallback_used = 0;
    QwError error;
    QwStatus status;

    memset(&clusters, 0, sizeof(clusters));
    memset(&lines, 0, sizeof(lines));
    memset(&info, 0, sizeof(info));
    memset(&ainfo, 0, sizeof(ainfo));
    info.struct_size = sizeof(info);
    ainfo.struct_size = sizeof(ainfo);
    qw_error_clear(&error);
    status = qw_pdf_build_reading_order(document, page, arena, 0u, report,
                                        &order, &error);
    if (status != QW_STATUS_OK) {
        return status;
    }
    analysis = qw_pdf_reading_order_analysis(order);
    layout = qw_pdf_reading_order_layout(order);
    if (analysis == NULL) {
        qw_pdf_reading_order_destroy(order);
        return QW_STATUS_ERR_INTERNAL;
    }
    (void)qw_pdf_reading_order_info(order, &info);
    (void)qw_pdf_page_analysis_info(analysis, &ainfo);

    status = qw_proj_prepare_clusters(&clusters, order, analysis, layout);
    if (status != QW_STATUS_OK) {
        qw_pdf_reading_order_destroy(order);
        return status;
    }
    if (layout != NULL) {
        status = qw_proj_build_lines(&lines, order, &clusters, layout,
                                     analysis, legacy);
        if (status != QW_STATUS_OK) {
            qw_proj_clusters_free(&clusters);
            qw_pdf_reading_order_destroy(order);
            return status;
        }
    }
    status = qw_proj_build_blocks(&blocks, &block_count, page, order, &lines);
    if (status != QW_STATUS_OK) {
        qw_proj_lines_free(&lines);
        qw_proj_clusters_free(&clusters);
        qw_pdf_reading_order_destroy(order);
        return status;
    }
    status = qw_proj_load_images(&images, &image_count, legacy, page, analysis,
                                 &ainfo, blocks, block_count, arena, report,
                                 page_index);
    if (status != QW_STATUS_OK) {
        qw_proj_blocks_free(blocks, block_count);
        qw_proj_lines_free(&lines);
        qw_proj_clusters_free(&clusters);
        qw_pdf_reading_order_destroy(order);
        return status;
    }

    for (index = 0u; index < qw_pdf_reading_order_formula_span_count(order);
         index++) {
        const QwPdfReadingFormulaSpan *span =
            qw_pdf_reading_order_formula_span(order, index);
        if (span == NULL) {
            continue;
        }
        if (span->copyable == 0u ||
            (span->flags & QW_PDF_READING_FORMULA_FLAG_GEOMETRY_ONLY) != 0u) {
            formula_geometry++;
        } else {
            formula_text++;
        }
    }
    for (index = 0u; index < lines.count; index++) {
        script_clusters += lines.script[index];
    }
    for (index = 0u; index < block_count; index++) {
        QwPdfReadingBlockKind kind = blocks[index].t14_kind;
        if (kind == QW_PDF_READING_BLOCK_HEADER ||
            kind == QW_PDF_READING_BLOCK_FOOTER ||
            kind == QW_PDF_READING_BLOCK_ARTIFACT) {
            nonbody++;
        }
        if (blocks[index].src != NULL &&
            (blocks[index].src->flags &
             (QW_PDF_READING_BLOCK_FLAG_CONTINUES_PREVIOUS_PAGE |
              QW_PDF_READING_BLOCK_FLAG_CONTINUES_NEXT_PAGE)) != 0u) {
            continued++;
        }
    }
    if ((info.flags & QW_PDF_READING_ORDER_FLAG_ORDER_UNCERTAIN) != 0u) {
        order_uncertain = 1;
    }

    /* Type 3 out-of-page fallback: every non-blank cluster is hidden only for
     * OUT_OF_PAGE and belongs to a Type 3 font, and no searchable text exists,
     * yet the legacy projection still carries visible text. */
    {
        size_t selected_count = 0u;
        for (index = 0u; index < clusters.count; index++) {
            if (clusters.selected[index] != 0u) {
                selected_count++;
            }
        }
        if (selected_count == 0u && clusters.nonblank_hidden > 0u &&
            clusters.type3_out_of_page == clusters.nonblank_hidden &&
            legacy != NULL) {
            size_t text_runs = 0u;
            for (index = 0u; index < legacy->run_count; index++) {
                if (!legacy->runs[index].is_image &&
                    legacy->runs[index].text != NULL &&
                    legacy->runs[index].text[0] != '\0') {
                    text_runs++;
                }
            }
            if (text_runs > 0u) {
                fallback_used = 1;
                clusters.hidden_omitted = 0u;
                clusters.dedup_hidden = 0u;
            }
        }
    }
    if (fallback_used) {
        status = qw_proj_emit_legacy_fallback(flow, legacy, page, arena,
                                              report, page_index);
    } else {
        status = qw_proj_emit_flow(flow, arena, blocks, block_count, images,
                                   image_count);
    }
    if (status == QW_STATUS_OK) {
        qw_proj_record_losses(report, page_index, &info, &ainfo, &clusters,
                              formula_geometry, formula_text, script_clusters,
                              nonbody, continued, order_uncertain,
                              fallback_used);
    }

    free(images);
    qw_proj_blocks_free(blocks, block_count);
    qw_proj_lines_free(&lines);
    qw_proj_clusters_free(&clusters);
    qw_pdf_reading_order_destroy(order);
    return status;
}
