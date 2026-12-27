/*
 * Reading order: cluster working records, line grouping/splitting and
 * table-region detection. See pdf_reading_order.h for the public contract.
 */

#include "pdf_reading_order_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

int ro_set_error(QwError *error, int status, const char *code,
                 const char *message) {
    if (error != NULL) {
        qw_error_set(error, (QwStatus)status, code, message);
    }
    return status;
}

int ro_valid_scalar(uint32_t scalar) {
    return scalar != 0u && scalar <= 0x10FFFFu &&
           !(scalar >= 0xD800u && scalar <= 0xDFFFu);
}

uint32_t ro_utf8_encode(uint32_t scalar, char *out) {
    if (scalar < 0x80u) {
        out[0] = (char)scalar;
        return 1u;
    }
    if (scalar < 0x800u) {
        out[0] = (char)(0xC0u | (scalar >> 6));
        out[1] = (char)(0x80u | (scalar & 0x3Fu));
        return 2u;
    }
    if (scalar < 0x10000u) {
        out[0] = (char)(0xE0u | (scalar >> 12));
        out[1] = (char)(0x80u | ((scalar >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (scalar & 0x3Fu));
        return 3u;
    }
    out[0] = (char)(0xF0u | (scalar >> 18));
    out[1] = (char)(0x80u | ((scalar >> 12) & 0x3Fu));
    out[2] = (char)(0x80u | ((scalar >> 6) & 0x3Fu));
    out[3] = (char)(0x80u | (scalar & 0x3Fu));
    return 4u;
}

/* ---------------------------------------------------------------- bbox --- */

static void ro_rect_reset(QwPdfLayoutRect *rect) {
    rect->x0 = rect->y0 = 0.0;
    rect->x1 = rect->y1 = 0.0;
}

static void ro_rect_add_point(QwPdfLayoutRect *rect, double x, double y,
                              int *initialized) {
    if (!*initialized) {
        rect->x0 = rect->x1 = x;
        rect->y0 = rect->y1 = y;
        *initialized = 1;
        return;
    }
    if (x < rect->x0) rect->x0 = x;
    if (x > rect->x1) rect->x1 = x;
    if (y < rect->y0) rect->y0 = y;
    if (y > rect->y1) rect->y1 = y;
}

static void ro_rect_add_rect(QwPdfLayoutRect *rect,
                             const QwPdfLayoutRect *other, int *initialized) {
    ro_rect_add_point(rect, other->x0, other->y0, initialized);
    ro_rect_add_point(rect, other->x1, other->y1, initialized);
}

/* A horizontal ActualText span can paint from right to left with
 * individually positioned, positive-advance glyphs. Its selection quad
 * starts at the first painted glyph. For line grouping only, project a
 * contiguous run from the leftmost glyph to avoid a fictitious column gap. */
static QwPdfLayoutQuad ro_line_quad(const QwPdfLayoutSnapshot *layout,
                                    const QwPdfLayoutCluster *cluster) {
    QwPdfLayoutQuad quad = cluster->selection_quad;
    const QwPdfLayoutGlyph *prev = NULL;
    uint32_t i;
    if (cluster->mapping_source != QW_PDF_LAYOUT_MAP_ACTUAL_TEXT ||
        cluster->glyph_count < 2 || cluster->baseline.dy != 0 ||
        cluster->baseline.dx <= 0) return quad;
    for (i = 0; i < cluster->glyph_count; ++i) {
        const QwPdfLayoutGlyph *g = qw_pdf_layout_glyph(layout, cluster->glyph_first + i);
        if (!g || g->advance.dx < 0 || g->advance.dy != 0 ||
            (prev && (g->origin.y != prev->origin.y ||
             fabs(g->origin.x + g->advance.dx - prev->origin.x) > 0.01))) return quad;
        prev = g;
    }
    if (prev) {
        double shift = prev->origin.x - quad.corner[0].x;
        for (i = 0; i < 4; ++i) quad.corner[i].x += shift;
    }
    return quad;
}

static void ro_quad_bbox(const QwPdfLayoutQuad *quad, QwPdfLayoutRect *out) {
    int initialized = 0;
    int corner;
    ro_rect_reset(out);
    for (corner = 0; corner < 4; ++corner) {
        ro_rect_add_point(out, quad->corner[corner].x, quad->corner[corner].y,
                          &initialized);
    }
}

static void ro_quad_along(const QwPdfLayoutQuad *quad, double dir_x,
                          double dir_y, double *out_min, double *out_max) {
    double minimum = 0.0;
    double maximum = 0.0;
    int corner;
    for (corner = 0; corner < 4; ++corner) {
        double along = dir_x * quad->corner[corner].x +
                       dir_y * quad->corner[corner].y;
        if (corner == 0 || along < minimum) minimum = along;
        if (corner == 0 || along > maximum) maximum = along;
    }
    *out_min = minimum;
    *out_max = maximum;
}

static int ro_unit_direction(double dx, double dy, double *out_x,
                             double *out_y) {
    double length = sqrt(dx * dx + dy * dy);
    if (!(length > 1e-6) || !isfinite(length)) {
        *out_x = 1.0;
        *out_y = 0.0;
        return 0;
    }
    *out_x = dx / length;
    *out_y = dy / length;
    return 1;
}

static double ro_up_length(const QwPdfLayoutCluster *cluster) {
    double dx = cluster->selection_quad.corner[3].x -
                cluster->selection_quad.corner[0].x;
    double dy = cluster->selection_quad.corner[3].y -
                cluster->selection_quad.corner[0].y;
    double length = sqrt(dx * dx + dy * dy);
    return length > 1e-6 && isfinite(length) ? length : 1.0;
}

/* ----------------------------------------------------------- font names --- */

static int ro_contains_ci(const char *text, const char *needle) {
    size_t text_len;
    size_t needle_len;
    size_t start;
    size_t pos;
    if (text == NULL || needle == NULL) return 0;
    text_len = strlen(text);
    needle_len = strlen(needle);
    if (needle_len == 0u || text_len < needle_len) return 0;
    for (start = 0u; start + needle_len <= text_len; ++start) {
        int match = 1;
        for (pos = 0u; pos < needle_len; ++pos) {
            char a = text[start + pos];
            char b = needle[pos];
            if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
            if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
            if (a != b) {
                match = 0;
                break;
            }
        }
        if (match) return 1;
    }
    return 0;
}

int ro_font_is_math(const char *base_name, const char *family_name) {
    static const char *const tokens[] = {
        "CMMI", "CMSY", "CMEX", "CMBX", "CMR", "CMTI", "CMSS", "CMBSY",
        "LMMATH", "LATINMODERNMATH", "MSAM", "MSBM", "MTMI", "MTSY", "MTEX",
        "MATHTIME", "STIX", "CAMBRIA", "EUCID", "EUCLID", "MATHPI",
        "MATHEMATICAL", "NEWTX", "TXMATH", "PX-MATH", "KATEX", "ASANA"
    };
    size_t token;
    for (token = 0u; token < sizeof(tokens) / sizeof(tokens[0]); ++token) {
        if (ro_contains_ci(base_name, tokens[token]) ||
            ro_contains_ci(family_name, tokens[token])) {
            return 1;
        }
    }
    return 0;
}

int ro_font_is_bold_like(const char *base_name) {
    return ro_contains_ci(base_name, "BOLD") ||
           ro_contains_ci(base_name, "BLACK") ||
           ro_contains_ci(base_name, "HEAVY");
}

/* ------------------------------------------------------------ clusters --- */

static uint32_t ro_cluster_font(const QwPdfLayoutSnapshot *layout,
                                const QwPdfLayoutCluster *cluster) {
    const QwPdfLayoutGlyph *glyph;
    const QwPdfLayoutSourceChar *source;
    if (cluster->glyph_count > 0u) {
        glyph = qw_pdf_layout_glyph(layout, cluster->glyph_first);
        if (glyph != NULL) return glyph->font;
    }
    if (cluster->source_count > 0u) {
        source = qw_pdf_layout_source(layout, cluster->source_first);
        if (source != NULL) return source->font;
    }
    return QW_PDF_LAYOUT_NO_FONT;
}

static int ro_cluster_is_whitespace(const QwPdfLayoutCluster *cluster) {
    return (cluster->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_WHITESPACE) != 0u ||
           cluster->visibility == QW_PDF_LAYOUT_VISIBILITY_BLANK;
}

static int ro_cluster_is_unmapped(const QwPdfLayoutCluster *cluster) {
    return cluster->unicode_count == 0u ||
           cluster->mapping_source == QW_PDF_LAYOUT_MAP_NONE ||
           (cluster->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_UNMAPPED) != 0u;
}

int ro_build_cluster_info(RoBuild *build) {
    const QwPdfLayoutSnapshot *layout = build->layout;
    size_t index;

    if (layout == NULL || build->cluster_count == 0u) {
        return QW_STATUS_OK;
    }
    build->clusters = (RoCluster *)calloc(build->cluster_count,
                                          sizeof(*build->clusters));
    if (build->clusters == NULL) {
        return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                            QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                            "cannot allocate reading-order cluster records");
    }
    for (index = 0u; index < build->cluster_count; ++index) {
        const QwPdfLayoutCluster *cluster =
            qw_pdf_layout_cluster(layout, (uint32_t)index);
        RoCluster *record = &build->clusters[index];
        const QwPdfLayoutFont *font;
        const char *base_name = NULL;
        const char *family_name = NULL;
        double dir_x = 1.0;
        double dir_y = 0.0;
        int vertical;
        if (cluster == NULL) {
            return ro_set_error(build->error, QW_STATUS_ERR_INTERNAL,
                                QW_PDF_READING_ORDER_ERROR_INTERNAL,
                                "layout cluster is inaccessible");
        }
        record->id = (uint32_t)index;
        record->font = ro_cluster_font(layout, cluster);
        record->writing_mode = (uint32_t)cluster->writing_mode;
        record->direction = (uint32_t)cluster->direction;
        vertical = cluster->writing_mode == QW_PDF_LAYOUT_WRITING_VERTICAL ||
                   cluster->direction == QW_PDF_LAYOUT_DIRECTION_TTB ||
                   cluster->direction == QW_PDF_LAYOUT_DIRECTION_BTT;
        (void)ro_unit_direction(cluster->baseline.dx, cluster->baseline.dy,
                                &dir_x, &dir_y);
        if (cluster->baseline.dx == 0.0 && cluster->baseline.dy == 0.0) {
            (void)ro_unit_direction(
                cluster->selection_quad.corner[1].x -
                    cluster->selection_quad.corner[0].x,
                cluster->selection_quad.corner[1].y -
                    cluster->selection_quad.corner[0].y,
                &dir_x, &dir_y);
        }
        record->dir_x = dir_x;
        record->dir_y = dir_y;
        QwPdfLayoutQuad line_quad = ro_line_quad(layout, cluster);
        record->ref_x = line_quad.corner[0].x;
        record->ref_y = cluster->selection_quad.corner[0].y;
        record->perp = -dir_y * record->ref_x + dir_x * record->ref_y;
        record->pos = dir_x * record->ref_x + dir_y * record->ref_y;
        record->size = ro_up_length(cluster);
        ro_quad_bbox(&line_quad, &record->bbox);
        record->center_x = 0.5 * (record->bbox.x0 + record->bbox.x1);
        record->center_y = 0.5 * (record->bbox.y0 + record->bbox.y1);
        if ((cluster->ink_flags & QW_PDF_LAYOUT_INK_VALID) != 0u) {
            record->ink = cluster->ink_bounds;
            record->ink_valid = 1;
        } else {
            record->ink = record->bbox;
            record->ink_valid = 0;
        }
        if (ro_cluster_is_unmapped(cluster)) {
            record->flags |= RO_CLUSTER_UNMAPPED;
        }
        if (ro_cluster_is_whitespace(cluster)) {
            record->flags |= RO_CLUSTER_WHITESPACE;
        }
        if (vertical) {
            record->flags |= RO_CLUSTER_VERTICAL;
        }
        if (cluster->direction == QW_PDF_LAYOUT_DIRECTION_RTL ||
            (cluster->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_RTL) != 0u) {
            record->flags |= RO_CLUSTER_RTL;
        }
        if ((cluster->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_ACTUAL_TEXT) != 0u ||
            cluster->mapping_source == QW_PDF_LAYOUT_MAP_ACTUAL_TEXT) {
            record->flags |= RO_CLUSTER_ACTUAL_TEXT;
        }
        font = qw_pdf_layout_font(layout, record->font);
        if (font != NULL) {
            base_name = qw_pdf_layout_font_base_name(layout, record->font,
                                                     NULL);
            family_name = qw_pdf_layout_font_family_name(layout, record->font,
                                                         NULL);
            if (ro_font_is_math(base_name, family_name)) {
                record->flags |= RO_CLUSTER_MATH;
            }
        }
        if (build->layout_matches_analysis && build->analysis != NULL) {
            const QwPdfClusterAnalysis *hint =
                qw_pdf_page_analysis_cluster(build->analysis, index);
            if (hint != NULL) {
                record->mcid = hint->mcid;
                record->struct_element = hint->struct_element;
                record->actual_text_span = hint->actual_text_span;
                if ((hint->cluster_flags &
                     QW_PDF_CLUSTER_FLAG_ARTIFACT) != 0u) {
                    record->flags |= RO_CLUSTER_ARTIFACT;
                }
                if (hint->actual_text_span > 0u) {
                    record->flags |= RO_CLUSTER_ACTUAL_TEXT;
                }
            } else {
                record->mcid = QW_PDF_PAGE_ANALYSIS_NO_MCID;
            }
        } else {
            record->mcid = QW_PDF_PAGE_ANALYSIS_NO_MCID;
        }
    }
    return QW_STATUS_OK;
}

/* --------------------------------------------------------------- lines --- */

static int ro_line_push(RoLine *line, uint32_t cluster) {
    if (line->count == line->capacity) {
        size_t next = line->capacity == 0u ? 8u : line->capacity * 2u;
        uint32_t *grown = (uint32_t *)realloc(line->clusters,
                                              next * sizeof(uint32_t));
        if (grown == NULL) return 0;
        line->clusters = grown;
        line->capacity = next;
    }
    line->clusters[line->count++] = cluster;
    return 1;
}

static int ro_add_raw_line(RoBuild *build, const RoCluster *record,
                           int artifact) {
    RoLine *line;
    if (build->line_count == build->line_capacity) {
        size_t next = build->line_capacity == 0u ? 32u
                                                 : build->line_capacity * 2u;
        RoLine *grown = (RoLine *)realloc(build->lines, next * sizeof(RoLine));
        if (grown == NULL) return 0;
        memset(grown + build->line_capacity, 0,
               (next - build->line_capacity) * sizeof(RoLine));
        build->lines = grown;
        build->line_capacity = next;
    }
    line = &build->lines[build->line_count++];
    memset(line, 0, sizeof(*line));
    line->dir_x = record->dir_x;
    line->dir_y = record->dir_y;
    line->anchor = record->perp;
    line->max_up = record->size;
    line->writing_mode = record->writing_mode;
    line->direction = record->direction;
    line->flags = artifact ? QW_PDF_READING_LINE_FLAG_ARTIFACT : 0u;
    return 1;
}

int ro_build_lines(RoBuild *build) {
    size_t index;
    if (build->cluster_count == 0u) return QW_STATUS_OK;
    for (index = 0u; index < build->cluster_count; ++index) {
        const RoCluster *record = &build->clusters[index];
        int artifact = (record->flags & RO_CLUSTER_ARTIFACT) != 0;
        int vertical = (record->flags & RO_CLUSTER_VERTICAL) != 0;
        size_t line_index;
        size_t chosen = (size_t)-1;
        for (line_index = 0u; line_index < build->line_count; ++line_index) {
            const RoLine *line = &build->lines[line_index];
            double dot;
            double tolerance;
            int line_artifact =
                (line->flags & QW_PDF_READING_LINE_FLAG_ARTIFACT) != 0;
            int line_vertical =
                (line->writing_mode == QW_PDF_LAYOUT_WRITING_VERTICAL) ||
                line->direction == QW_PDF_LAYOUT_DIRECTION_TTB ||
                line->direction == QW_PDF_LAYOUT_DIRECTION_BTT;
            if (line_artifact != artifact || line_vertical != vertical) {
                continue;
            }
            dot = line->dir_x * record->dir_x + line->dir_y * record->dir_y;
            if (dot <= 0.98) continue;
            tolerance = 0.4 * (record->size > line->max_up ? record->size
                                                           : line->max_up);
            if (tolerance < 1.0) tolerance = 1.0;
            if (fabs(record->perp - line->anchor) <= tolerance) {
                chosen = line_index;
                break;
            }
        }
        if (chosen == (size_t)-1) {
            if (!ro_add_raw_line(build, record, artifact)) {
                return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                    QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                    "cannot allocate a reading-order line");
            }
            chosen = build->line_count - 1u;
        } else if (record->size > build->lines[chosen].max_up) {
            build->lines[chosen].max_up = record->size;
        }
        if (!ro_line_push(&build->lines[chosen], (uint32_t)index)) {
            return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                "cannot allocate line clusters");
        }
    }
    return QW_STATUS_OK;
}

