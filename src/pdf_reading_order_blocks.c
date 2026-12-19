/*
 * Reading order: block/paragraph segmentation, structure-tree priority,
 * final block order and paragraph flags (continuation, hyphenation, indent).
 */

#include "pdf_reading_order_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------- helpers --- */

static void ro_bbox_add(QwPdfLayoutRect *rect, const QwPdfLayoutRect *other,
                        int *initialized) {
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

static const RoLine *ro_order_line(const RoBuild *build, size_t position) {
    return &build->lines[build->order_lines[position]];
}

static double ro_median_body_delta(const RoBuild *build, double median_size) {
    double *deltas;
    size_t count = 0u;
    size_t position;
    double result;
    deltas = (double *)malloc((build->order_line_count + 1u) * sizeof(double));
    if (deltas == NULL) return 1.2 * median_size;
    for (position = 1u; position < build->order_line_count; ++position) {
        const RoLine *prev = ro_order_line(build, position - 1u);
        const RoLine *cur = ro_order_line(build, position);
        double delta;
        if ((prev->flags & QW_PDF_READING_LINE_FLAG_VERTICAL) != 0u) continue;
        if ((cur->flags & QW_PDF_READING_LINE_FLAG_VERTICAL) != 0u) continue;
        if (prev->role == QW_PDF_READING_BLOCK_HEADER ||
            prev->role == QW_PDF_READING_BLOCK_FOOTER ||
            prev->role == QW_PDF_READING_BLOCK_FOOTNOTE ||
            prev->role == QW_PDF_READING_BLOCK_ARTIFACT ||
            prev->role == QW_PDF_READING_BLOCK_TABLE) {
            continue;
        }
        if (cur->role == QW_PDF_READING_BLOCK_HEADER ||
            cur->role == QW_PDF_READING_BLOCK_FOOTER ||
            cur->role == QW_PDF_READING_BLOCK_FOOTNOTE ||
            cur->role == QW_PDF_READING_BLOCK_ARTIFACT ||
            cur->role == QW_PDF_READING_BLOCK_TABLE) {
            continue;
        }
        delta = prev->bbox.y1 - cur->bbox.y1;
        if (delta <= 0.0 || delta > 3.0 * median_size) continue;
        deltas[count++] = delta;
    }
    if (count == 0u) {
        free(deltas);
        return 1.2 * median_size;
    }
    {
        size_t index;
        for (index = 1u; index < count; ++index) {
            double value = deltas[index];
            size_t at = index;
            while (at > 0u && deltas[at - 1u] > value) {
                deltas[at] = deltas[at - 1u];
                --at;
            }
            deltas[at] = value;
        }
    }
    result = deltas[count / 2u];
    free(deltas);
    if (result < 1.05 * median_size) result = 1.05 * median_size;
    return result;
}

static int ro_add_para(RoBuild *build, QwPdfReadingBlockKind kind,
                       size_t block_index, size_t order_start,
                       size_t line_count) {
    RoPara *para;
    int initialized = 0;
    size_t index;
    if (build->para_count == build->para_capacity) {
        size_t next = build->para_capacity == 0u ? 32u
                                                 : build->para_capacity * 2u;
        RoPara *grown = (RoPara *)realloc(build->paras,
                                          next * sizeof(RoPara));
        if (grown == NULL) return 0;
        memset(grown + build->para_capacity, 0,
               (next - build->para_capacity) * sizeof(RoPara));
        build->paras = grown;
        build->para_capacity = next;
    }
    para = &build->paras[build->para_count];
    memset(para, 0, sizeof(*para));
    para->kind = kind;
    para->block = block_index;
    para->order_line_start = order_start;
    para->line_count = line_count;
    para->first_paint = 0xFFFFFFFFu;
    for (index = 0u; index < line_count; ++index) {
        const RoLine *line = ro_order_line(build, order_start + index);
        ro_bbox_add(&para->bbox, &line->bbox, &initialized);
        if (line->paint_first < para->first_paint) {
            para->first_paint = line->paint_first;
        }
    }
    build->para_count++;
    return 1;
}

static int ro_add_block(RoBuild *build, QwPdfReadingBlockKind kind,
                        size_t order_start, size_t line_count,
                        size_t para_start, size_t para_count,
                        uint32_t column) {
    RoBlock *block;
    int initialized = 0;
    int ink_initialized = 0;
    size_t index;
    uint32_t paint_first = 0xFFFFFFFFu;
    uint32_t paint_last = 0u;
    if (build->block_count == build->block_capacity) {
        size_t next = build->block_capacity == 0u ? 32u
                                                  : build->block_capacity * 2u;
        RoBlock *grown = (RoBlock *)realloc(build->blocks,
                                            next * sizeof(RoBlock));
        if (grown == NULL) return 0;
        memset(grown + build->block_capacity, 0,
               (next - build->block_capacity) * sizeof(RoBlock));
        build->blocks = grown;
        build->block_capacity = next;
    }
    block = &build->blocks[build->block_count];
    memset(block, 0, sizeof(*block));
    block->kind = kind;
    block->confidence = QW_PDF_READING_CONFIDENCE_HIGH;
    block->order_line_start = order_start;
    block->line_count = line_count;
    block->para_start = para_start;
    block->para_count = para_count;
    block->orig_rank = build->block_count;
    block->structure_rank = QW_PDF_READING_ORDER_NO_INDEX;
    block->column = column;
    block->copyable = 1;
    for (index = 0u; index < line_count; ++index) {
        const RoLine *line = ro_order_line(build, order_start + index);
        ro_bbox_add(&block->bbox, &line->bbox, &initialized);
        if (line->has_ink) {
            ro_bbox_add(&block->ink, &line->ink, &ink_initialized);
        }
        if (line->paint_first < paint_first) paint_first = line->paint_first;
        if (line->paint_last > paint_last) paint_last = line->paint_last;
    }
    block->has_ink = ink_initialized;
    if (!ink_initialized) block->ink = block->bbox;
    block->first_paint = paint_first;
    block->last_paint = paint_last;
    if (kind == QW_PDF_READING_BLOCK_FORMULA) {
        int any_text = 0;
        for (index = 0u; index < line_count; ++index) {
            const RoLine *line = ro_order_line(build, order_start + index);
            if (ro_trimmed_length(line->text, line->text_bytes) > 0u) {
                any_text = 1;
                break;
            }
        }
        block->copyable = any_text;
    }
    build->block_count++;
    return 1;
}

/* ----------------------------------------------------------- segmentation --- */

static int ro_is_vertical_line(const RoLine *line) {
    return (line->flags & QW_PDF_READING_LINE_FLAG_VERTICAL) != 0u;
}

static int ro_flow_key(const RoBuild *build, const RoLine *line) {
    if (ro_is_vertical_line(line)) return -1000000;
    if (line->spanning) return -2;
    if (build->column_count >= 2u &&
        line->column != (uint32_t)QW_PDF_READING_ORDER_NO_INDEX) {
        return (int)line->column;
    }
    return 0;
}

static double ro_region_left(const RoBuild *build, const RoLine *line) {
    if (build->column_count >= 2u &&
        line->column != (uint32_t)QW_PDF_READING_ORDER_NO_INDEX) {
        return build->col_x0[line->column];
    }
    return build->body_x0;
}

static double ro_region_right(const RoBuild *build, const RoLine *line) {
    if (build->column_count >= 2u &&
        line->column != (uint32_t)QW_PDF_READING_ORDER_NO_INDEX) {
        return build->col_x1[line->column];
    }
    return build->body_x1;
}

static int ro_line_is_bullet_start(const RoLine *line) {
    return ro_line_has_bullet(line->text, line->text_bytes) ||
           ro_line_has_numbered_item(line->text, line->text_bytes);
}

static int ro_text_starts_word(const char *text, size_t bytes,
                               const char *word) {
    size_t end;
    size_t length = strlen(word);
    size_t index;
    while (bytes > 0u && (text[0] == ' ' || text[0] == '\t' ||
                          text[0] == '\n' || text[0] == '\r')) {
        text++;
        bytes--;
    }
    end = bytes;
    while (end > 0u && (text[end - 1u] == ' ' || text[end - 1u] == '\t' ||
                        text[end - 1u] == '\n' || text[end - 1u] == '\r')) {
        end--;
    }
    if (end < length) return 0;
    for (index = 0u; index < length; ++index) {
        char a = text[index];
        char b = word[index];
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
        if (a != b) return 0;
    }
    if (end == length) return 1;
    return text[length] == ':' || text[length] == '.' ||
           text[length] == ' ' || text[length] == '\t';
}

static void ro_text_trim(const char *text, size_t bytes, const char **out,
                         size_t *out_bytes) {
    while (bytes > 0u && (text[0] == ' ' || text[0] == '\t' ||
                          text[0] == '\n' || text[0] == '\r')) {
        text++;
        bytes--;
    }
    while (bytes > 0u && (text[bytes - 1u] == ' ' || text[bytes - 1u] == '\t' ||
                          text[bytes - 1u] == '\n' ||
                          text[bytes - 1u] == '\r')) {
        bytes--;
    }
    *out = text;
    *out_bytes = bytes;
}

static int ro_segment_pass(RoBuild *build, double median_size,
                           double median_delta) {
    size_t position = 0u;
    size_t count = build->order_line_count;
    while (position < count) {
        const RoLine *first = ro_order_line(build, position);
        QwPdfReadingBlockKind kind = (QwPdfReadingBlockKind)first->role;
        size_t start = position;
        size_t end = position + 1u;
        size_t para_start = build->para_count;
        size_t para_count;
        uint32_t column = (uint32_t)QW_PDF_READING_ORDER_NO_INDEX;

        if (kind == QW_PDF_READING_BLOCK_HEADER ||
            kind == QW_PDF_READING_BLOCK_FOOTER ||
            kind == QW_PDF_READING_BLOCK_ARTIFACT) {
            while (end < count) {
                const RoLine *cur = ro_order_line(build, end);
                if ((QwPdfReadingBlockKind)cur->role != kind) break;
                end++;
            }
            if (!ro_add_para(build, kind, build->block_count, start,
                             end - start)) {
                return 0;
            }
            para_count = 1u;
        } else if (kind == QW_PDF_READING_BLOCK_FOOTNOTE) {
            while (end < count) {
                const RoLine *prev = ro_order_line(build, end - 1u);
                const RoLine *cur = ro_order_line(build, end);
                double delta;
                if ((QwPdfReadingBlockKind)cur->role != kind) break;
                if (ro_is_vertical_line(prev) || ro_is_vertical_line(cur)) {
                    break;
                }
                delta = prev->orig_top - cur->orig_top;
                if (delta > 1.6 * median_size) break;
                if (fabs(cur->max_up - prev->max_up) >
                    0.12 * median_size) {
                    break;
                }
                end++;
            }
            if (!ro_add_para(build, kind, build->block_count, start,
                             end - start)) {
                return 0;
            }
            para_count = 1u;
        } else if (kind == QW_PDF_READING_BLOCK_TABLE) {
            uint32_t table_id = first->table;
            while (end < count) {
                const RoLine *cur = ro_order_line(build, end);
                if ((QwPdfReadingBlockKind)cur->role != kind ||
                    cur->table != table_id) {
                    break;
                }
                end++;
            }
            {
                size_t row_start = start;
                size_t row_pos = start + 1u;
                while (row_pos <= end) {
                    int row_break =
                        row_pos == end ||
                        ro_order_line(build, row_pos)->row !=
                            ro_order_line(build, row_start)->row;
                    if (row_break) {
                        if (!ro_add_para(build, kind, build->block_count,
                                         row_start, row_pos - row_start)) {
                            return 0;
                        }
                        row_start = row_pos;
                    }
                    row_pos++;
                }
            }
            para_count = build->para_count - para_start;
        } else {
            int flow = ro_flow_key(build, first);
            int break_indent = 0;
            while (end < count) {
                const RoLine *prev = ro_order_line(build, end - 1u);
                const RoLine *cur = ro_order_line(build, end);
                double delta;
                if ((QwPdfReadingBlockKind)cur->role != kind) break;
                if (ro_is_vertical_line(prev) || ro_is_vertical_line(cur)) {
                    break;
                }
                if (ro_flow_key(build, cur) != flow) break;
                delta = prev->orig_top - cur->orig_top;
                if (kind == QW_PDF_READING_BLOCK_LIST_ITEM) {
                    if (ro_line_is_bullet_start(cur)) break;
                    if (delta > 1.45 * median_delta) break;
                    end++;
                    continue;
                }
                if (kind == QW_PDF_READING_BLOCK_TITLE ||
                    kind == QW_PDF_READING_BLOCK_HEADING ||
                    kind == QW_PDF_READING_BLOCK_CAPTION ||
                    kind == QW_PDF_READING_BLOCK_FORMULA) {
                    double limit = 1.3 * median_delta;
                    if (limit < 1.0 * median_size) limit = 1.0 * median_size;
                    if (delta > limit) break;
                    if (fabs(cur->max_up - prev->max_up) >
                        0.12 * median_size) {
                        break;
                    }
                    end++;
                    continue;
                }
                /* Body paragraph rules. */
                {
                    double gap_limit = 1.45 * median_delta;
                    double region_right = ro_region_right(build, prev);
                    double region_left = ro_region_left(build, cur);
                    if (gap_limit < 1.15 * median_size) {
                        gap_limit = 1.15 * median_size;
                    }
                    if (delta > gap_limit) break;
                    if (prev->bbox.x1 < region_right - 5.0 * median_size) {
                        break;
                    }
                    if (cur->bbox.x0 - region_left >
                        0.8 * median_size) {
                        break_indent = 1;
                        break;
                    }
                    if (fabs(cur->max_up - prev->max_up) >
                        0.12 * median_size) {
                        break;
                    }
                }
                end++;
            }
            (void)break_indent;
            if (!ro_add_para(build, kind, build->block_count, start,
                             end - start)) {
                return 0;
            }
            para_count = 1u;
            if (!ro_is_vertical_line(first)) {
                int c = ro_flow_key(build, first);
                if (c >= 0 && build->column_count >= 2u) {
                    column = (uint32_t)c;
                } else if (c == -2) {
                    column = (uint32_t)QW_PDF_READING_ORDER_NO_INDEX;
                } else if (build->column_count >= 1u &&
                           first->column !=
                               (uint32_t)QW_PDF_READING_ORDER_NO_INDEX) {
                    column = first->column;
                }
            }
        }
        if (!ro_add_block(build, kind, start, end - start, para_start,
                          para_count, column)) {
            return 0;
        }
        position = end;
    }
    return 1;
}

/* Post-pass semantic roles that need block context: abstract, author,
 * references. */
static void ro_post_pass_roles(RoBuild *build) {
    size_t index;
    int abstract_pending = 0;
    int references_pending = 0;
    size_t title_block = QW_PDF_READING_ORDER_NO_INDEX;

    for (index = 0u; index < build->block_count; ++index) {
        RoBlock *block = &build->blocks[index];
        const RoLine *first = ro_order_line(build, block->order_line_start);
        const RoLine *last =
            ro_order_line(build, block->order_line_start +
                                     block->line_count - 1u);
        if (block->kind == QW_PDF_READING_BLOCK_TITLE &&
            title_block == QW_PDF_READING_ORDER_NO_INDEX) {
            title_block = index;
        }
        if (block->kind == QW_PDF_READING_BLOCK_HEADING) {
            abstract_pending =
                ro_text_starts_word(first->text, first->text_bytes,
                                    "abstract");
            references_pending =
                ro_text_starts_word(first->text, first->text_bytes,
                                    "references") ||
                ro_text_starts_word(first->text, first->text_bytes,
                                    "bibliography");
            continue;
        }
        if (block->kind == QW_PDF_READING_BLOCK_PARAGRAPH) {
            if (abstract_pending) {
                block->kind = QW_PDF_READING_BLOCK_ABSTRACT;
                abstract_pending = 0;
            } else if (ro_text_starts_word(first->text, first->text_bytes,
                                           "abstract")) {
                block->kind = QW_PDF_READING_BLOCK_ABSTRACT;
            } else if (references_pending) {
                block->kind = QW_PDF_READING_BLOCK_REFERENCE;
            } else if (title_block != QW_PDF_READING_ORDER_NO_INDEX &&
                       index == title_block + 1u) {
                if (block->line_count <= 2u &&
                    ro_trimmed_length(last->text, last->text_bytes) > 0u &&
                    !ro_text_has_terminal_punctuation(last->text,
                                                      last->text_bytes) &&
                    first->bbox.x1 - first->bbox.x0 <
                        0.85 * (build->body_x1 - build->body_x0)) {
                    block->kind = QW_PDF_READING_BLOCK_AUTHOR;
                }
            }
        } else if (block->kind != QW_PDF_READING_BLOCK_PARAGRAPH) {
            abstract_pending = 0;
            if (block->kind != QW_PDF_READING_BLOCK_REFERENCE) {
                references_pending = 0;
            }
        }
    }
    /* Mirror block kinds into paragraphs. */
    for (index = 0u; index < build->para_count; ++index) {
        RoPara *para = &build->paras[index];
        if (para->block < build->block_count) {
            para->kind = build->blocks[para->block].kind;
        }
    }
}

/* ------------------------------------------------------------- structure --- */

static QwPdfReadingBlockKind ro_structure_tag_kind(const char *tag) {
    if (tag == NULL) return (QwPdfReadingBlockKind)0;
    if (strcmp(tag, "Title") == 0) return QW_PDF_READING_BLOCK_TITLE;
    if (strcmp(tag, "H") == 0 || strcmp(tag, "H1") == 0 ||
        strcmp(tag, "H2") == 0 || strcmp(tag, "H3") == 0 ||
        strcmp(tag, "H4") == 0 || strcmp(tag, "H5") == 0 ||
        strcmp(tag, "H6") == 0) {
        return QW_PDF_READING_BLOCK_HEADING;
    }
    if (strcmp(tag, "P") == 0) return QW_PDF_READING_BLOCK_PARAGRAPH;
    if (strcmp(tag, "Caption") == 0 || strcmp(tag, "Figure") == 0 ||
        strcmp(tag, "Fig") == 0) {
        return QW_PDF_READING_BLOCK_CAPTION;
    }
    if (strcmp(tag, "Table") == 0 || strcmp(tag, "TR") == 0 ||
        strcmp(tag, "TD") == 0 || strcmp(tag, "TH") == 0 ||
        strcmp(tag, "THead") == 0 || strcmp(tag, "TBody") == 0) {
        return QW_PDF_READING_BLOCK_TABLE;
    }
    if (strcmp(tag, "Note") == 0 || strcmp(tag, "Footnote") == 0 ||
        strcmp(tag, "Endnote") == 0) {
        return QW_PDF_READING_BLOCK_FOOTNOTE;
    }
    if (strcmp(tag, "Reference") == 0 || strcmp(tag, "BibEntry") == 0 ||
        strcmp(tag, "Bibliography") == 0) {
        return QW_PDF_READING_BLOCK_REFERENCE;
    }
    if (strcmp(tag, "Abstract") == 0) return QW_PDF_READING_BLOCK_ABSTRACT;
    if (strcmp(tag, "Author") == 0) return QW_PDF_READING_BLOCK_AUTHOR;
    if (strcmp(tag, "L") == 0 || strcmp(tag, "LI") == 0 ||
        strcmp(tag, "LBody") == 0) {
        return QW_PDF_READING_BLOCK_LIST_ITEM;
    }
    if (strcmp(tag, "Formula") == 0) return QW_PDF_READING_BLOCK_FORMULA;
    return (QwPdfReadingBlockKind)0;
}

static int ro_block_common_struct(const RoBuild *build, const RoBlock *block,
                                  uint32_t *out_element) {
    uint32_t element = 0u;
    size_t line_index;
    for (line_index = 0u; line_index < block->line_count; ++line_index) {
        const RoLine *line =
            ro_order_line(build, block->order_line_start + line_index);
        size_t cluster_index;
        for (cluster_index = 0u; cluster_index < line->count;
             ++cluster_index) {
            const RoCluster *record =
                &build->clusters[line->clusters[cluster_index]];
            if (record->struct_element == 0u) {
                /* Blank/whitespace clusters inside a marked-content span are
                 * not bound to the structure element by the page analysis;
                 * they do not make a tagged text block untagged. */
                if ((record->flags & RO_CLUSTER_WHITESPACE) != 0u) continue;
                return 0;
            }
            if (element == 0u) element = record->struct_element;
            else if (element != record->struct_element) return 0;
        }
    }
    if (element == 0u) return 0;
    *out_element = element;
    return 1;
}

static int ro_mcid_rank_cmp(const void *left, const void *right) {
    const uint32_t *a = (const uint32_t *)left;
    const uint32_t *b = (const uint32_t *)right;
    if (a[0] != b[0]) return a[0] < b[0] ? -1 : 1;
    return 0;
}

static int ro_mcid_rank_find(const uint32_t *table, size_t count,
                             uint32_t mcid, size_t *out_rank) {
    size_t lo = 0u;
    size_t hi = count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2u;
        if (table[mid * 2u] == mcid) {
            *out_rank = (size_t)table[mid * 2u + 1u];
            return 1;
        }
        if (table[mid * 2u] < mcid) lo = mid + 1u;
        else hi = mid;
    }
    return 0;
}

