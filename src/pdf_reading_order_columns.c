/*
 * Reading order: geometric column detection and line ordering.
 *
 * Horizontal text may be split into columns by a vertical gutter that only
 * full-width (spanning) lines cross. Columns are read left to right (right to
 * left when RTL text dominates); spanning elements divide the page into
 * horizontal bands that are read top to bottom. Vertical writing is read in
 * columns right to left. When the column information is ambiguous the caller
 * falls back to the preserved content-stream order and keeps the uncertainty
 * flags.
 */

#include "pdf_reading_order_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct RoGutter {
    double x0;
    double x1;
} RoGutter;

typedef struct RoLineKey {
    size_t line;
    double top;
    double x0;
    uint32_t paint;
} RoLineKey;

typedef struct RoItem {
    int kind;            /* 0 = line, 1 = table, 2 = span group */
    size_t index;
    double top;
    double bottom;
    double center_y;
    double x0;
    double x1;
    double size;
    uint32_t paint;
    int vertical;
    int column;
    int slot;
    int column_order;
} RoItem;

static int ro_key_top_compare(const void *left, const void *right) {
    const RoLineKey *a = (const RoLineKey *)left;
    const RoLineKey *b = (const RoLineKey *)right;
    if (a->top != b->top) return a->top > b->top ? -1 : 1;
    if (a->x0 != b->x0) return a->x0 < b->x0 ? -1 : 1;
    if (a->paint != b->paint) return a->paint < b->paint ? -1 : 1;
    if (a->line != b->line) return a->line < b->line ? -1 : 1;
    return 0;
}

static int ro_key_paint_compare(const void *left, const void *right) {
    const RoLineKey *a = (const RoLineKey *)left;
    const RoLineKey *b = (const RoLineKey *)right;
    if (a->paint != b->paint) return a->paint < b->paint ? -1 : 1;
    if (a->line != b->line) return a->line < b->line ? -1 : 1;
    return 0;
}

static int ro_item_slot_compare(const void *left, const void *right) {
    const RoItem *a = (const RoItem *)left;
    const RoItem *b = (const RoItem *)right;
    if (a->slot != b->slot) return a->slot < b->slot ? -1 : 1;
    if (a->column_order != b->column_order) {
        return a->column_order < b->column_order ? -1 : 1;
    }
    if (a->top != b->top) return a->top > b->top ? -1 : 1;
    if (a->x0 != b->x0) return a->x0 < b->x0 ? -1 : 1;
    if (a->paint != b->paint) return a->paint < b->paint ? -1 : 1;
    return 0;
}

static int ro_item_generic_compare(const void *left, const void *right) {
    const RoItem *a = (const RoItem *)left;
    const RoItem *b = (const RoItem *)right;
    double min_size = a->size < b->size ? a->size : b->size;
    double tolerance = 0.75 * min_size;
    if (tolerance < 1.0) tolerance = 1.0;
    if (fabs(a->top - b->top) > tolerance) {
        return a->top > b->top ? -1 : 1;
    }
    if (a->vertical != b->vertical) return a->vertical ? 1 : -1;
    if (a->vertical) {
        if (a->x0 != b->x0) return a->x0 > b->x0 ? -1 : 1;
    } else {
        if (a->x0 != b->x0) return a->x0 < b->x0 ? -1 : 1;
    }
    if (a->paint != b->paint) return a->paint < b->paint ? -1 : 1;
    if (a->kind != b->kind) return a->kind < b->kind ? -1 : 1;
    if (a->index != b->index) return a->index < b->index ? -1 : 1;
    return 0;
}

static int ro_span_item_compare(const void *left, const void *right) {
    const RoItem *a = (const RoItem *)left;
    const RoItem *b = (const RoItem *)right;
    if (a->top != b->top) return a->top > b->top ? -1 : 1;
    if (a->x0 != b->x0) return a->x0 < b->x0 ? -1 : 1;
    if (a->paint != b->paint) return a->paint < b->paint ? -1 : 1;
    return 0;
}

/* ---------------------------------------------------------- eligibility --- */

static int ro_line_column_eligible(const RoLine *line) {
    if ((line->flags & QW_PDF_READING_LINE_FLAG_VERTICAL) != 0u) return 0;
    if ((line->flags & QW_PDF_READING_LINE_FLAG_ARTIFACT) != 0u) return 0;
    if (line->role == QW_PDF_READING_BLOCK_HEADER ||
        line->role == QW_PDF_READING_BLOCK_FOOTER ||
        line->role == QW_PDF_READING_BLOCK_FOOTNOTE ||
        line->role == QW_PDF_READING_BLOCK_TABLE) {
        return 0;
    }
    return 1;
}

static int ro_line_crosses_gutters(const RoBuild *build, const RoLine *line) {
    size_t gutter;
    for (gutter = 0u; gutter < build->gutter_count; ++gutter) {
        if (line->bbox.x0 < build->gutter_x0[gutter] - 0.5 &&
            line->bbox.x1 > build->gutter_x1[gutter] + 0.5) {
            return 1;
        }
    }
    return 0;
}

/* A line that sits wholly inside a gutter (for example a centred author line
 * narrower than the columns) is centred page matter, not a column fragment:
 * treat it like a spanning element so it stays in top-to-bottom order above
 * the columns. */
static int ro_line_centered_in_gutter(const RoBuild *build,
                                      const RoLine *line) {
    double center = 0.5 * (line->bbox.x0 + line->bbox.x1);
    size_t gutter;
    for (gutter = 0u; gutter < build->gutter_count; ++gutter) {
        if (center > build->gutter_x0[gutter] &&
            center < build->gutter_x1[gutter]) {
            return 1;
        }
    }
    return 0;
}

static int ro_rect_crosses_gutters(const RoBuild *build,
                                   const QwPdfLayoutRect *rect) {
    size_t gutter;
    for (gutter = 0u; gutter < build->gutter_count; ++gutter) {
        if (rect->x0 < build->gutter_x0[gutter] - 0.5 &&
            rect->x1 > build->gutter_x1[gutter] + 0.5) {
            return 1;
        }
    }
    return 0;
}

/* A narrow line is a column-sized line that sits clearly off the page
 * centre, or is short enough to belong to a 3+ column grid. Centred narrow
 * lines (titles, author lines, centred captions) are spanning candidates
 * rather than column information. */