typedef struct RoClusterOrder {
    uint32_t id;
    double pos;
    double logical;
    int paint;
} RoClusterOrder;

static int ro_cluster_pos_compare(const void *left, const void *right) {
    const RoClusterOrder *a = (const RoClusterOrder *)left;
    const RoClusterOrder *b = (const RoClusterOrder *)right;
    if (a->pos != b->pos) return a->pos < b->pos ? -1 : 1;
    if (a->id != b->id) return a->id < b->id ? -1 : 1;
    return 0;
}

static int ro_cluster_logical_compare(const void *left, const void *right) {
    const RoClusterOrder *a = (const RoClusterOrder *)left;
    const RoClusterOrder *b = (const RoClusterOrder *)right;
    if (a->logical != b->logical) return a->logical < b->logical ? -1 : 1;
    if (a->paint != b->paint) return a->paint < b->paint ? -1 : 1;
    if (a->id != b->id) return a->id < b->id ? -1 : 1;
    return 0;
}

/* Builds the heuristic line text used by role classification: the page analysis
 * /ActualText is emitted once per span at the span's content-first cluster;
 * unmapped clusters contribute nothing. */
static int ro_line_heuristic_text(RoBuild *build, RoLine *line) {
    const QwPdfLayoutSnapshot *layout = build->layout;
    char *buffer = NULL;
    size_t used = 0u;
    size_t capacity = 1u;
    size_t index;
    for (index = 0u; index < line->count; ++index) {
        const QwPdfLayoutCluster *cluster =
            qw_pdf_layout_cluster(layout, line->clusters[index]);
        const RoCluster *record = &build->clusters[line->clusters[index]];
        const uint32_t *unicode;
        uint32_t scalar_index;
        if (cluster == NULL) continue;
        if (record->actual_text_span > 0u &&
            build->layout_matches_analysis && build->analysis != NULL) {
            uint32_t span_id = record->actual_text_span;
            const QwPdfActualTextSpan *span;
            const char *text;
            size_t bytes;
            if (build->span_owner == NULL ||
                span_id > build->actual_text_count) {
                continue;
            }
            if (build->span_owner[span_id - 1u] != record->id) continue;
            span = qw_pdf_page_analysis_actual_text(build->analysis,
                                                    span_id - 1u);
            if (span == NULL || span->text == NULL) continue;
            text = span->text;
            bytes = strlen(text);
            if (used + bytes + 1u > capacity) {
                size_t next = capacity;
                char *grown;
                while (next < used + bytes + 1u) next *= 2u;
                grown = (char *)realloc(buffer, next);
                if (grown == NULL) {
                    free(buffer);
                    return 0;
                }
                buffer = grown;
                capacity = next;
            }
            memcpy(buffer + used, text, bytes);
            used += bytes;
            continue;
        }
        unicode = qw_pdf_layout_unicode(layout, cluster->unicode_offset,
                                        cluster->unicode_count);
        for (scalar_index = 0u;
             unicode != NULL && scalar_index < cluster->unicode_count;
             ++scalar_index) {
            char encoded[4];
            uint32_t written;
            if (!ro_valid_scalar(unicode[scalar_index])) continue;
            written = ro_utf8_encode(unicode[scalar_index], encoded);
            if (used + written + 1u > capacity) {
                size_t next = capacity;
                char *grown;
                while (next < used + written + 1u) next *= 2u;
                grown = (char *)realloc(buffer, next);
                if (grown == NULL) {
                    free(buffer);
                    return 0;
                }
                buffer = grown;
                capacity = next;
            }
            memcpy(buffer + used, encoded, written);
            used += written;
        }
    }
    if (buffer == NULL) {
        buffer = (char *)malloc(1u);
        if (buffer == NULL) return 0;
    }
    buffer[used] = '\0';
    free(line->text);
    line->text = buffer;
    line->text_bytes = used;
    return 1;
}