int ro_apply_structure(RoBuild *build) {
    QwPdfPageAnalysisInfo analysis_info;
    int tagged = 0;
    int conflict = 0;
    int valid = 0;
    int untagged = 0;
    size_t index;
    uint32_t *rank_table = NULL;
    size_t rank_count = 0u;
    int structure_ok = 0;

    memset(&analysis_info, 0, sizeof(analysis_info));
    analysis_info.struct_size = sizeof(analysis_info);
    if (build->analysis != NULL &&
        qw_pdf_page_analysis_info(build->analysis, &analysis_info) ==
            QW_STATUS_OK) {
        tagged = (analysis_info.flags & QW_PDF_PAGE_FLAG_PAGE_TAGGED) != 0u;
        conflict =
            (analysis_info.flags & QW_PDF_PAGE_FLAG_STRUCTURE_CONFLICT) != 0u;
        valid = (analysis_info.flags & QW_PDF_PAGE_FLAG_STRUCTURE_VALID) != 0u;
        untagged = (analysis_info.flags & QW_PDF_PAGE_FLAG_UNTAGGED) != 0u;
    }
    build->tagged = tagged;
    build->structure_conflict = conflict;
    build->structure_valid = valid;
    build->structure_element_count = analysis_info.struct_element_count;
    build->use_structure = !build->ignore_structure &&
                           build->layout_matches_analysis &&
                           build->analysis != NULL && tagged && valid &&
                           !conflict;

    if (build->analysis == NULL) {
        /* Structure was not consulted (layout-only path): geometric order. */
        build->order_source = QW_PDF_READING_ORDER_SOURCE_GEOMETRY;
        build->confidence = build->ambiguous_columns
                                ? QW_PDF_READING_CONFIDENCE_MEDIUM
                                : QW_PDF_READING_CONFIDENCE_HIGH;
    } else if (untagged || !tagged) {
        build->page_flags |= QW_PDF_READING_ORDER_FLAG_UNTAGGED;
        build->order_source = QW_PDF_READING_ORDER_SOURCE_GEOMETRY;
        build->confidence = build->ambiguous_columns
                                ? QW_PDF_READING_CONFIDENCE_MEDIUM
                                : QW_PDF_READING_CONFIDENCE_HIGH;
    }

    /* Structure role refinement (when the structure is valid and mapped). */
    if (build->analysis != NULL && tagged && valid && !conflict &&
        build->layout_matches_analysis && !build->ignore_structure) {
        for (index = 0u; index < build->block_count; ++index) {
            RoBlock *block = &build->blocks[index];
            uint32_t element = 0u;
            const QwPdfStructElement *record;
            QwPdfReadingBlockKind mapped;
            if (block->kind == QW_PDF_READING_BLOCK_HEADER ||
                block->kind == QW_PDF_READING_BLOCK_FOOTER ||
                block->kind == QW_PDF_READING_BLOCK_ARTIFACT ||
                block->kind == QW_PDF_READING_BLOCK_TABLE) {
                continue;
            }
            if (!ro_block_common_struct(build, block, &element)) continue;
            record = qw_pdf_page_analysis_struct_element(build->analysis,
                                                         element - 1u);
            if (record == NULL) continue;
            mapped = ro_structure_tag_kind(record->tag);
            if (mapped == 0) continue;
            if (block->kind != mapped) {
                block->kind = mapped;
            }
            /* An explicit structure tag takes precedence over geometric
             * role guesses (an all-caps /P paragraph stays a paragraph). */
            block->flags |= QW_PDF_READING_BLOCK_FLAG_STRUCTURE_ROLE;
        }
        /* Mirror role changes back into paragraphs. */
        for (index = 0u; index < build->para_count; ++index) {
            RoPara *para = &build->paras[index];
            if (para->block < build->block_count) {
                para->kind = build->blocks[para->block].kind;
            }
        }
    }

    /* Build the MCID -> structure rank table (element DFS order, then the
     * element's /K order). */
    if (build->use_structure) {
        size_t element_index;
        size_t capacity = 0u;
        for (element_index = 0u;
             element_index < build->structure_element_count;
             ++element_index) {
            uint32_t mcid_count = 0u;
            (void)qw_pdf_page_analysis_element_mcids(build->analysis,
                                                     element_index,
                                                     &mcid_count);
            capacity += mcid_count;
        }
        if (capacity > 0u && capacity <= 65536u * 64u) {
            rank_table = (uint32_t *)malloc(capacity * 2u *
                                            sizeof(uint32_t));
            if (rank_table == NULL) {
                return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                    QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                    "cannot allocate MCID rank table");
            }
            for (element_index = 0u;
                 element_index < build->structure_element_count;
                 ++element_index) {
                uint32_t mcid_count = 0u;
                const uint32_t *mcids =
                    qw_pdf_page_analysis_element_mcids(build->analysis,
                                                       element_index,
                                                       &mcid_count);
                uint32_t m;
                for (m = 0u; m < mcid_count; ++m) {
                    rank_table[rank_count * 2u] = mcids[m];
                    rank_table[rank_count * 2u + 1u] =
                        (uint32_t)rank_count;
                    rank_count++;
                }
            }
            qsort(rank_table, rank_count, 2u * sizeof(uint32_t),
                  ro_mcid_rank_cmp);
            /* Duplicate MCIDs would mean a conflict; treat as unmapped. */
            {
                size_t k;
                for (k = 1u; k < rank_count; ++k) {
                    if (rank_table[k * 2u] ==
                        rank_table[(k - 1u) * 2u]) {
                        build->use_structure = 0;
                        break;
                    }
                }
            }
        } else {
            build->use_structure = 0;
        }
    }
    if (build->use_structure && rank_count > 0u) {
        int covered = 1;
        for (index = 0u; index < build->block_count; ++index) {
            RoBlock *block = &build->blocks[index];
            size_t line_index;
            size_t min_rank = (size_t)-1;
            size_t max_rank = 0u;
            size_t distinct = 0u;
            uint32_t *seen_mcids;
            size_t seen_capacity = 0u;
            int untagged_block = 0;
            if (block->kind == QW_PDF_READING_BLOCK_HEADER ||
                block->kind == QW_PDF_READING_BLOCK_FOOTER ||
                block->kind == QW_PDF_READING_BLOCK_ARTIFACT) {
                continue;
            }
            for (line_index = 0u; line_index < block->line_count; ++line_index) {
                const RoLine *line =
                    ro_order_line(build, block->order_line_start + line_index);
                seen_capacity += line->count;
            }
            seen_mcids = (uint32_t *)malloc((seen_capacity + 1u) *
                                            sizeof(uint32_t));
            if (seen_mcids == NULL) {
                free(rank_table);
                return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                    QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                    "cannot allocate MCID block state");
            }
            for (line_index = 0u; line_index < block->line_count; ++line_index) {
                const RoLine *line =
                    ro_order_line(build, block->order_line_start + line_index);
                size_t cluster_index;
                for (cluster_index = 0u; cluster_index < line->count;
                     ++cluster_index) {
                    const RoCluster *record =
                        &build->clusters[line->clusters[cluster_index]];
                    size_t rank;
                    size_t m;
                    if (record->mcid == QW_PDF_PAGE_ANALYSIS_NO_MCID ||
                        !ro_mcid_rank_find(rank_table, rank_count,
                                           record->mcid, &rank)) {
                        untagged_block = 1;
                        break;
                    }
                    for (m = 0u; m < distinct; ++m) {
                        if (seen_mcids[m] == record->mcid) break;
                    }
                    if (m == distinct) {
                        seen_mcids[distinct++] = record->mcid;
                    }
                    if (rank < min_rank) min_rank = rank;
                    if (rank > max_rank) max_rank = rank;
                }
                if (untagged_block) break;
            }
            free(seen_mcids);
            if (!untagged_block && distinct > 0u && min_rank != (size_t)-1 &&
                max_rank - min_rank + 1u == distinct) {
                block->structure_tagged = 1;
                block->structure_rank = min_rank;
                block->flags |= QW_PDF_READING_BLOCK_FLAG_STRUCTURE_TAGGED;
            } else {
                covered = 0;
            }
        }
        if (covered) structure_ok = 1;
    }
    if (build->block_order == NULL) {
        build->block_order = (size_t *)malloc(
            (build->block_count > 0u ? build->block_count : 1u) *
            sizeof(size_t));
        if (build->block_order == NULL) {
            free(rank_table);
            return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                "cannot allocate block order");
        }
    }
    if (structure_ok) {
        size_t out = 0u;
        size_t body_count = 0u;
        size_t *body;
        size_t i;
        body = (size_t *)malloc((build->block_count + 1u) * sizeof(size_t));
        if (body == NULL) {
            free(rank_table);
            return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                "cannot allocate structure body order");
        }
        for (i = 0u; i < build->block_count; ++i) {
            if (build->blocks[i].kind == QW_PDF_READING_BLOCK_HEADER) {
                build->block_order[out++] = i;
            }
        }
        for (i = 0u; i < build->block_count; ++i) {
            if (build->blocks[i].kind == QW_PDF_READING_BLOCK_HEADER ||
                build->blocks[i].kind == QW_PDF_READING_BLOCK_FOOTER ||
                build->blocks[i].kind == QW_PDF_READING_BLOCK_ARTIFACT) {
                continue;
            }
            body[body_count++] = i;
        }
        /* Stable insertion sort by structure rank. */
        for (i = 1u; i < body_count; ++i) {
            size_t value = body[i];
            size_t at = i;
            while (at > 0u &&
                   (build->blocks[body[at - 1u]].structure_rank >
                        build->blocks[value].structure_rank ||
                    (build->blocks[body[at - 1u]].structure_rank ==
                         build->blocks[value].structure_rank &&
                     body[at - 1u] > value))) {
                body[at] = body[at - 1u];
                --at;
            }
            body[at] = value;
        }
        for (i = 0u; i < body_count; ++i) {
            build->blocks[body[i]].flags |=
                QW_PDF_READING_BLOCK_FLAG_STRUCTURE_ORDERED;
            build->block_order[out++] = body[i];
        }
        for (i = 0u; i < build->block_count; ++i) {
            if (build->blocks[i].kind == QW_PDF_READING_BLOCK_FOOTER) {
                build->block_order[out++] = i;
            }
        }
        for (i = 0u; i < build->block_count; ++i) {
            if (build->blocks[i].kind == QW_PDF_READING_BLOCK_ARTIFACT) {
                build->block_order[out++] = i;
            }
        }
        free(body);
        build->page_flags |= QW_PDF_READING_ORDER_FLAG_STRUCTURE_VERIFIED;
        build->page_flags &=
            ~((uint32_t)QW_PDF_READING_ORDER_FLAG_AMBIGUOUS_COLUMNS |
              (uint32_t)QW_PDF_READING_ORDER_FLAG_ORDER_UNCERTAIN);
        build->order_source = QW_PDF_READING_ORDER_SOURCE_STRUCTURE |
                              QW_PDF_READING_ORDER_SOURCE_GEOMETRY;
        build->confidence = QW_PDF_READING_CONFIDENCE_HIGH;
    } else {
        int i;
        for (i = 0; i < (int)build->block_count; ++i) {
            build->block_order[i] = (size_t)i;
        }
        if (build->analysis != NULL && tagged && conflict) {
            build->page_flags |=
                QW_PDF_READING_ORDER_FLAG_STRUCTURE_CONFLICT |
                QW_PDF_READING_ORDER_FLAG_GEOMETRY_FALLBACK |
                QW_PDF_READING_ORDER_FLAG_ORDER_UNCERTAIN;
            build->order_source = QW_PDF_READING_ORDER_SOURCE_GEOMETRY;
            build->confidence = QW_PDF_READING_CONFIDENCE_MEDIUM;
        } else if (build->analysis != NULL && tagged &&
                   (!build->layout_matches_analysis ||
                    build->ignore_structure)) {
            build->page_flags |=
                QW_PDF_READING_ORDER_FLAG_STRUCTURE_UNMAPPED |
                QW_PDF_READING_ORDER_FLAG_GEOMETRY_FALLBACK;
            build->order_source = QW_PDF_READING_ORDER_SOURCE_GEOMETRY;
            build->confidence = QW_PDF_READING_CONFIDENCE_MEDIUM;
        } else if (build->analysis != NULL && tagged) {
            build->page_flags |=
                QW_PDF_READING_ORDER_FLAG_STRUCTURE_PARTIAL |
                QW_PDF_READING_ORDER_FLAG_GEOMETRY_FALLBACK |
                QW_PDF_READING_ORDER_FLAG_ORDER_UNCERTAIN;
            build->order_source = QW_PDF_READING_ORDER_SOURCE_GEOMETRY;
            build->confidence = QW_PDF_READING_CONFIDENCE_MEDIUM;
        } else {
            build->order_source = QW_PDF_READING_ORDER_SOURCE_GEOMETRY;
        }
        if (build->ambiguous_columns) {
            build->order_source = QW_PDF_READING_ORDER_SOURCE_PAINT;
            build->confidence = QW_PDF_READING_CONFIDENCE_MEDIUM;
        }
    }
    free(rank_table);
    /* Page confidence: heuristic roles/columns cap it at MEDIUM. */
    if (build->confidence == QW_PDF_READING_CONFIDENCE_HIGH &&
        build->has_rtl && build->has_ltr) {
        build->page_flags |= QW_PDF_READING_ORDER_FLAG_MIXED_DIRECTION;
    }
    if (build->has_rtl && build->has_ltr) {
        build->page_flags |= QW_PDF_READING_ORDER_FLAG_MIXED_DIRECTION;
    }
    if (build->has_vertical && build->has_horizontal) {
        build->page_flags |= QW_PDF_READING_ORDER_FLAG_MIXED_DIRECTION;
    }
    return QW_STATUS_OK;
}