static int ro_line_is_narrow(const RoBuild *build, const RoLine *line,
                             double narrow_threshold, double body_center) {
    double width = line->bbox.x1 - line->bbox.x0;
    double center = 0.5 * (line->bbox.x0 + line->bbox.x1);
    double body_width = build->body_x1 - build->body_x0;
    if (width > narrow_threshold) return 0;
    return fabs(center - body_center) > 0.12 * body_width;
}

/* ------------------------------------------------------- gutter scanning --- */

/* Scans [x_lo, x_hi] for a vertical strip that no narrow line covers and
 * that has at least two narrow lines on either side with overlapping vertical
 * extents. Returns 1 and the widest such strip on success. */
static int ro_gutter_scan(const RoBuild *build, double x_lo, double x_hi,
                          RoGutter *out) {
    const double step_divisor = 600.0;
    double width = x_hi - x_lo;
    double narrow_threshold;
    double step;
    double region_y_min = 0.0;
    double region_y_max = 0.0;
    int have_region = 0;
    double best_start = 0.0;
    double best_end = 0.0;
    double run_start = 0.0;
    double run_end = 0.0;
    int in_run = 0;
    double best_width = 0.0;
    int steps;
    int s;
    size_t index;
    double body_center = 0.5 * (build->body_x0 + build->body_x1);
    double body_width = build->body_x1 - build->body_x0;
    double substantial_width = 0.20 * body_width;

    if (!(width > 20.0)) return 0;
    narrow_threshold = 0.58 * body_width;
    for (index = 0u; index < build->line_count; ++index) {
        const RoLine *line = &build->lines[index];
        double center = 0.5 * (line->bbox.x0 + line->bbox.x1);
        if (!ro_line_column_eligible(line)) continue;
        if (center < x_lo || center > x_hi) continue;
        if (!have_region) {
            region_y_min = line->bbox.y0;
            region_y_max = line->bbox.y1;
            have_region = 1;
        } else {
            if (line->bbox.y0 < region_y_min) region_y_min = line->bbox.y0;
            if (line->bbox.y1 > region_y_max) region_y_max = line->bbox.y1;
        }
    }
    if (!have_region) return 0;
    steps = (int)step_divisor;
    step = width / step_divisor;
    for (s = 0; s <= steps; ++s) {
        double x = x_lo + (double)s * step;
        size_t left_n = 0u;
        size_t right_n = 0u;
        size_t cover_n = 0u;
        size_t left_substantial = 0u;
        size_t right_substantial = 0u;
        double left_y0 = 0.0;
        double left_y1 = 0.0;
        double right_y0 = 0.0;
        double right_y1 = 0.0;
        double overlap;
        int valid;
        for (index = 0u; index < build->line_count; ++index) {
            const RoLine *line = &build->lines[index];
            double center = 0.5 * (line->bbox.x0 + line->bbox.x1);
            if (!ro_line_column_eligible(line)) continue;
            if (center < x_lo || center > x_hi) continue;
            if (!ro_line_is_narrow(build, line, narrow_threshold,
                                   body_center)) {
                continue;
            }
            {
                double line_width = line->bbox.x1 - line->bbox.x0;
                if (line_width >= substantial_width) {
                    if (line->bbox.x1 <= x + 1e-6) left_substantial++;
                    else if (line->bbox.x0 >= x - 1e-6) {
                        right_substantial++;
                    }
                }
            }
            if (line->bbox.x1 <= x + 1e-6) {
                if (left_n == 0u) {
                    left_y0 = line->bbox.y0;
                    left_y1 = line->bbox.y1;
                } else {
                    if (line->bbox.y0 < left_y0) left_y0 = line->bbox.y0;
                    if (line->bbox.y1 > left_y1) left_y1 = line->bbox.y1;
                }
                left_n++;
            } else if (line->bbox.x0 >= x - 1e-6) {
                if (right_n == 0u) {
                    right_y0 = line->bbox.y0;
                    right_y1 = line->bbox.y1;
                } else {
                    if (line->bbox.y0 < right_y0) right_y0 = line->bbox.y0;
                    if (line->bbox.y1 > right_y1) right_y1 = line->bbox.y1;
                }
                right_n++;
            } else {
                cover_n++;
            }
        }
        valid = cover_n == 0u && left_n >= 3u && right_n >= 3u &&
                left_substantial >= 2u && right_substantial >= 2u;
        if (valid) {
            overlap = (left_y1 < right_y1 ? left_y1 : right_y1) -
                      (left_y0 > right_y0 ? left_y0 : right_y0);
            if (overlap <= 0.25 * (region_y_max - region_y_min)) valid = 0;
        }
        if (valid) {
            if (!in_run) {
                run_start = x;
                in_run = 1;
            }
            run_end = x;
        } else if (in_run) {
            double candidate = run_end - run_start;
            if (candidate > best_width) {
                best_width = candidate;
                best_start = run_start;
                best_end = run_end;
            }
            in_run = 0;
        }
    }
    if (in_run) {
        double candidate = run_end - run_start;
        if (candidate > best_width) {
            best_width = candidate;
            best_start = run_start;
            best_end = run_end;
        }
    }
    if (best_width >= 8.0 && best_width >= 0.015 * width &&
        best_width <= 0.22 * body_width) {
        out->x0 = best_start;
        out->x1 = best_end;
        return 1;
    }
    return 0;
}

static int ro_record_gutter(RoBuild *build, double x0, double x1) {
    if (build->gutter_count == build->gutter_capacity) {
        size_t next = build->gutter_capacity == 0u
                          ? 8u
                          : build->gutter_capacity * 2u;
        double *grown0 = (double *)realloc(build->gutter_x0,
                                           next * sizeof(double));
        double *grown1;
        if (grown0 == NULL) return 0;
        build->gutter_x0 = grown0;
        grown1 = (double *)realloc(build->gutter_x1, next * sizeof(double));
        if (grown1 == NULL) return 0;
        build->gutter_x1 = grown1;
        build->gutter_capacity = next;
    }
    build->gutter_x0[build->gutter_count] = x0;
    build->gutter_x1[build->gutter_count] = x1;
    build->gutter_count++;
    return 1;
}