static void ro_finalize_line(RoBuild *build, RoLine *line) {
    size_t index;
    int initialized = 0;
    int ink_initialized = 0;
    int any_rtl = 0;
    int any_ltr = 0;
    int any_vertical = 0;
    uint32_t paint_first = 0u;
    uint32_t paint_last = 0u;
    int have_paint = 0;
    ro_rect_reset(&line->bbox);
    ro_rect_reset(&line->ink);
    for (index = 0u; index < line->count; ++index) {
        const RoCluster *record = &build->clusters[line->clusters[index]];
        const QwPdfLayoutCluster *cluster =
            qw_pdf_layout_cluster(build->layout, line->clusters[index]);
        if (index == 0u) {
            line->origin_x = record->ref_x;
            line->origin_y = record->ref_y;
        }
        ro_rect_add_rect(&line->bbox, &record->bbox, &initialized);
        ro_rect_add_rect(&line->ink, &record->ink, &ink_initialized);
        if (cluster != NULL) {
            if (!have_paint) {
                paint_first = cluster->paint_index;
                paint_last = cluster->paint_index;
                have_paint = 1;
            } else {
                if (cluster->paint_index < paint_first) {
                    paint_first = cluster->paint_index;
                }
                if (cluster->paint_index > paint_last) {
                    paint_last = cluster->paint_index;
                }
            }
        }
        if (record->flags & RO_CLUSTER_RTL) any_rtl = 1;
        else any_ltr = 1;
        if (record->flags & RO_CLUSTER_VERTICAL) any_vertical = 1;
    }
    line->paint_first = paint_first;
    line->paint_last = paint_last;
    line->has_ink = ink_initialized;
    if (!ink_initialized) line->ink = line->bbox;
    if (any_vertical) {
        line->writing_mode = QW_PDF_LAYOUT_WRITING_VERTICAL;
    } else if (line->writing_mode == QW_PDF_LAYOUT_WRITING_UNKNOWN) {
        line->writing_mode = QW_PDF_LAYOUT_WRITING_HORIZONTAL;
    }
    if (any_rtl) line->flags |= QW_PDF_READING_LINE_FLAG_RTL;
    if (any_vertical) line->flags |= QW_PDF_READING_LINE_FLAG_VERTICAL;
    if (any_rtl && any_ltr) {
        line->flags |= QW_PDF_READING_LINE_FLAG_MIXED_DIRECTION;
    }
    line->orig_top = line->bbox.y1;
    line->orig_center_y = 0.5 * (line->bbox.y0 + line->bbox.y1);
    line->column = (uint32_t)QW_PDF_READING_ORDER_NO_INDEX;
    line->region = QW_PDF_READING_ORDER_NO_INDEX;
    line->role = QW_PDF_READING_BLOCK_UNKNOWN;
    if ((line->flags & QW_PDF_READING_LINE_FLAG_ARTIFACT) != 0u) {
        line->role = QW_PDF_READING_BLOCK_ARTIFACT;
    }
}