/* ---------------------------------------------------------- final order --- */

int ro_finalize_block_order(RoBuild *build) {
    size_t index;
    size_t used = 0u;

    if (build->block_order == NULL) {
        build->block_order = (size_t *)malloc(
            (build->block_count > 0u ? build->block_count : 1u) *
            sizeof(size_t));
        if (build->block_order == NULL) {
            return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                "cannot allocate block order");
        }
        for (index = 0u; index < build->block_count; ++index) {
            build->block_order[index] = index;
        }
    }
    build->final_lines = (size_t *)calloc(
        build->order_line_count > 0u ? build->order_line_count : 1u,
        sizeof(size_t));
    if (build->final_lines == NULL) {
        return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                            QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                            "cannot allocate final line order");
    }
    for (index = 0u; index < build->block_count; ++index) {
        RoBlock *block = &build->blocks[build->block_order[index]];
        size_t line_index;
        block->final_line_start = used;
        for (line_index = 0u; line_index < block->line_count; ++line_index) {
            build->final_lines[used++] =
                build->order_lines[block->order_line_start + line_index];
        }
    }
    if (used != build->order_line_count) {
        return ro_set_error(build->error, QW_STATUS_ERR_INTERNAL,
                            QW_PDF_READING_ORDER_ERROR_INTERNAL,
                            "final line order does not cover every line");
    }
    for (index = 0u; index < build->para_count; ++index) {
        RoPara *para = &build->paras[index];
        const RoBlock *block = &build->blocks[para->block];
        para->final_line_start =
            block->final_line_start +
            (para->order_line_start - block->order_line_start);
    }
    for (index = 0u; index < build->order_line_count; ++index) {
        build->lines[build->final_lines[index]].order = index;
    }
    /* Blocks moved by structure priority relative to the geometric order. */
    for (index = 0u; index < build->block_count; ++index) {
        if (build->block_order[index] != index) {
            build->blocks[build->block_order[index]].flags |=
                QW_PDF_READING_BLOCK_FLAG_REORDERED;
        }
    }
    /* Block provenance / confidence. */
    for (index = 0u; index < build->block_count; ++index) {
        RoBlock *block = &build->blocks[index];
        uint32_t role_confidence;
        if (block->flags & QW_PDF_READING_BLOCK_FLAG_STRUCTURE_ORDERED) {
            block->order_source = QW_PDF_READING_ORDER_SOURCE_STRUCTURE |
                                  QW_PDF_READING_ORDER_SOURCE_GEOMETRY;
        } else {
            block->order_source = build->order_source;
        }
        if (block->kind == QW_PDF_READING_BLOCK_PARAGRAPH ||
            block->kind == QW_PDF_READING_BLOCK_TABLE ||
            block->kind == QW_PDF_READING_BLOCK_UNKNOWN) {
            role_confidence = build->confidence;
        } else if (block->kind == QW_PDF_READING_BLOCK_ARTIFACT) {
            role_confidence = QW_PDF_READING_CONFIDENCE_HIGH;
        } else if (block->flags &
                   QW_PDF_READING_BLOCK_FLAG_STRUCTURE_ROLE) {
            role_confidence = QW_PDF_READING_CONFIDENCE_HIGH;
        } else {
            role_confidence = QW_PDF_READING_CONFIDENCE_MEDIUM;
        }
        if (role_confidence > build->confidence) {
            role_confidence = build->confidence;
        }
        block->confidence = role_confidence;
        if (block->flags & QW_PDF_READING_BLOCK_FLAG_STRUCTURE_ROLE) {
            if (block->confidence < QW_PDF_READING_CONFIDENCE_MEDIUM) {
                block->confidence = QW_PDF_READING_CONFIDENCE_MEDIUM;
            }
        }
        if (block->kind == QW_PDF_READING_BLOCK_HEADER ||
            block->kind == QW_PDF_READING_BLOCK_FOOTER) {
            build->page_flags |= block->kind == QW_PDF_READING_BLOCK_HEADER
                                     ? QW_PDF_READING_ORDER_FLAG_HEADER_DETECTED
                                     : QW_PDF_READING_ORDER_FLAG_FOOTER_DETECTED;
        }
        if (block->kind == QW_PDF_READING_BLOCK_FOOTNOTE) {
            build->page_flags |= QW_PDF_READING_ORDER_FLAG_FOOTNOTE_DETECTED;
        }
        if (block->kind == QW_PDF_READING_BLOCK_ARTIFACT) {
            build->page_flags |= QW_PDF_READING_ORDER_FLAG_ARTIFACTS_PRESENT;
        }
        if (block->kind == QW_PDF_READING_BLOCK_FORMULA) {
            build->page_flags |= QW_PDF_READING_ORDER_FLAG_FORMULA_DETECTED;
            if (!block->copyable) {
                block->flags |=
                    QW_PDF_READING_BLOCK_FLAG_GEOMETRY_ONLY_FORMULA;
            }
        }
        if (block->kind == QW_PDF_READING_BLOCK_TABLE) {
            build->page_flags |= QW_PDF_READING_ORDER_FLAG_TABLE_DETECTED;
        }
    }
    for (index = 0u; index < build->para_count; ++index) {
        RoPara *para = &build->paras[index];
        if (para->block < build->block_count) {
            para->confidence = build->blocks[para->block].confidence;
        }
    }
    return QW_STATUS_OK;
}