static int ro_split_region(RoBuild *build, double x_lo, double x_hi,
                           int depth, int *ambiguous) {
    RoGutter gutter;
    if (!ro_gutter_scan(build, x_lo, x_hi, &gutter)) return 0;
    if (depth >= 3) {
        *ambiguous = 1;
        return 0;
    }
    if (!ro_record_gutter(build, gutter.x0, gutter.x1)) return 0;
    (void)ro_split_region(build, x_lo, gutter.x0, depth + 1, ambiguous);
    (void)ro_split_region(build, gutter.x1, x_hi, depth + 1, ambiguous);
    return 1;
}

/* Detects a column-like split that is invalidated by narrow lines crossing
 * the would-be gutter; the caller then keeps the original paint order. */
static int ro_columns_ambiguous_probe(const RoBuild *build, double x_lo,
                                      double x_hi) {
    double width = x_hi - x_lo;
    double narrow_threshold;
    int steps;
    int s;
    size_t index;
    double body_center = 0.5 * (build->body_x0 + build->body_x1);
    if (!(width > 20.0)) return 0;
    narrow_threshold = 0.58 * (build->body_x1 - build->body_x0);
    steps = 400;
    for (s = 1; s < steps; ++s) {
        double x = x_lo + (double)s * (width / (double)steps);
        size_t left_n = 0u;
        size_t right_n = 0u;
        size_t cover_n = 0u;
        for (index = 0u; index < build->line_count; ++index) {
            const RoLine *line = &build->lines[index];
            double center = 0.5 * (line->bbox.x0 + line->bbox.x1);
            if (!ro_line_column_eligible(line)) continue;
            if (center < x_lo || center > x_hi) continue;
            if (!ro_line_is_narrow(build, line, narrow_threshold,
                                   body_center)) {
                continue;
            }
            if (line->bbox.x1 <= x + 1e-6) left_n++;
            else if (line->bbox.x0 >= x - 1e-6) right_n++;
            else cover_n++;
        }
        if (left_n >= 3u && right_n >= 3u && cover_n > 0u) return 1;
    }
    return 0;
}

static int ro_line_x_center_compare(const void *left, const void *right) {
    const RoLineKey *a = (const RoLineKey *)left;
    const RoLineKey *b = (const RoLineKey *)right;
    if (a->x0 != b->x0) return a->x0 < b->x0 ? -1 : 1;
    if (a->line != b->line) return a->line < b->line ? -1 : 1;
    return 0;
}

int ro_detect_columns(RoBuild *build) {
    size_t eligible = 0u;
    size_t index;
    double body_x0 = 0.0;
    double body_x1 = 0.0;
    double body_y0 = 0.0;
    double body_y1 = 0.0;
    int rtl = 0;
    int ltr = 0;
    int ambiguous = 0;

    for (index = 0u; index < build->line_count; ++index) {
        const RoLine *line = &build->lines[index];
        if ((line->flags & QW_PDF_READING_LINE_FLAG_VERTICAL) != 0u) {
            build->has_vertical = 1;
        } else {
            build->has_horizontal = 1;
        }
    }
    for (index = 0u; index < build->line_count; ++index) {
        const RoLine *line = &build->lines[index];
        if (!ro_line_column_eligible(line)) continue;
        if (eligible == 0u) {
            body_x0 = line->bbox.x0;
            body_x1 = line->bbox.x1;
            body_y0 = line->bbox.y0;
            body_y1 = line->bbox.y1;
        } else {
            if (line->bbox.x0 < body_x0) body_x0 = line->bbox.x0;
            if (line->bbox.x1 > body_x1) body_x1 = line->bbox.x1;
            if (line->bbox.y0 < body_y0) body_y0 = line->bbox.y0;
            if (line->bbox.y1 > body_y1) body_y1 = line->bbox.y1;
        }
        eligible++;
        if (line->flags & QW_PDF_READING_LINE_FLAG_RTL) rtl++;
        else ltr++;
    }
    build->body_x0 = body_x0;
    build->body_x1 = body_x1;
    build->body_y0 = body_y0;
    build->body_y1 = body_y1;
    build->has_rtl = rtl > 0;
    build->has_ltr = ltr > 0;
    build->rtl_columns = rtl > ltr;
    if (eligible == 0u) {
        build->column_count = 0u;
        return QW_STATUS_OK;
    }
    if (eligible < 4u) {
        build->column_count = 1u;
        build->col_x0 = (double *)malloc(sizeof(double));
        build->col_x1 = (double *)malloc(sizeof(double));
        if (build->col_x0 == NULL || build->col_x1 == NULL) {
            return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                "cannot allocate column bounds");
        }
        build->col_x0[0] = body_x0;
        build->col_x1[0] = body_x1;
        build->col_capacity = 1u;
        for (index = 0u; index < build->line_count; ++index) {
            RoLine *line = &build->lines[index];
            if (ro_line_column_eligible(line)) {
                line->column = 0u;
                line->spanning = 0;
            }
        }
        return QW_STATUS_OK;
    }
    (void)ro_split_region(build, body_x0, body_x1, 0, &ambiguous);
    if (build->gutter_count > 0u) {
        size_t columns = build->gutter_count + 1u;
        double *x0;
        double *x1;
        int c;
        x0 = (double *)calloc(columns, sizeof(double));
        x1 = (double *)calloc(columns, sizeof(double));
        if (x0 == NULL || x1 == NULL) {
            free(x0);
            free(x1);
            return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                "cannot allocate column bounds");
        }
        for (c = 0; c < (int)columns; ++c) {
            x0[c] = 1e300;
            x1[c] = -1e300;
        }
        build->column_count = (uint32_t)columns;
        build->col_x0 = x0;
        build->col_x1 = x1;
        build->col_capacity = columns;
        if (build->rtl_columns) {
            build->page_flags |= QW_PDF_READING_ORDER_FLAG_RTL_COLUMNS;
        }
        build->page_flags |= QW_PDF_READING_ORDER_FLAG_COLUMNS_DETECTED;
        for (index = 0u; index < build->line_count; ++index) {
            RoLine *line = &build->lines[index];
            double width;
            int column;
            if (!ro_line_column_eligible(line)) continue;
            width = build->body_x1 - build->body_x0;
            if (ro_line_crosses_gutters(build, line) ||
                ro_line_centered_in_gutter(build, line) ||
                (width > 0.0 && line->bbox.x1 - line->bbox.x0 > 0.85 * width)) {
                line->spanning = 1;
                line->column = (uint32_t)QW_PDF_READING_ORDER_NO_INDEX;
                build->page_flags |=
                    QW_PDF_READING_ORDER_FLAG_SPANNING_ELEMENTS;
                continue;
            }
            line->spanning = 0;
            {
                double center = 0.5 * (line->bbox.x0 + line->bbox.x1);
                double best_distance = 1e300;
                column = 0;
                for (c = 0; c < (int)columns; ++c) {
                    double lo = c == 0 ? build->body_x0
                                       : build->gutter_x1[(size_t)c - 1u];
                    double hi = c + 1 == (int)columns
                                    ? build->body_x1
                                    : build->gutter_x0[(size_t)c];
                    double distance = 0.0;
                    if (center < lo) distance = lo - center;
                    else if (center > hi) distance = center - hi;
                    if (distance < best_distance) {
                        best_distance = distance;
                        column = c;
                    }
                }
            }
            line->column = (uint32_t)column;
            if (line->bbox.x0 < build->col_x0[column]) {
                build->col_x0[column] = line->bbox.x0;
            }
            if (line->bbox.x1 > build->col_x1[column]) {
                build->col_x1[column] = line->bbox.x1;
            }
        }
        for (c = 0; c < (int)columns; ++c) {
            if (!(build->col_x1[c] > build->col_x0[c])) {
                double lo = c == 0 ? build->body_x0
                                   : build->gutter_x1[(size_t)c - 1u];
                double hi = c + 1 == (int)columns
                                ? build->body_x1
                                : build->gutter_x0[(size_t)c];
                build->col_x0[c] = lo;
                build->col_x1[c] = hi;
            }
        }
        return QW_STATUS_OK;
    }
    if (ambiguous || ro_columns_ambiguous_probe(build, body_x0, body_x1)) {
        build->ambiguous_columns = 1;
        build->page_flags |= QW_PDF_READING_ORDER_FLAG_AMBIGUOUS_COLUMNS;
    }
    build->column_count = 1u;
    build->col_x0 = (double *)malloc(sizeof(double));
    build->col_x1 = (double *)malloc(sizeof(double));
    if (build->col_x0 == NULL || build->col_x1 == NULL) {
        return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                            QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                            "cannot allocate column bounds");
    }
    build->col_x0[0] = body_x0;
    build->col_x1[0] = body_x1;
    build->col_capacity = 1u;
    for (index = 0u; index < build->line_count; ++index) {
        RoLine *line = &build->lines[index];
        if (ro_line_column_eligible(line)) {
            line->column = 0u;
            line->spanning = 0;
        }
    }
    return QW_STATUS_OK;
}