int ro_split_lines(RoBuild *build) {
    RoLine *raw = build->lines;
    size_t raw_count = build->line_count;
    RoLine *split;
    size_t split_count = 0u;
    size_t raw_index;
    size_t capacity = build->cluster_count > 0u ? build->cluster_count : 1u;
    if (raw_count == 0u) return QW_STATUS_OK;
    split = (RoLine *)calloc(capacity, sizeof(RoLine));
    if (split == NULL) {
        return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                            QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                            "cannot allocate split reading-order lines");
    }
    for (raw_index = 0u; raw_index < raw_count; ++raw_index) {
        RoLine *line = &raw[raw_index];
        RoClusterOrder *order;
        size_t index;
        double dir_x = line->dir_x;
        double dir_y = line->dir_y;
        double prev_max = 0.0;
        double threshold;
        int have_prev = 0;
        if (line->count == 0u) continue;
        order = (RoClusterOrder *)malloc(line->count * sizeof(*order));
        if (order == NULL) {
            size_t cleanup;
            for (cleanup = 0u; cleanup < split_count; ++cleanup) {
                free(split[cleanup].clusters);
            }
            free(split);
            return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                "cannot allocate line ordering keys");
        }
        for (index = 0u; index < line->count; ++index) {
            const RoCluster *record = &build->clusters[line->clusters[index]];
            const QwPdfLayoutCluster *cluster =
                qw_pdf_layout_cluster(build->layout, line->clusters[index]);
            order[index].id = line->clusters[index];
            order[index].pos = record->pos;
            order[index].logical =
                cluster != NULL ? (double)cluster->logical_index : 0.0;
            order[index].paint =
                cluster != NULL ? (int)cluster->paint_index : 0;
        }
        qsort(order, line->count, sizeof(*order), ro_cluster_pos_compare);
        threshold = 1.0 * line->max_up;
        if (threshold < 6.0) threshold = 6.0;
        for (index = 0u; index < line->count; ++index) {
            const QwPdfLayoutCluster *cluster =
                qw_pdf_layout_cluster(build->layout, order[index].id);
            double along_min = 0.0;
            double along_max = 0.0;
            int start_new = 0;
            if (cluster == NULL) continue;
            QwPdfLayoutQuad line_quad = ro_line_quad(build->layout, cluster);
            ro_quad_along(&line_quad, dir_x, dir_y,
                          &along_min, &along_max);
            if (!have_prev) {
                start_new = 1;
            } else if (along_min - prev_max > threshold) {
                start_new = 1;
            }
            if (start_new) {
                RoLine *target = &split[split_count++];
                memset(target, 0, sizeof(*target));
                target->dir_x = dir_x;
                target->dir_y = dir_y;
                target->anchor = build->clusters[order[index].id].perp;
                target->max_up = build->clusters[order[index].id].size;
                target->writing_mode = line->writing_mode;
                target->direction = line->direction;
                target->flags = line->flags &
                                QW_PDF_READING_LINE_FLAG_ARTIFACT;
            }
            if (!ro_line_push(&split[split_count - 1u], order[index].id)) {
                size_t cleanup;
                free(order);
                for (cleanup = 0u; cleanup < split_count; ++cleanup) {
                    free(split[cleanup].clusters);
                }
                free(split);
                return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                    QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                    "cannot allocate split line clusters");
            }
            if (build->clusters[order[index].id].size >
                split[split_count - 1u].max_up) {
                split[split_count - 1u].max_up =
                    build->clusters[order[index].id].size;
            }
            prev_max = along_max;
            have_prev = 1;
        }
        free(order);
    }
    for (raw_index = 0u; raw_index < raw_count; ++raw_index) {
        free(raw[raw_index].clusters);
        free(raw[raw_index].text);
    }
    free(raw);
    build->lines = split;
    build->line_count = split_count;
    build->line_capacity = capacity;
    for (raw_index = 0u; raw_index < split_count; ++raw_index) {
        RoLine *line = &split[raw_index];
        RoClusterOrder *keys;
        size_t index;
        keys = (RoClusterOrder *)malloc(line->count * sizeof(*keys));
        if (keys == NULL) {
            return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                "cannot allocate line cluster keys");
        }
        for (index = 0u; index < line->count; ++index) {
            const QwPdfLayoutCluster *cluster =
                qw_pdf_layout_cluster(build->layout, line->clusters[index]);
            keys[index].id = line->clusters[index];
            keys[index].pos = 0.0;
            keys[index].logical =
                cluster != NULL ? (double)cluster->logical_index : 0.0;
            keys[index].paint =
                cluster != NULL ? (int)cluster->paint_index : 0;
        }
        qsort(keys, line->count, sizeof(*keys), ro_cluster_logical_compare);
        for (index = 0u; index < line->count; ++index) {
            line->clusters[index] = keys[index].id;
        }
        free(keys);
        ro_finalize_line(build, line);
        if (!ro_line_heuristic_text(build, line)) {
            return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                "cannot build line text");
        }
    }
    return QW_STATUS_OK;
}