/* ----------------------------------------------------------- para flags --- */

static int ro_para_is_body_kind(QwPdfReadingBlockKind kind) {
    return kind == QW_PDF_READING_BLOCK_PARAGRAPH ||
           kind == QW_PDF_READING_BLOCK_ABSTRACT ||
           kind == QW_PDF_READING_BLOCK_AUTHOR ||
           kind == QW_PDF_READING_BLOCK_REFERENCE ||
           kind == QW_PDF_READING_BLOCK_LIST_ITEM;
}

int ro_apply_paragraph_flags(RoBuild *build) {
    double median_size = ro_median_line_size(build);
    double median_delta = ro_median_body_delta(build, median_size);
    size_t index;
    size_t previous_body = QW_PDF_READING_ORDER_NO_INDEX;
    size_t previous_flow_pos = QW_PDF_READING_ORDER_NO_INDEX;

    /* Hyphenation and indentation flags. */
    for (index = 0u; index < build->para_count; ++index) {
        RoPara *para = &build->paras[index];
        size_t line_index;
        const RoLine *first;
        if (para->line_count == 0u) continue;
        first = ro_order_line(build, para->order_line_start);
        for (line_index = 0u; line_index < para->line_count; ++line_index) {
            RoLine *line = &build->lines[build->order_lines
                                             [para->order_line_start +
                                              line_index]];
            if (ro_text_ends_hyphen(line->text, line->text_bytes)) {
                line->flags |= QW_PDF_READING_LINE_FLAG_HYPHEN_END;
                if (line_index + 1u < para->line_count &&
                    para->kind != QW_PDF_READING_BLOCK_FORMULA) {
                    para->flags |=
                        QW_PDF_READING_PARA_FLAG_HYPHENATED_END;
                }
            }
        }
        if (!ro_is_vertical_line(first) &&
            (para->kind == QW_PDF_READING_BLOCK_PARAGRAPH ||
             para->kind == QW_PDF_READING_BLOCK_ABSTRACT ||
             para->kind == QW_PDF_READING_BLOCK_TITLE ||
             para->kind == QW_PDF_READING_BLOCK_HEADING ||
             para->kind == QW_PDF_READING_BLOCK_AUTHOR ||
             para->kind == QW_PDF_READING_BLOCK_REFERENCE ||
             para->kind == QW_PDF_READING_BLOCK_LIST_ITEM ||
             para->kind == QW_PDF_READING_BLOCK_CAPTION)) {
            double region_left = ro_region_left(build, first);
            if ((para->kind == QW_PDF_READING_BLOCK_PARAGRAPH ||
                 para->kind == QW_PDF_READING_BLOCK_ABSTRACT) &&
                first->bbox.x0 - region_left > 0.8 * median_size) {
                para->flags |= QW_PDF_READING_PARA_FLAG_INDENTED;
            }
        }
        if (!ro_is_vertical_line(first) &&
            (para->kind == QW_PDF_READING_BLOCK_PARAGRAPH ||
             para->kind == QW_PDF_READING_BLOCK_ABSTRACT ||
             para->kind == QW_PDF_READING_BLOCK_TITLE ||
             para->kind == QW_PDF_READING_BLOCK_HEADING ||
             para->kind == QW_PDF_READING_BLOCK_AUTHOR ||
             para->kind == QW_PDF_READING_BLOCK_REFERENCE ||
             para->kind == QW_PDF_READING_BLOCK_LIST_ITEM ||
             para->kind == QW_PDF_READING_BLOCK_CAPTION)) {
            /* Blank line before: compare with the previous body paragraph in
             * the same flow. */
            int flow = ro_flow_key(build, first);
            if (previous_body != QW_PDF_READING_ORDER_NO_INDEX) {
                const RoPara *prev = &build->paras[previous_body];
                const RoLine *prev_last =
                    ro_order_line(build, prev->order_line_start +
                                            prev->line_count - 1u);
                if (ro_flow_key(build, prev_last) == flow) {
                    double delta = prev_last->orig_top - first->orig_top;
                    double gap_limit = 1.45 * median_delta;
                    if (gap_limit < 1.15 * median_size) {
                        gap_limit = 1.15 * median_size;
                    }
                    if (delta > gap_limit &&
                        (para->kind == QW_PDF_READING_BLOCK_PARAGRAPH ||
                         para->kind == QW_PDF_READING_BLOCK_ABSTRACT)) {
                        para->flags |=
                            QW_PDF_READING_PARA_FLAG_BLANK_LINE_BEFORE;
                    }
                }
            }
            previous_body = index;
            previous_flow_pos = index;
        }
    }
    (void)previous_flow_pos;

    /* Cross-page continuation heuristics on the final block order. */
    {
        size_t first_body = QW_PDF_READING_ORDER_NO_INDEX;
        size_t last_body = QW_PDF_READING_ORDER_NO_INDEX;
        size_t order_index;
        for (order_index = 0u; order_index < build->block_count; ++order_index) {
            size_t block_index = build->block_order[order_index];
            QwPdfReadingBlockKind kind = build->blocks[block_index].kind;
            if (kind == QW_PDF_READING_BLOCK_HEADER ||
                kind == QW_PDF_READING_BLOCK_FOOTER ||
                kind == QW_PDF_READING_BLOCK_ARTIFACT ||
                kind == QW_PDF_READING_BLOCK_TABLE ||
                kind == QW_PDF_READING_BLOCK_FORMULA) {
                continue;
            }
            if (first_body == QW_PDF_READING_ORDER_NO_INDEX) {
                first_body = block_index;
            }
            if (kind == QW_PDF_READING_BLOCK_PARAGRAPH ||
                kind == QW_PDF_READING_BLOCK_ABSTRACT ||
                kind == QW_PDF_READING_BLOCK_AUTHOR ||
                kind == QW_PDF_READING_BLOCK_REFERENCE ||
                kind == QW_PDF_READING_BLOCK_LIST_ITEM) {
                last_body = block_index;
            }
        }
        if (first_body != QW_PDF_READING_ORDER_NO_INDEX &&
            build->blocks[first_body].kind ==
                QW_PDF_READING_BLOCK_PARAGRAPH) {
            RoBlock *block = &build->blocks[first_body];
            const RoLine *first =
                ro_order_line(build, block->order_line_start);
            if (ro_text_starts_continuation(first->text,
                                            first->text_bytes)) {
                size_t para;
                block->flags |=
                    QW_PDF_READING_BLOCK_FLAG_CONTINUES_PREVIOUS_PAGE;
                for (para = block->para_start;
                     para < block->para_start + block->para_count; ++para) {
                    build->paras[para].flags |=
                        QW_PDF_READING_PARA_FLAG_CONTINUES_PREVIOUS_PAGE;
                }
                build->page_flags |=
                    QW_PDF_READING_ORDER_FLAG_PAGE_CONTINUATION;
            }
        }
        if (last_body != QW_PDF_READING_ORDER_NO_INDEX &&
            build->blocks[last_body].kind ==
                QW_PDF_READING_BLOCK_PARAGRAPH) {
            RoBlock *block = &build->blocks[last_body];
            const RoLine *last =
                ro_order_line(build, block->order_line_start +
                                       block->line_count - 1u);
            const char *trimmed;
            size_t trimmed_bytes;
            int continues = 0;
            ro_text_trim(last->text, last->text_bytes, &trimmed,
                         &trimmed_bytes);
            if (trimmed_bytes > 0u &&
                !ro_text_has_terminal_punctuation(trimmed, trimmed_bytes)) {
                unsigned char end_char =
                    (unsigned char)trimmed[trimmed_bytes - 1u];
                int ends_dash =
                    end_char == '-' ||
                    (trimmed_bytes >= 3u &&
                     (memcmp(trimmed + trimmed_bytes - 3u, "\xE2\x80\x90",
                             3) == 0 ||
                      memcmp(trimmed + trimmed_bytes - 3u, "\xE2\x80\x94",
                             3) == 0));
                /* A single line ending in a plain word is a weak signal of a
                 * page break (a one-line label or poster line would be
                 * misread); require a multi-line paragraph or a visible
                 * continuation mark (comma or dash). */
                if (block->line_count >= 2u || ends_dash ||
                    end_char == ',') {
                    if ((end_char >= 'a' && end_char <= 'z') ||
                        (end_char >= 'A' && end_char <= 'Z') ||
                        (end_char >= '0' && end_char <= '9') ||
                        end_char == ',' || ends_dash) {
                        continues = 1;
                    }
                }
            }
            if (continues) {
                size_t para;
                block->flags |=
                    QW_PDF_READING_BLOCK_FLAG_CONTINUES_NEXT_PAGE;
                for (para = block->para_start;
                     para < block->para_start + block->para_count; ++para) {
                    build->paras[para].flags |=
                        QW_PDF_READING_PARA_FLAG_CONTINUES_NEXT_PAGE;
                }
                build->page_flags |=
                    QW_PDF_READING_ORDER_FLAG_PAGE_CONTINUATION;
            }
        }
    }
    (void)ro_para_is_body_kind;
    return QW_STATUS_OK;
}

int ro_segment_blocks(RoBuild *build) {
    double median_size = ro_median_line_size(build);
    double median_delta = ro_median_body_delta(build, median_size);
    if (!ro_segment_pass(build, median_size, median_delta)) {
        return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                            QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                            "cannot segment reading-order blocks");
    }
    ro_post_pass_roles(build);
    return QW_STATUS_OK;
}

int ro_order_and_segment(RoBuild *build) {
    int status;
    status = ro_detect_columns(build);
    if (status != QW_STATUS_OK) return status;
    status = ro_detect_formulas(build);
    if (status != QW_STATUS_OK) return status;
    status = ro_build_order_lines(build);
    if (status != QW_STATUS_OK) return status;
    status = ro_segment_blocks(build);
    if (status != QW_STATUS_OK) return status;
    status = ro_apply_structure(build);
    if (status != QW_STATUS_OK) return status;
    status = ro_finalize_block_order(build);
    if (status != QW_STATUS_OK) return status;
    status = ro_apply_paragraph_flags(build);
    if (status != QW_STATUS_OK) return status;
    return QW_STATUS_OK;
}