/* ------------------------------------------------------------- ordering --- */

static int ro_span_new(RoBuild *build) {
    if (build->span_group_count == build->span_group_capacity) {
        size_t next = build->span_group_capacity == 0u
                          ? 16u
                          : build->span_group_capacity * 2u;
        RoSpanGroup *grown = (RoSpanGroup *)realloc(
            build->span_groups, next * sizeof(RoSpanGroup));
        if (grown == NULL) return -1;
        memset(grown + build->span_group_capacity, 0,
               (next - build->span_group_capacity) * sizeof(RoSpanGroup));
        build->span_groups = grown;
        build->span_group_capacity = next;
    }
    {
        RoSpanGroup *group = &build->span_groups[build->span_group_count];
        memset(group, 0, sizeof(*group));
        return (int)build->span_group_count++;
    }
}

static int ro_span_push(RoBuild *build, int group_index, size_t line,
                        int is_image) {
    RoSpanGroup *group = &build->span_groups[group_index];
    if (group->count == group->capacity) {
        size_t next = group->capacity == 0u ? 8u : group->capacity * 2u;
        size_t *grown = (size_t *)realloc(group->lines,
                                          next * sizeof(size_t));
        if (grown == NULL) return 0;
        group->lines = grown;
        group->capacity = next;
    }
    group->lines[group->count++] = line;
    group->is_image = is_image;
    return 1;
}

static void ro_span_add_bbox(RoBuild *build, int group_index,
                             const QwPdfLayoutRect *bbox) {
    RoSpanGroup *group = &build->span_groups[group_index];
    if (!group->has_bbox) {
        group->bbox = *bbox;
        group->has_bbox = 1;
        return;
    }
    if (bbox->x0 < group->bbox.x0) group->bbox.x0 = bbox->x0;
    if (bbox->x1 > group->bbox.x1) group->bbox.x1 = bbox->x1;
    if (bbox->y0 < group->bbox.y0) group->bbox.y0 = bbox->y0;
    if (bbox->y1 > group->bbox.y1) group->bbox.y1 = bbox->y1;
}

/* Adds one line index to the order array. */
static void ro_emit_line(const RoBuild *build, size_t *order, size_t *used,
                         size_t line) {
    (void)build;
    order[(*used)++] = line;
}

static void ro_emit_table(const RoBuild *build, const RoTable *table,
                          size_t *order, size_t *used) {
    size_t r;
    (void)build;
    for (r = 0u; r < table->row_total; ++r) {
        size_t c;
        for (c = 0u; c < table->row_count[r]; ++c) {
            order[(*used)++] = table->cells[table->row_first[r] + c];
        }
    }
}

static void ro_emit_item(const RoBuild *build, const RoItem *item,
                         size_t *order, size_t *used) {
    if (item->kind == 0) {
        ro_emit_line(build, order, used, item->index);
    } else if (item->kind == 1) {
        ro_emit_table(build, &build->tables[item->index], order, used);
    } else {
        const RoSpanGroup *group = &build->span_groups[item->index];
        size_t index;
        for (index = 0u; index < group->count; ++index) {
            ro_emit_line(build, order, used, group->lines[index]);
        }
    }
}

static int ro_line_key_list(const RoBuild *build, RoLineKey **out,
                            size_t *out_count, int (*role_filter)(int)) {
    RoLineKey *keys = (RoLineKey *)malloc((build->line_count + 1u) *
                                          sizeof(RoLineKey));
    size_t count = 0u;
    size_t index;
    if (keys == NULL) return 0;
    for (index = 0u; index < build->line_count; ++index) {
        const RoLine *line = &build->lines[index];
        if (role_filter != NULL && !role_filter((int)line->role)) continue;
        keys[count].line = index;
        keys[count].top = line->bbox.y1;
        keys[count].x0 = line->bbox.x0;
        keys[count].paint = line->paint_first;
        count++;
    }
    *out = keys;
    *out_count = count;
    return 1;
}