/* -------------------------------------------------------------- tables --- */

typedef struct RoRow {
    size_t *cells;             /* line indices, left to right */
    size_t cell_count;
    double y_center;
    int table_like;
} RoRow;

typedef struct RoRowList {
    RoRow *rows;
    size_t count;
    size_t capacity;
} RoRowList;

static void ro_row_list_free(RoRowList *list) {
    size_t index;
    for (index = 0u; index < list->count; ++index) {
        free(list->rows[index].cells);
    }
    free(list->rows);
    list->rows = NULL;
    list->count = 0u;
    list->capacity = 0u;
}

static RoRow *ro_row_new(RoRowList *list) {
    if (list->count == list->capacity) {
        size_t next = list->capacity == 0u ? 16u : list->capacity * 2u;
        RoRow *grown = (RoRow *)realloc(list->rows, next * sizeof(RoRow));
        if (grown == NULL) return NULL;
        memset(grown + list->capacity, 0,
               (next - list->capacity) * sizeof(RoRow));
        list->rows = grown;
        list->capacity = next;
    }
    return &list->rows[list->count++];
}

static int ro_row_add_cell(RoRow *row, size_t line) {
    size_t *grown = (size_t *)realloc(row->cells,
                                      (row->cell_count + 1u) * sizeof(size_t));
    if (grown == NULL) return 0;
    row->cells = grown;
    row->cells[row->cell_count++] = line;
    return 1;
}

typedef struct RoCellKey {
    size_t line;
    double x0;
} RoCellKey;

static int ro_cell_key_compare(const void *left, const void *right) {
    const RoCellKey *a = (const RoCellKey *)left;
    const RoCellKey *b = (const RoCellKey *)right;
    if (a->x0 != b->x0) return a->x0 < b->x0 ? -1 : 1;
    if (a->line != b->line) return a->line < b->line ? -1 : 1;
    return 0;
}

/* Builds row candidates (lines sharing a baseline) from horizontal body
 * lines. Returns 0 on allocation failure, 1 on success. */
static int ro_build_rows(RoBuild *build, RoRowList *list, double median_size,
                         double body_width) {
    size_t *indices;
    size_t count = 0u;
    size_t index;
    RoRow *current = NULL;
    double row_tolerance = 0.35 * median_size;
    if (row_tolerance < 2.0) row_tolerance = 2.0;
    if (row_tolerance > 4.0) row_tolerance = 4.0;
    indices = (size_t *)malloc((build->line_count + 1u) * sizeof(size_t));
    if (indices == NULL) return 0;
    for (index = 0u; index < build->line_count; ++index) {
        const RoLine *line = &build->lines[index];
        if ((line->flags & QW_PDF_READING_LINE_FLAG_VERTICAL) != 0u) continue;
        if (line->role == QW_PDF_READING_BLOCK_HEADER ||
            line->role == QW_PDF_READING_BLOCK_FOOTER ||
            line->role == QW_PDF_READING_BLOCK_FOOTNOTE ||
            line->role == QW_PDF_READING_BLOCK_ARTIFACT) {
            continue;
        }
        indices[count++] = index;
    }
    for (index = 1u; index < count; ++index) {
        size_t value = indices[index];
        double y = build->lines[value].orig_center_y;
        size_t at = index;
        while (at > 0u &&
               build->lines[indices[at - 1u]].orig_center_y < y) {
            indices[at] = indices[at - 1u];
            --at;
        }
        indices[at] = value;
    }
    for (index = 0u; index < count; ++index) {
        const RoLine *line = &build->lines[indices[index]];
        if (current == NULL ||
            fabs(line->orig_center_y - current->y_center) > row_tolerance) {
            current = ro_row_new(list);
            if (current == NULL) {
                free(indices);
                return 0;
            }
            current->y_center = line->orig_center_y;
        }
        if (!ro_row_add_cell(current, indices[index])) {
            free(indices);
            return 0;
        }
    }
    free(indices);
    for (index = 0u; index < list->count; ++index) {
        RoRow *row = &list->rows[index];
        RoCellKey *keys;
        size_t cell;
        double gap_min = 1.8 * median_size;
        double width_limit = 0.38 * body_width;
        int table_like = row->cell_count >= 2u;
        if (gap_min < 10.0) gap_min = 10.0;
        if (body_width < 20.0) table_like = 0;
        keys = (RoCellKey *)malloc(row->cell_count * sizeof(*keys));
        if (keys == NULL) return 0;
        for (cell = 0u; cell < row->cell_count; ++cell) {
            keys[cell].line = row->cells[cell];
            keys[cell].x0 = build->lines[row->cells[cell]].bbox.x0;
        }
        qsort(keys, row->cell_count, sizeof(*keys), ro_cell_key_compare);
        for (cell = 0u; cell < row->cell_count; ++cell) {
            row->cells[cell] = keys[cell].line;
        }
        free(keys);
        if (table_like) {
            for (cell = 0u; cell < row->cell_count; ++cell) {
                const RoLine *line = &build->lines[row->cells[cell]];
                double width = line->bbox.x1 - line->bbox.x0;
                if (width > width_limit) {
                    table_like = 0;
                    break;
                }
                if (cell > 0u) {
                    const RoLine *previous =
                        &build->lines[row->cells[cell - 1u]];
                    if (line->bbox.x0 - previous->bbox.x1 < gap_min) {
                        table_like = 0;
                        break;
                    }
                }
            }
        }
        row->table_like = table_like;
    }
    return 1;
}