static int ro_is_body_role(int role) {
    return role != QW_PDF_READING_BLOCK_HEADER &&
           role != QW_PDF_READING_BLOCK_FOOTER &&
           role != QW_PDF_READING_BLOCK_FOOTNOTE &&
           role != QW_PDF_READING_BLOCK_ARTIFACT;
}

static int ro_is_header_role(int role) {
    return role == QW_PDF_READING_BLOCK_HEADER;
}

static int ro_is_footer_role(int role) {
    return role == QW_PDF_READING_BLOCK_FOOTER;
}

static int ro_is_footnote_role(int role) {
    return role == QW_PDF_READING_BLOCK_FOOTNOTE;
}

static int ro_is_artifact_role(int role) {
    return role == QW_PDF_READING_BLOCK_ARTIFACT;
}

static int ro_table_crosses_gutters(const RoBuild *build,
                                    const RoTable *table) {
    return ro_rect_crosses_gutters(build, &table->bbox);
}

static int ro_order_columns_layout(RoBuild *build, size_t *order,
                                   size_t *used) {
    RoItem *spans = NULL;
    size_t span_count = 0u;
    size_t span_capacity = 0u;
    RoItem *items = NULL;
    size_t item_count = 0u;
    size_t item_capacity = 0u;
    size_t index;
    size_t c;
    double median_size = ro_median_line_size(build);
    double body_width = build->body_x1 - build->body_x0;

    /* 1. Spanning horizontal line groups and vertical items. */
    {
        RoLineKey *keys = NULL;
        size_t key_count = 0u;
        size_t key_index;
        int group = -1;
        const RoLine *group_last = NULL;
        if (!ro_line_key_list(build, &keys, &key_count, NULL)) {
            return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                "cannot allocate spanning line keys");
        }
        for (key_index = 0u; key_index < key_count; ++key_index) {
            const RoLine *line = &build->lines[keys[key_index].line];
            int eligible = ro_line_column_eligible(line) &&
                           line->role != QW_PDF_READING_BLOCK_TABLE;
            if (!eligible || !line->spanning) continue;
            if (group < 0 || group_last == NULL ||
                line->role != group_last->role ||
                fabs(line->max_up - group_last->max_up) >
                    0.12 * median_size ||
                group_last->bbox.y0 - line->bbox.y1 >
                    1.6 * median_size) {
                group = ro_span_new(build);
                if (group < 0) {
                    free(keys);
                    return ro_set_error(
                        build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                        QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                        "cannot allocate spanning groups");
                }
                if (span_count == span_capacity) {
                    size_t next = span_capacity == 0u ? 16u
                                                      : span_capacity * 2u;
                    RoItem *grown = (RoItem *)realloc(
                        spans, next * sizeof(RoItem));
                    if (grown == NULL) {
                        free(keys);
                        return ro_set_error(
                            build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                            QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                            "cannot allocate spanning items");
                    }
                    spans = grown;
                    span_capacity = next;
                }
                memset(&spans[span_count], 0, sizeof(RoItem));
                spans[span_count].kind = 2;
                spans[span_count].index = (size_t)group;
                spans[span_count].x0 = line->bbox.x0;
                spans[span_count].x1 = line->bbox.x1;
                spans[span_count].top = line->bbox.y1;
                spans[span_count].bottom = line->bbox.y0;
                spans[span_count].paint = line->paint_first;
                spans[span_count].size = median_size;
                spans[span_count].vertical = 0;
                span_count++;
            }
            if (!ro_span_push(build, group, keys[key_index].line, 0)) {
                free(keys);
                return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                    QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                    "cannot allocate spanning lines");
            }
            ro_span_add_bbox(build, group, &line->bbox);
            {
                RoItem *item = &spans[span_count - 1u];
                if (line->bbox.y1 > item->top) item->top = line->bbox.y1;
                if (line->bbox.y0 < item->bottom) {
                    item->bottom = line->bbox.y0;
                }
                if (line->bbox.x0 < item->x0) item->x0 = line->bbox.x0;
                if (line->bbox.x1 > item->x1) item->x1 = line->bbox.x1;
                if (line->paint_first < item->paint) {
                    item->paint = line->paint_first;
                }
                item->center_y = 0.5 * (item->top + item->bottom);
            }
            group_last = line;
        }
        free(keys);
    }
    /* Vertical lines: each is its own column item. */
    for (index = 0u; index < build->line_count; ++index) {
        const RoLine *line = &build->lines[index];
        int group;
        if (!ro_line_column_eligible(line)) continue;
        if (line->role == QW_PDF_READING_BLOCK_TABLE) continue;
        if ((line->flags & QW_PDF_READING_LINE_FLAG_VERTICAL) == 0u) continue;
        group = ro_span_new(build);
        if (group < 0 ||
            !ro_span_push(build, group, index, 0)) {
            return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                "cannot allocate vertical column items");
        }
        ro_span_add_bbox(build, group, &line->bbox);
        if (span_count == span_capacity) {
            size_t next = span_capacity == 0u ? 16u : span_capacity * 2u;
            RoItem *grown = (RoItem *)realloc(spans, next * sizeof(RoItem));
            if (grown == NULL) {
                return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                    QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                    "cannot allocate vertical items");
            }
            spans = grown;
            span_capacity = next;
        }
        memset(&spans[span_count], 0, sizeof(RoItem));
        spans[span_count].kind = 2;
        spans[span_count].index = (size_t)group;
        spans[span_count].top = line->bbox.y1;
        spans[span_count].bottom = line->bbox.y0;
        spans[span_count].center_y = 0.5 * (line->bbox.y0 + line->bbox.y1);
        spans[span_count].x0 = line->bbox.x0;
        spans[span_count].x1 = line->bbox.x1;
        spans[span_count].paint = line->paint_first;
        spans[span_count].size = line->max_up;
        spans[span_count].vertical = 1;
        span_count++;
    }
    /* Tables: spanning when they cross a gutter or are nearly full width. */
    for (index = 0u; index < build->table_count; ++index) {
        const RoTable *table = &build->tables[index];
        double width = table->bbox.x1 - table->bbox.x0;
        if (ro_table_crosses_gutters(build, table) ||
            (body_width > 0.0 && width > 0.85 * body_width)) {
            if (span_count == span_capacity) {
                size_t next = span_capacity == 0u ? 16u
                                                  : span_capacity * 2u;
                RoItem *grown = (RoItem *)realloc(spans,
                                                  next * sizeof(RoItem));
                if (grown == NULL) {
                    free(spans);
                    free(items);
                    return ro_set_error(
                        build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                        QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                        "cannot allocate table items");
                }
                spans = grown;
                span_capacity = next;
            }
            memset(&spans[span_count], 0, sizeof(RoItem));
            spans[span_count].kind = 1;
            spans[span_count].index = index;
            spans[span_count].top = table->bbox.y1;
            spans[span_count].bottom = table->bbox.y0;
            spans[span_count].center_y = 0.5 * (table->bbox.y0 + table->bbox.y1);
            spans[span_count].x0 = table->bbox.x0;
            spans[span_count].x1 = table->bbox.x1;
            spans[span_count].paint = table->first_paint;
            spans[span_count].size = median_size;
            span_count++;
            build->page_flags |= QW_PDF_READING_ORDER_FLAG_SPANNING_ELEMENTS;
        }
    }
    /* Images automatically split bands when they cross a gutter. */
    for (index = 0u; index < build->image_count; ++index) {
        const RoImage *image = &build->images[index];
        double width = image->bbox.x1 - image->bbox.x0;
        int group;
        if (!ro_rect_crosses_gutters(build, &image->bbox) &&
            !(body_width > 0.0 && width > 0.85 * body_width)) {
            continue;
        }
        group = ro_span_new(build);
        if (group < 0) {
            free(spans);
            free(items);
            return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                "cannot allocate image band");
        }
        build->span_groups[group].is_image = 1;
        build->span_groups[group].bbox = image->bbox;
        if (span_count == span_capacity) {
            size_t next = span_capacity == 0u ? 16u : span_capacity * 2u;
            RoItem *grown = (RoItem *)realloc(spans, next * sizeof(RoItem));
            if (grown == NULL) {
                free(spans);
                free(items);
                return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                    QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                    "cannot allocate image items");
            }
            spans = grown;
            span_capacity = next;
        }
        memset(&spans[span_count], 0, sizeof(RoItem));
        spans[span_count].kind = 2;
        spans[span_count].index = (size_t)group;
        spans[span_count].top = image->bbox.y1;
        spans[span_count].bottom = image->bbox.y0;
        spans[span_count].center_y = 0.5 * (image->bbox.y0 + image->bbox.y1);
        spans[span_count].x0 = image->bbox.x0;
        spans[span_count].x1 = image->bbox.x1;
        spans[span_count].paint = image->paint_index;
        spans[span_count].size = median_size;
        span_count++;
        build->page_flags |= QW_PDF_READING_ORDER_FLAG_SPANNING_ELEMENTS;
    }
    if (span_count > 1u) {
        qsort(spans, span_count, sizeof(RoItem), ro_span_item_compare);
    }
    /* 2. Non-spanning items. */
    for (index = 0u; index < build->line_count; ++index) {
        const RoLine *line = &build->lines[index];
        if (!ro_line_column_eligible(line)) continue;
        if (line->role == QW_PDF_READING_BLOCK_TABLE) continue;
        if (line->spanning) continue;
        if ((line->flags & QW_PDF_READING_LINE_FLAG_VERTICAL) != 0u) continue;
        if (item_count == item_capacity) {
            size_t next = item_capacity == 0u ? 32u : item_capacity * 2u;
            RoItem *grown = (RoItem *)realloc(items,
                                              next * sizeof(RoItem));
            if (grown == NULL) {
                free(spans);
                free(items);
                return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                    QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                    "cannot allocate column items");
            }
            items = grown;
            item_capacity = next;
        }
        memset(&items[item_count], 0, sizeof(RoItem));
        items[item_count].kind = 0;
        items[item_count].index = index;
        items[item_count].top = line->bbox.y1;
        items[item_count].bottom = line->bbox.y0;
        items[item_count].center_y = 0.5 * (line->bbox.y0 + line->bbox.y1);
        items[item_count].x0 = line->bbox.x0;
        items[item_count].x1 = line->bbox.x1;
        items[item_count].size = line->max_up;
        items[item_count].paint = line->paint_first;
        items[item_count].vertical = 0;
        items[item_count].column = line->column ==
                                           (uint32_t)QW_PDF_READING_ORDER_NO_INDEX
                                       ? 0
                                       : (int)line->column;
        item_count++;
    }
    for (index = 0u; index < build->table_count; ++index) {
        const RoTable *table = &build->tables[index];
        double width = table->bbox.x1 - table->bbox.x0;
        double center;
        int column = 0;
        if (ro_table_crosses_gutters(build, table) ||
            (body_width > 0.0 && width > 0.85 * body_width)) {
            continue;
        }
        center = 0.5 * (table->bbox.x0 + table->bbox.x1);
        for (c = 0u; c < build->column_count; ++c) {
            if (center >= build->col_x0[c] && center <= build->col_x1[c]) {
                column = (int)c;
                break;
            }
        }
        if (item_count == item_capacity) {
            size_t next = item_capacity == 0u ? 32u : item_capacity * 2u;
            RoItem *grown = (RoItem *)realloc(items,
                                              next * sizeof(RoItem));
            if (grown == NULL) {
                free(spans);
                free(items);
                return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                    QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                    "cannot allocate table column items");
            }
            items = grown;
            item_capacity = next;
        }
        memset(&items[item_count], 0, sizeof(RoItem));
        items[item_count].kind = 1;
        items[item_count].index = index;
        items[item_count].top = table->bbox.y1;
        items[item_count].bottom = table->bbox.y0;
        items[item_count].center_y = 0.5 * (table->bbox.y0 + table->bbox.y1);
        items[item_count].x0 = table->bbox.x0;
        items[item_count].x1 = table->bbox.x1;
        items[item_count].size = median_size;
        items[item_count].paint = table->first_paint;
        items[item_count].vertical = 0;
        items[item_count].column = column;
        item_count++;
    }
    /* 3. Slots: number of spanning elements whose centre is above the item. */
    for (index = 0u; index < item_count; ++index) {
        size_t s;
        int slot = 0;
        for (s = 0u; s < span_count; ++s) {
            if (spans[s].center_y > items[index].center_y) slot++;
        }
        items[index].slot = slot;
        items[index].column_order =
            build->rtl_columns
                ? (int)build->column_count - 1 - items[index].column
                : items[index].column;
    }
    if (item_count > 1u) {
        qsort(items, item_count, sizeof(RoItem), ro_item_slot_compare);
    }
    /* 4. Emit slot by slot. */
    {
        size_t slot;
        size_t cursor = 0u;
        for (slot = 0u; slot <= span_count; ++slot) {
            while (cursor < item_count &&
                   (size_t)items[cursor].slot == slot) {
                ro_emit_item(build, &items[cursor], order, used);
                cursor++;
            }
            if (slot < span_count) {
                ro_emit_item(build, &spans[slot], order, used);
            }
        }
    }
    free(spans);
    free(items);
    return QW_STATUS_OK;
}