static int ro_table_push_cell(RoTable *table, size_t line) {
    if (table->cell_count == table->cell_capacity) {
        size_t next = table->cell_capacity == 0u
                          ? 16u
                          : table->cell_capacity * 2u;
        size_t *grown = (size_t *)realloc(table->cells,
                                          next * sizeof(size_t));
        if (grown == NULL) return 0;
        table->cells = grown;
        table->cell_capacity = next;
    }
    table->cells[table->cell_count++] = line;
    return 1;
}

static int ro_table_push_row(RoTable *table, size_t first, size_t count) {
    if (table->row_total == table->row_capacity) {
        size_t next = table->row_capacity == 0u ? 8u
                                                : table->row_capacity * 2u;
        size_t *first_grown = (size_t *)realloc(table->row_first,
                                                next * sizeof(size_t));
        size_t *count_grown;
        if (first_grown == NULL) return 0;
        table->row_first = first_grown;
        count_grown = (size_t *)realloc(table->row_count,
                                        next * sizeof(size_t));
        if (count_grown == NULL) return 0;
        table->row_count = count_grown;
        table->row_capacity = next;
    }
    table->row_first[table->row_total] = first;
    table->row_count[table->row_total] = count;
    table->row_total++;
    return 1;
}

double ro_median_line_size(const RoBuild *build) {
    double *sizes;
    size_t total = 0u;
    size_t line;
    double median = 1.0;
    sizes = (double *)malloc((build->line_count + 1u) * sizeof(double));
    if (sizes == NULL) return 1.0;
    for (line = 0u; line < build->line_count; ++line) {
        const RoLine *item = &build->lines[line];
        if ((item->flags & QW_PDF_READING_LINE_FLAG_ARTIFACT) != 0u) continue;
        sizes[total++] = item->max_up;
    }
    if (total == 0u) {
        free(sizes);
        return 1.0;
    }
    for (line = 1u; line < total; ++line) {
        double value = sizes[line];
        size_t at = line;
        while (at > 0u && sizes[at - 1u] > value) {
            sizes[at] = sizes[at - 1u];
            --at;
        }
        sizes[at] = value;
    }
    median = sizes[total / 2u];
    free(sizes);
    return median > 1.0 ? median : 1.0;
}