static int ro_order_generic(RoBuild *build, size_t *order, size_t *used) {
    RoItem *items = NULL;
    size_t item_count = 0u;
    size_t item_capacity = 0u;
    size_t index;
    double median_size = ro_median_line_size(build);

    for (index = 0u; index < build->line_count; ++index) {
        const RoLine *line = &build->lines[index];
        if (!ro_is_body_role((int)line->role)) continue;
        if (line->role == QW_PDF_READING_BLOCK_TABLE) continue;
        if ((line->flags & QW_PDF_READING_LINE_FLAG_VERTICAL) != 0u) continue;
        if (item_count == item_capacity) {
            size_t next = item_capacity == 0u ? 32u : item_capacity * 2u;
            RoItem *grown = (RoItem *)realloc(items,
                                              next * sizeof(RoItem));
            if (grown == NULL) {
                free(items);
                return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                    QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                    "cannot allocate generic items");
            }
            items = grown;
            item_capacity = next;
        }
        memset(&items[item_count], 0, sizeof(RoItem));
        items[item_count].kind = 0;
        items[item_count].index = index;
        items[item_count].top = line->bbox.y1;
        items[item_count].bottom = line->bbox.y0;
        items[item_count].center_y = 0.5 * (line->bbox.y0 + line->bbox.y1);
        items[item_count].x0 = line->bbox.x0;
        items[item_count].x1 = line->bbox.x1;
        items[item_count].size = line->max_up;
        items[item_count].paint = line->paint_first;
        items[item_count].vertical = 0;
        item_count++;
    }
    for (index = 0u; index < build->table_count; ++index) {
        const RoTable *table = &build->tables[index];
        if (item_count == item_capacity) {
            size_t next = item_capacity == 0u ? 32u : item_capacity * 2u;
            RoItem *grown = (RoItem *)realloc(items,
                                              next * sizeof(RoItem));
            if (grown == NULL) {
                free(items);
                return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                    QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                    "cannot allocate generic table items");
            }
            items = grown;
            item_capacity = next;
        }
        memset(&items[item_count], 0, sizeof(RoItem));
        items[item_count].kind = 1;
        items[item_count].index = index;
        items[item_count].top = table->bbox.y1;
        items[item_count].bottom = table->bbox.y0;
        items[item_count].center_y = 0.5 * (table->bbox.y0 + table->bbox.y1);
        items[item_count].x0 = table->bbox.x0;
        items[item_count].x1 = table->bbox.x1;
        items[item_count].size = median_size;
        items[item_count].paint = table->first_paint;
        items[item_count].vertical = 0;
        item_count++;
    }
    /* Group vertical lines by x (within 1 pt) into columns. */
    {
        RoLineKey *keys = NULL;
        size_t key_count = 0u;
        size_t key_index;
        RoLineKey *vertical = NULL;
        size_t vertical_count = 0u;
        if (!ro_line_key_list(build, &keys, &key_count, ro_is_body_role)) {
            free(items);
            return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                "cannot allocate vertical line keys");
        }
        vertical = (RoLineKey *)malloc((key_count + 1u) * sizeof(RoLineKey));
        if (vertical == NULL) {
            free(keys);
            free(items);
            return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                "cannot allocate vertical line keys");
        }
        for (key_index = 0u; key_index < key_count; ++key_index) {
            const RoLine *line = &build->lines[keys[key_index].line];
            if ((line->flags & QW_PDF_READING_LINE_FLAG_VERTICAL) == 0u) {
                continue;
            }
            if (line->role == QW_PDF_READING_BLOCK_TABLE) continue;
            vertical[vertical_count].line = keys[key_index].line;
            vertical[vertical_count].x0 = line->bbox.x0;
            vertical[vertical_count].top = line->bbox.y1;
            vertical[vertical_count].paint = line->paint_first;
            vertical_count++;
        }
        free(keys);
        if (vertical_count > 1u) {
            qsort(vertical, vertical_count, sizeof(RoLineKey),
                  ro_line_x_center_compare);
        }
        {
            size_t start = 0u;
            while (start < vertical_count) {
                size_t end = start + 1u;
                double group_x = vertical[start].x0;
                int group;
                while (end < vertical_count &&
                       fabs(vertical[end].x0 - group_x) <= 1.0) {
                    end++;
                }
                group = ro_span_new(build);
                if (group < 0) {
                    free(vertical);
                    free(items);
                    return ro_set_error(
                        build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                        QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                        "cannot allocate vertical groups");
                }
                {
                    /* Sort the group's lines top to bottom. */
                    size_t i;
                    for (i = start + 1u; i < end; ++i) {
                        RoLineKey value = vertical[i];
                        size_t at = i;
                        while (at > start &&
                               vertical[at - 1u].top < value.top) {
                            vertical[at] = vertical[at - 1u];
                            --at;
                        }
                        vertical[at] = value;
                    }
                }
                if (item_count == item_capacity) {
                    size_t next = item_capacity == 0u ? 32u
                                                      : item_capacity * 2u;
                    RoItem *grown = (RoItem *)realloc(
                        items, next * sizeof(RoItem));
                    if (grown == NULL) {
                        free(vertical);
                        free(items);
                        return ro_set_error(
                            build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                            QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                            "cannot allocate vertical items");
                    }
                    items = grown;
                    item_capacity = next;
                }
                memset(&items[item_count], 0, sizeof(RoItem));
                items[item_count].kind = 2;
                items[item_count].index = (size_t)group;
                items[item_count].vertical = 1;
                items[item_count].top = -1e300;
                items[item_count].bottom = 1e300;
                items[item_count].x0 = 1e300;
                items[item_count].x1 = -1e300;
                items[item_count].paint = 0xFFFFFFFFu;
                items[item_count].size = 0.0;
                {
                    size_t i;
                    for (i = start; i < end; ++i) {
                        const RoLine *line =
                            &build->lines[vertical[i].line];
                        if (!ro_span_push(build, group, vertical[i].line, 0)) {
                            free(vertical);
                            free(items);
                            return ro_set_error(
                                build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                "cannot allocate vertical column lines");
                        }
                        ro_span_add_bbox(build, group, &line->bbox);
                        if (line->bbox.y1 > items[item_count].top) {
                            items[item_count].top = line->bbox.y1;
                        }
                        if (line->bbox.y0 < items[item_count].bottom) {
                            items[item_count].bottom = line->bbox.y0;
                        }
                        if (line->bbox.x0 < items[item_count].x0) {
                            items[item_count].x0 = line->bbox.x0;
                        }
                        if (line->bbox.x1 > items[item_count].x1) {
                            items[item_count].x1 = line->bbox.x1;
                        }
                        if (line->paint_first < items[item_count].paint) {
                            items[item_count].paint = line->paint_first;
                        }
                        if (line->max_up > items[item_count].size) {
                            items[item_count].size = line->max_up;
                        }
                    }
                }
                if (items[item_count].size <= 0.0) {
                    items[item_count].size = median_size;
                }
                items[item_count].center_y =
                    0.5 * (items[item_count].top + items[item_count].bottom);
                item_count++;
                start = end;
            }
        }
        free(vertical);
    }
    if (item_count > 1u) {
        qsort(items, item_count, sizeof(RoItem), ro_item_generic_compare);
    }
    for (index = 0u; index < item_count; ++index) {
        ro_emit_item(build, &items[index], order, used);
    }
    free(items);
    return QW_STATUS_OK;
}