int ro_detect_tables(RoBuild *build) {
    RoRowList rows;
    double median_size;
    double body_x0 = 0.0;
    double body_x1 = 0.0;
    double body_width;
    size_t index;
    size_t row_index;
    int have_bounds = 0;

    memset(&rows, 0, sizeof(rows));
    if (build->line_count < 3u) return QW_STATUS_OK;
    median_size = ro_median_line_size(build);
    for (index = 0u; index < build->line_count; ++index) {
        const RoLine *line = &build->lines[index];
        if ((line->flags & QW_PDF_READING_LINE_FLAG_VERTICAL) != 0u) continue;
        if ((line->flags & QW_PDF_READING_LINE_FLAG_ARTIFACT) != 0u) continue;
        if (line->role == QW_PDF_READING_BLOCK_HEADER ||
            line->role == QW_PDF_READING_BLOCK_FOOTER ||
            line->role == QW_PDF_READING_BLOCK_FOOTNOTE) {
            continue;
        }
        if (!have_bounds) {
            body_x0 = line->bbox.x0;
            body_x1 = line->bbox.x1;
            have_bounds = 1;
        } else {
            if (line->bbox.x0 < body_x0) body_x0 = line->bbox.x0;
            if (line->bbox.x1 > body_x1) body_x1 = line->bbox.x1;
        }
    }
    if (!have_bounds) return QW_STATUS_OK;
    body_width = body_x1 - body_x0;
    if (!ro_build_rows(build, &rows, median_size, body_width)) {
        ro_row_list_free(&rows);
        return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                            QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                            "cannot build table row candidates");
    }
    for (row_index = 0u; row_index < rows.count; ++row_index) {
        RoRow *first = &rows.rows[row_index];
        size_t end = row_index + 1u;
        RoTable table;
        size_t row;
        double row_tolerance;
        if (!first->table_like) continue;
        memset(&table, 0, sizeof(table));
        row_tolerance = 2.5 * median_size;
        if (row_tolerance < 12.0) row_tolerance = 12.0;
        while (end < rows.count) {
            const RoRow *candidate = &rows.rows[end];
            const RoRow *previous = &rows.rows[end - 1u];
            double alignment_tolerance = 0.6 * median_size;
            size_t cell;
            int aligned = 1;
            if (alignment_tolerance < 6.0) alignment_tolerance = 6.0;
            if (!candidate->table_like) break;
            if (candidate->cell_count != first->cell_count) break;
            if (previous->y_center - candidate->y_center > row_tolerance) {
                break;
            }
            for (cell = 0u; cell < candidate->cell_count; ++cell) {
                double x_a = build->lines[first->cells[cell]].bbox.x0;
                double x_b = build->lines[candidate->cells[cell]].bbox.x0;
                if (fabs(x_a - x_b) > alignment_tolerance) {
                    aligned = 0;
                    break;
                }
            }
            if (!aligned) break;
            ++end;
        }
        if (end - row_index < 2u) continue;
        for (row = row_index; row < end; ++row) {
            RoRow *current = &rows.rows[row];
            size_t cell;
            if (!ro_table_push_row(&table, table.cell_count,
                                   current->cell_count)) {
                free(table.cells);
                free(table.row_first);
                free(table.row_count);
                ro_row_list_free(&rows);
                return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                    QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                    "cannot allocate table rows");
            }
            for (cell = 0u; cell < current->cell_count; ++cell) {
                if (!ro_table_push_cell(&table, current->cells[cell])) {
                    free(table.cells);
                    free(table.row_first);
                    free(table.row_count);
                    ro_row_list_free(&rows);
                    return ro_set_error(
                        build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                        QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                        "cannot allocate table cells");
                }
            }
        }
        if (build->table_count == build->table_capacity) {
            size_t next = build->table_capacity == 0u
                              ? 8u
                              : build->table_capacity * 2u;
            RoTable *grown = (RoTable *)realloc(
                build->tables, next * sizeof(RoTable));
            if (grown == NULL) {
                free(table.cells);
                free(table.row_first);
                free(table.row_count);
                ro_row_list_free(&rows);
                return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                    QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                    "cannot allocate table records");
            }
            build->tables = grown;
            build->table_capacity = next;
        }
        {
            uint32_t table_id = (uint32_t)build->table_count + 1u;
            int bbox_init = 0;
            uint32_t first_paint = 0u;
            int have_paint = 0;
            size_t r;
            size_t c;
            for (r = 0u; r < table.row_total; ++r) {
                for (c = 0u; c < table.row_count[r]; ++c) {
                    size_t line_index =
                        table.cells[table.row_first[r] + c];
                    RoLine *line = &build->lines[line_index];
                    line->table = table_id;
                    line->row = (uint32_t)r;
                    line->cell = (uint32_t)c;
                    line->role = QW_PDF_READING_BLOCK_TABLE;
                    ro_rect_add_rect(&table.bbox, &line->bbox, &bbox_init);
                    if (!have_paint || line->paint_first < first_paint) {
                        first_paint = line->paint_first;
                        have_paint = 1;
                    }
                }
            }
            table.first_paint = first_paint;
            build->tables[build->table_count++] = table;
            build->page_flags |= QW_PDF_READING_ORDER_FLAG_TABLE_DETECTED;
        }
        row_index = end - 1u;
    }
    ro_row_list_free(&rows);
    return QW_STATUS_OK;
}