static int ro_order_body(RoBuild *build, size_t *order, size_t *used) {
    if (build->ambiguous_columns) {
        RoLineKey *keys = NULL;
        size_t key_count = 0u;
        size_t index;
        build->page_flags |= QW_PDF_READING_ORDER_FLAG_ORDER_UNCERTAIN;
        if (!ro_line_key_list(build, &keys, &key_count, ro_is_body_role)) {
            return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                "cannot allocate paint-order keys");
        }
        qsort(keys, key_count, sizeof(RoLineKey), ro_key_paint_compare);
        for (index = 0u; index < key_count; ++index) {
            order[(*used)++] = keys[index].line;
        }
        free(keys);
        return QW_STATUS_OK;
    }
    if (build->column_count >= 2u) {
        return ro_order_columns_layout(build, order, used);
    }
    return ro_order_generic(build, order, used);
}

int ro_build_order_lines(RoBuild *build) {
    size_t index;
    size_t used = 0u;
    size_t total = build->line_count;
    size_t *order;
    uint8_t *seen;
    order = (size_t *)calloc(total > 0u ? total : 1u, sizeof(size_t));
    seen = (uint8_t *)calloc(total > 0u ? total : 1u, sizeof(uint8_t));
    if (order == NULL || seen == NULL) {
        free(order);
        free(seen);
        return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                            QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                            "cannot allocate reading-order lines");
    }
    /* Header lines first. */
    {
        RoLineKey *keys = NULL;
        size_t count = 0u;
        size_t key;
        if (!ro_line_key_list(build, &keys, &count, ro_is_header_role)) {
            free(order);
            free(seen);
            return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                "cannot allocate header keys");
        }
        qsort(keys, count, sizeof(RoLineKey), ro_key_top_compare);
        for (key = 0u; key < count; ++key) {
            order[used++] = keys[key].line;
        }
        free(keys);
    }
    {
        int status = ro_order_body(build, order, &used);
        if (status != QW_STATUS_OK) {
            free(order);
            free(seen);
            return status;
        }
    }
    /* Footnote lines. */
    {
        RoLineKey *keys = NULL;
        size_t count = 0u;
        size_t key;
        if (!ro_line_key_list(build, &keys, &count, ro_is_footnote_role)) {
            free(order);
            free(seen);
            return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                "cannot allocate footnote keys");
        }
        qsort(keys, count, sizeof(RoLineKey), ro_key_top_compare);
        for (key = 0u; key < count; ++key) {
            order[used++] = keys[key].line;
        }
        free(keys);
    }
    /* Footer lines. */
    {
        RoLineKey *keys = NULL;
        size_t count = 0u;
        size_t key;
        if (!ro_line_key_list(build, &keys, &count, ro_is_footer_role)) {
            free(order);
            free(seen);
            return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                "cannot allocate footer keys");
        }
        qsort(keys, count, sizeof(RoLineKey), ro_key_top_compare);
        for (key = 0u; key < count; ++key) {
            order[used++] = keys[key].line;
        }
        free(keys);
    }
    /* Marked artifacts last, in original paint order. */
    {
        RoLineKey *keys = NULL;
        size_t count = 0u;
        size_t key;
        if (!ro_line_key_list(build, &keys, &count, ro_is_artifact_role)) {
            free(order);
            free(seen);
            return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                "cannot allocate artifact keys");
        }
        qsort(keys, count, sizeof(RoLineKey), ro_key_paint_compare);
        for (key = 0u; key < count; ++key) {
            order[used++] = keys[key].line;
        }
        free(keys);
    }
    /* Safety net: append any line missed above in original paint order. */
    for (index = 0u; index < used; ++index) {
        if (order[index] < total) seen[order[index]] = 1u;
    }
    if (used < total) {
        RoLineKey *keys = (RoLineKey *)malloc((total + 1u) * sizeof(RoLineKey));
        size_t count = 0u;
        if (keys == NULL) {
            free(order);
            free(seen);
            return ro_set_error(build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                                "cannot allocate missing-line keys");
        }
        for (index = 0u; index < total; ++index) {
            if (seen[index]) continue;
            keys[count].line = index;
            keys[count].top = build->lines[index].bbox.y1;
            keys[count].x0 = build->lines[index].bbox.x0;
            keys[count].paint = build->lines[index].paint_first;
            count++;
        }
        qsort(keys, count, sizeof(RoLineKey), ro_key_paint_compare);
        for (index = 0u; index < count; ++index) {
            order[used++] = keys[index].line;
        }
        free(keys);
    }
    free(seen);
    build->order_lines = order;
    build->order_line_count = used;
    return QW_STATUS_OK;
}
