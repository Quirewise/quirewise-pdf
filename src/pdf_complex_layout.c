/*
 * T10 complex-text refinement of a K1 layout snapshot.
 *
 * The base snapshot comes from the T07 producer (one source per code, one
 * glyph per non-blank code, one cluster per code, logical == paint order).
 * This module:
 *   1. scans /ActualText marked content in every scope (pdf_complex_marked.c);
 *   2. groups sources into clusters: one /ActualText span, a base plus its
 *      following combining marks, or a single code/glyph;
 *   3. derives cluster Unicode, mapping provenance, flags and glyph/source
 *      membership, preserving every painted glyph and its geometry;
 *   4. computes reading order, direction and RTL flags per painted line run
 *      (pdf_complex_order.c);
 *   5. emits a new, self-contained K1 snapshot through the public builder.
 *
 * No T07 advance/geometry code, T04 mapping code or public header is changed.
 */

#include "pdf_complex_internal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define QW_COMPLEX_NO_INDEX 0xFFFFFFFFu

typedef struct ComplexGroup {
    uint32_t source_first;
    uint32_t source_count;
    int32_t span; /* index into the scanned span list, or -1 */
    const uint32_t *scalars;
    uint32_t scalar_count;
    QwPdfLayoutMappingSource mapping_source;
    QwPdfLayoutConfidence confidence;
    uint32_t flags;
    uint32_t glyph_first;
    uint32_t glyph_count;
    uint32_t ink_flags;
    QwPdfLayoutRect ink_bounds;
    QwPdfLayoutPoint origin;
    QwPdfLayoutVector baseline;
    QwPdfLayoutVector advance;
    QwPdfLayoutVector up;
    QwPdfLayoutQuad selection_quad;
    QwPdfLayoutVisibility visibility;
    QwPdfLayoutDirection direction;
    uint32_t logical_index;
    int is_whitespace;
    int is_combining;
    int is_ligature;
    int has_actual;
} ComplexGroup;

static int complex_fail(QwError *error, QwStatus status, const char *code,
                        const char *message) {
    if (error != NULL) {
        qw_error_set(error, status, code, message);
    }
    return (int)status;
}

static void complex_make_quad(QwPdfLayoutPoint origin,
                              QwPdfLayoutVector advance,
                              QwPdfLayoutVector up, QwPdfLayoutQuad *quad) {
    quad->corner[0] = origin;
    quad->corner[1].x = origin.x + advance.dx;
    quad->corner[1].y = origin.y + advance.dy;
    quad->corner[2].x = origin.x + advance.dx + up.dx;
    quad->corner[2].y = origin.y + advance.dy + up.dy;
    quad->corner[3].x = origin.x + up.dx;
    quad->corner[3].y = origin.y + up.dy;
}

static int complex_scalar_push(QwArena *arena, uint32_t **items,
                               uint32_t *count, uint32_t *capacity,
                               uint32_t scalar) {
    if (*count == *capacity) {
        uint32_t next = *capacity != 0u ? *capacity * 2u : 8u;
        uint32_t *grown = (uint32_t *)qw_arena_alloc(
            arena, (size_t)next * sizeof(uint32_t), sizeof(uint32_t));
        if (grown == NULL) {
            return 0;
        }
        if (*items != NULL && *count > 0u) {
            memcpy(grown, *items, (size_t)*count * sizeof(uint32_t));
        }
        *items = grown;
        *capacity = next;
    }
    (*items)[(*count)++] = scalar;
    return 1;
}

static int complex_visibility_rank(QwPdfLayoutVisibility visibility) {
    switch (visibility) {
    case QW_PDF_LAYOUT_VISIBILITY_VISIBLE:
        return 5;
    case QW_PDF_LAYOUT_VISIBILITY_INVISIBLE:
        return 4;
    case QW_PDF_LAYOUT_VISIBILITY_SEMANTIC_ONLY:
        return 3;
    case QW_PDF_LAYOUT_VISIBILITY_BLANK:
        return 2;
    case QW_PDF_LAYOUT_VISIBILITY_UNKNOWN:
        return 1;
    default:
        return 0;
    }
}

static int complex_options_valid(const QwPdfComplexOptions *options) {
    if (options == NULL) {
        return 1;
    }
    if ((options->struct_size != 0u &&
         options->struct_size != sizeof(*options)) ||
        options->flags != 0u || options->reserved != 0u) {
        return 0;
    }
    return 1;
}

/* Preflight: T10 refines the T07 painted form (one code -> zero or one glyph,
 * one glyph -> exactly one source, horizontal).  Any other K1 shape is
 * rejected instead of silently breaking the glyph<->source relation. */
static int complex_base_supported(const QwPdfLayoutSnapshot *base,
                                  const QwPdfLayoutInfo *info,
                                  QwError *error) {
    uint32_t index;
    for (index = 0u; index < info->glyph_count; ++index) {
        const QwPdfLayoutGlyph *glyph = qw_pdf_layout_glyph(base, index);
        if (glyph == NULL || glyph->source_count != 1u) {
            return complex_fail(
                error, QW_STATUS_ERR_UNSUPPORTED,
                QW_PDF_COMPLEX_ERROR_UNSUPPORTED,
                "T10 expects the T07 one-glyph-one-source painted form");
        }
        if (glyph->writing_mode != QW_PDF_LAYOUT_WRITING_HORIZONTAL) {
            return complex_fail(
                error, QW_STATUS_ERR_UNSUPPORTED,
                QW_PDF_COMPLEX_ERROR_UNSUPPORTED,
                "T10 is horizontal-only; vertical layout is owned by T09");
        }
    }
    /* Cluster-level shape: a vertical TTB/BTT cluster can be present even
     * when its glyphs look horizontal (e.g. a mixed producer); T10 must
     * reject the page instead of re-emitting the vertical run as horizontal
     * clusters. */
    for (index = 0u; index < info->cluster_count; ++index) {
        const QwPdfLayoutCluster *cluster =
            qw_pdf_layout_cluster(base, index);
        if (cluster == NULL) {
            return complex_fail(
                error, QW_STATUS_ERR_UNSUPPORTED,
                QW_PDF_COMPLEX_ERROR_UNSUPPORTED,
                "T10 expects a complete K1 cluster list");
        }
        if (cluster->writing_mode != QW_PDF_LAYOUT_WRITING_HORIZONTAL ||
            cluster->direction == QW_PDF_LAYOUT_DIRECTION_TTB ||
            cluster->direction == QW_PDF_LAYOUT_DIRECTION_BTT) {
            return complex_fail(
                error, QW_STATUS_ERR_UNSUPPORTED,
                QW_PDF_COMPLEX_ERROR_UNSUPPORTED,
                "T10 is horizontal-only; vertical layout is owned by T09");
        }
    }
    for (index = 0u; index < info->source_count; ++index) {
        const QwPdfLayoutSourceChar *source =
            qw_pdf_layout_source(base, index);
        if (source == NULL || source->scope >= info->scope_count ||
            source->cluster == QW_PDF_LAYOUT_NO_CLUSTER ||
            source->cluster >= info->cluster_count) {
            return complex_fail(
                error, QW_STATUS_ERR_UNSUPPORTED,
                QW_PDF_COMPLEX_ERROR_UNSUPPORTED,
                "T10 expects sources bound to a scope and a cluster");
        }
        if (source->glyph_count > 1u) {
            return complex_fail(
                error, QW_STATUS_ERR_UNSUPPORTED,
                QW_PDF_COMPLEX_ERROR_UNSUPPORTED,
                "T10 does not split a multi-glyph source");
        }
        if (source->glyph_count == 1u) {
            const QwPdfLayoutGlyph *glyph;
            if (source->glyph_first >= info->glyph_count) {
                return complex_fail(
                    error, QW_STATUS_ERR_UNSUPPORTED,
                    QW_PDF_COMPLEX_ERROR_UNSUPPORTED,
                    "source glyph range is out of bounds");
            }
            glyph = qw_pdf_layout_glyph(base, source->glyph_first);
            if (glyph == NULL || glyph->source_first != index) {
                return complex_fail(
                    error, QW_STATUS_ERR_UNSUPPORTED,
                    QW_PDF_COMPLEX_ERROR_UNSUPPORTED,
                    "T10 expects a one-to-one painted glyph mapping");
            }
        }
    }
    return 1;
}

/* Per-source span assignment: for each source pick the innermost valid
 * /ActualText span (same scope) that fully contains its raw byte interval. */
static int complex_bind_spans(QwArena *arena, const QwPdfLayoutSnapshot *base,
                              const QwPdfLayoutInfo *info,
                              const QwComplexSpanList *spans,
                              int32_t *span_of_source) {
    uint32_t *scope_span_first = NULL;
    uint32_t *scope_source_first = NULL;
    uint32_t *scope_source_count = NULL;
    uint32_t *scope_source_ids = NULL;
    uint32_t scope;
    uint32_t source;
    size_t total = 0u;

    for (source = 0u; source < info->source_count; ++source) {
        span_of_source[source] = -1;
    }
    scope_span_first = (uint32_t *)qw_arena_alloc(
        arena, ((size_t)info->scope_count + 1u) * sizeof(uint32_t),
        sizeof(uint32_t));
    scope_source_first = (uint32_t *)qw_arena_alloc(
        arena, ((size_t)info->scope_count + 1u) * sizeof(uint32_t),
        sizeof(uint32_t));
    scope_source_count = (uint32_t *)qw_arena_alloc(
        arena, ((size_t)info->scope_count + 1u) * sizeof(uint32_t),
        sizeof(uint32_t));
    if (info->source_count > 0u) {
        scope_source_ids = (uint32_t *)qw_arena_alloc(
            arena, (size_t)info->source_count * sizeof(uint32_t),
            sizeof(uint32_t));
    }
    if (scope_span_first == NULL || scope_source_first == NULL ||
        scope_source_count == NULL ||
        (info->source_count > 0u && scope_source_ids == NULL)) {
        return 0;
    }
    /* Spans are sorted by (scope, start, depth); count them per scope. */
    {
        size_t cursor = 0u;
        for (scope = 0u; scope < info->scope_count; ++scope) {
            scope_span_first[scope] = (uint32_t)cursor;
            while (cursor < spans->count &&
                   spans->items[cursor].scope == scope) {
                cursor++;
            }
        }
        scope_span_first[info->scope_count] = (uint32_t)cursor;
    }
    /* Per-scope source lists, in source order (ascending offset per scope in
     * the T07 producer). */
    for (scope = 0u; scope < info->scope_count; ++scope) {
        scope_source_count[scope] = 0u;
    }
    for (source = 0u; source < info->source_count; ++source) {
        const QwPdfLayoutSourceChar *src = qw_pdf_layout_source(base, source);
        scope_source_count[src->scope]++;
    }
    for (scope = 0u; scope < info->scope_count; ++scope) {
        scope_source_first[scope] = (uint32_t)total;
        total += scope_source_count[scope];
    }
    scope_source_first[info->scope_count] = (uint32_t)total;
    for (scope = 0u; scope < info->scope_count; ++scope) {
        scope_source_count[scope] = 0u;
    }
    for (source = 0u; source < info->source_count; ++source) {
        const QwPdfLayoutSourceChar *src = qw_pdf_layout_source(base, source);
        uint32_t slot = scope_source_first[src->scope] +
                        scope_source_count[src->scope];
        scope_source_ids[slot] = source;
        scope_source_count[src->scope]++;
    }
    for (scope = 0u; scope < info->scope_count; ++scope) {
        uint32_t cursor = scope_span_first[scope];
        const uint32_t span_end = scope_span_first[scope + 1u];
        uint32_t active[128];
        uint32_t active_count = 0u;
        uint32_t list_start = scope_source_first[scope];
        uint32_t list_count = scope_source_count[scope];
        uint32_t k;
        for (k = 0u; k < list_count; ++k) {
            uint32_t source_id = scope_source_ids[list_start + k];
            const QwPdfLayoutSourceChar *src =
                qw_pdf_layout_source(base, source_id);
            uint64_t src_start = src->offset;
            uint64_t src_end = src->offset + src->span;
            int32_t best = -1;
            uint32_t a;
            while (cursor < span_end &&
                   spans->items[cursor].start <= src_start) {
                if (spans->items[cursor].end >= src_end &&
                    active_count < 128u) {
                    active[active_count++] = cursor;
                }
                cursor++;
            }
            {
                uint32_t keep = 0u;
                for (a = 0u; a < active_count; ++a) {
                    if (spans->items[active[a]].end >= src_end) {
                        active[keep++] = active[a];
                    }
                }
                active_count = keep;
            }
            for (a = 0u; a < active_count; ++a) {
                const QwComplexSpan *span = &spans->items[active[a]];
                if (span->state != 1u) {
                    continue;
                }
                if (best < 0 ||
                    span->depth > spans->items[best].depth) {
                    best = (int32_t)active[a];
                }
            }
            span_of_source[source_id] = best;
        }
    }
    return 1;
}

/* Fills one group: scalars, mapping, flags, glyph membership, geometry, ink
 * and visibility.  *next_glyph is advanced for kept glyphs. */
static int complex_fill_group(
    QwArena *arena, const QwPdfLayoutSnapshot *base,
    const QwPdfLayoutInfo *info, const QwComplexSpanList *spans,
    const uint8_t *source_is_blank, const uint8_t *source_is_combining,
    const int32_t *span_of_source, uint32_t source_first,
    uint32_t source_count, ComplexGroup *group, uint32_t *next_glyph,
    uint32_t *glyph_new_index, int32_t *old_glyph_group, uint32_t group_index,
    QwError *error) {
    uint32_t index;
    int mapped_any = 0;
    QwPdfLayoutMappingSource first_mapping = QW_PDF_LAYOUT_MAP_NONE;
    QwPdfLayoutConfidence min_confidence = QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN;
    uint32_t *built = NULL;
    uint32_t built_count = 0u;
    uint32_t built_capacity = 0u;
    int all_white;
    int all_blank = 1;
    int has_combining = 0;
    uint32_t first_old = QW_COMPLEX_NO_INDEX;
    double kept_x = 0.0;
    double kept_y = 0.0;
    double total_x = 0.0;
    double total_y = 0.0;
    int any_valid_ink = 0;
    int all_empty_ink = 1;
    QwPdfLayoutRect ink_union;
    QwPdfLayoutVisibility best_visibility = QW_PDF_LAYOUT_VISIBILITY_UNKNOWN;
    int best_visibility_rank = 0;
    int drop_glyphs = 0;

    memset(group, 0, sizeof(*group));
    group->source_first = source_first;
    group->source_count = source_count;
    group->span = span_of_source[source_first];
    group->has_actual = group->span >= 0 ? 1 : 0;
    group->mapping_source = QW_PDF_LAYOUT_MAP_NONE;
    group->confidence = QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN;
    group->visibility = QW_PDF_LAYOUT_VISIBILITY_UNKNOWN;
    group->direction = QW_PDF_LAYOUT_DIRECTION_LTR;
    memset(&ink_union, 0, sizeof(ink_union));

    /* ---- 1. cluster Unicode + mapping provenance ------------------------ */
    if (group->has_actual) {
        const QwComplexSpan *span = &spans->items[group->span];
        group->scalars = span->scalars;
        group->scalar_count = span->scalar_count;
        group->mapping_source = QW_PDF_LAYOUT_MAP_ACTUAL_TEXT;
        group->confidence = QW_PDF_LAYOUT_CONFIDENCE_EXACT;
        group->flags |= QW_PDF_LAYOUT_CLUSTER_FLAG_ACTUAL_TEXT;
    } else {
        const QwPdfLayoutSourceChar *first_src =
            qw_pdf_layout_source(base, source_first);
        const uint32_t *first_u =
            first_src->unicode_count > 0u
                ? qw_pdf_layout_unicode(base, first_src->unicode_offset,
                                        first_src->unicode_count)
                : NULL;
        const uint32_t *expansion = NULL;
        uint32_t expansion_count = 0u;
        if (source_count == 1u && first_src->unicode_count == 1u &&
            first_u != NULL &&
            qw_pdf_complex_expand_latin_ligature(first_u[0], &expansion,
                                                 &expansion_count)) {
            group->scalars = expansion;
            group->scalar_count = expansion_count;
            group->mapping_source = QW_PDF_LAYOUT_MAP_HEURISTIC;
            group->confidence = QW_PDF_LAYOUT_CONFIDENCE_DERIVED;
            group->is_ligature = 1;
        } else {
            for (index = 0u; index < source_count; ++index) {
                const QwPdfLayoutSourceChar *src =
                    qw_pdf_layout_source(base, source_first + index);
                const uint32_t *u;
                uint32_t k;
                if (src->unicode_count == 0u) {
                    continue;
                }
                u = qw_pdf_layout_unicode(base, src->unicode_offset,
                                          src->unicode_count);
                if (u == NULL) {
                    continue;
                }
                if (!mapped_any) {
                    mapped_any = 1;
                    first_mapping = src->mapping_source;
                    min_confidence = src->confidence;
                } else if ((int)src->confidence < (int)min_confidence) {
                    min_confidence = src->confidence;
                }
                for (k = 0u; k < src->unicode_count; ++k) {
                    if (!complex_scalar_push(arena, &built, &built_count,
                                             &built_capacity, u[k])) {
                        return complex_fail(
                            error, QW_STATUS_ERR_OUT_OF_MEMORY,
                            QW_PDF_COMPLEX_ERROR_OUT_OF_MEMORY,
                            "cannot allocate cluster scalars");
                    }
                }
            }
            group->scalars = built_count > 0u ? built : NULL;
            group->scalar_count = built_count;
            if (built_count > 0u) {
                group->mapping_source = first_mapping;
                group->confidence = min_confidence;
                if (source_count == 1u &&
                    (qw_pdf_complex_is_latin_ligature_seq(built,
                                                          built_count) ||
                     qw_pdf_complex_is_arabic_ligature_seq(built,
                                                           built_count))) {
                    group->is_ligature = 1;
                }
            }
        }
    }
    if (group->scalar_count == 0u) {
        group->mapping_source = QW_PDF_LAYOUT_MAP_NONE;
        group->confidence = QW_PDF_LAYOUT_CONFIDENCE_UNKNOWN;
    }

    /* ---- 2. flags derived from the scalars and sources ------------------ */
    all_white = group->scalar_count > 0u ? 1 : 0;
    for (index = 0u; index < group->scalar_count; ++index) {
        if (!qw_pdf_complex_is_whitespace(group->scalars[index])) {
            all_white = 0;
        }
        if (qw_pdf_complex_is_combining(group->scalars[index])) {
            has_combining = 1;
        }
    }
    for (index = 0u; index < source_count; ++index) {
        if (!source_is_blank[source_first + index]) {
            all_blank = 0;
        }
        if (source_is_combining[source_first + index]) {
            has_combining = 1;
        }
    }
    group->is_whitespace = all_white || (group->scalar_count == 0u && all_blank);
    group->is_combining = has_combining;

    /* ---- 3. glyph membership; drop only INVISIBLE glyphs under ActualText */
    if (group->has_actual) {
        int all_invisible = 1;
        int glyph_found = 0;
        for (index = 0u; index < source_count; ++index) {
            const QwPdfLayoutSourceChar *src =
                qw_pdf_layout_source(base, source_first + index);
            uint32_t k;
            for (k = 0u; k < src->glyph_count; ++k) {
                const QwPdfLayoutGlyph *glyph =
                    qw_pdf_layout_glyph(base, src->glyph_first + k);
                if (glyph != NULL) {
                    glyph_found = 1;
                    if (glyph->visibility !=
                        QW_PDF_LAYOUT_VISIBILITY_INVISIBLE) {
                        all_invisible = 0;
                    }
                }
            }
        }
        drop_glyphs = glyph_found && all_invisible;
    }
    group->glyph_first = *next_glyph;
    group->glyph_count = 0u;
    for (index = 0u; index < source_count; ++index) {
        const QwPdfLayoutSourceChar *src =
            qw_pdf_layout_source(base, source_first + index);
        uint32_t k;
        for (k = 0u; k < src->glyph_count; ++k) {
            uint32_t old = src->glyph_first + k;
            const QwPdfLayoutGlyph *glyph =
                qw_pdf_layout_glyph(base, old);
            if (glyph == NULL) {
                continue;
            }
            if (first_old == QW_COMPLEX_NO_INDEX) {
                first_old = old;
            }
            total_x += glyph->advance.dx;
            total_y += glyph->advance.dy;
            old_glyph_group[old] = (int32_t)group_index;
            if (drop_glyphs) {
                continue;
            }
            glyph_new_index[old] = *next_glyph;
            (*next_glyph)++;
            group->glyph_count++;
            kept_x += glyph->advance.dx;
            kept_y += glyph->advance.dy;
            if ((glyph->ink_flags & QW_PDF_LAYOUT_INK_VALID) != 0u) {
                QwPdfLayoutRect box = glyph->ink_bounds;
                if (!any_valid_ink) {
                    ink_union = box;
                } else {
                    if (box.x0 < ink_union.x0) {
                        ink_union.x0 = box.x0;
                    }
                    if (box.y0 < ink_union.y0) {
                        ink_union.y0 = box.y0;
                    }
                    if (box.x1 > ink_union.x1) {
                        ink_union.x1 = box.x1;
                    }
                    if (box.y1 > ink_union.y1) {
                        ink_union.y1 = box.y1;
                    }
                }
                any_valid_ink = 1;
            } else if ((glyph->ink_flags & QW_PDF_LAYOUT_INK_EMPTY) == 0u) {
                all_empty_ink = 0;
            }
            {
                int rank = complex_visibility_rank(glyph->visibility);
                if (rank > best_visibility_rank) {
                    best_visibility_rank = rank;
                    best_visibility = glyph->visibility;
                }
            }
        }
    }

    /* ---- 4. cluster geometry (original glyph positions, never reshaped) - */
    if (first_old != QW_COMPLEX_NO_INDEX) {
        const QwPdfLayoutGlyph *first_glyph =
            qw_pdf_layout_glyph(base, first_old);
        group->origin = first_glyph->origin;
        group->baseline = first_glyph->baseline;
        group->up.dx = first_glyph->matrix.c;
        group->up.dy = first_glyph->matrix.d;
    } else {
        const QwPdfLayoutSourceChar *first_src =
            qw_pdf_layout_source(base, source_first);
        const QwPdfLayoutCluster *base_cluster =
            qw_pdf_layout_cluster(base, first_src->cluster);
        if (base_cluster == NULL) {
            return complex_fail(error, QW_STATUS_ERR_INTERNAL,
                                QW_PDF_COMPLEX_ERROR_INVALID_ARGUMENT,
                                "base source has no cluster geometry");
        }
        group->origin = base_cluster->origin;
        group->baseline = base_cluster->baseline;
        group->up.dx = base_cluster->selection_quad.corner[3].x -
                       base_cluster->selection_quad.corner[0].x;
        group->up.dy = base_cluster->selection_quad.corner[3].y -
                       base_cluster->selection_quad.corner[0].y;
    }
    if (group->glyph_count > 0u) {
        group->advance.dx = kept_x;
        group->advance.dy = kept_y;
    } else if (first_old != QW_COMPLEX_NO_INDEX) {
        /* Glyphs were INVISIBLE and replaced by /ActualText: the semantic
         * selection width is the sum of the original glyph advances. */
        group->advance.dx = total_x;
        group->advance.dy = total_y;
    } else {
        double sum_x = 0.0;
        double sum_y = 0.0;
        for (index = 0u; index < source_count; ++index) {
            const QwPdfLayoutSourceChar *src =
                qw_pdf_layout_source(base, source_first + index);
            const QwPdfLayoutCluster *base_cluster =
                qw_pdf_layout_cluster(base, src->cluster);
            if (base_cluster != NULL) {
                sum_x += base_cluster->advance.dx;
                sum_y += base_cluster->advance.dy;
            }
        }
        group->advance.dx = sum_x;
        group->advance.dy = sum_y;
    }
    complex_make_quad(group->origin, group->advance, group->up,
                      &group->selection_quad);

    /* ---- 5. ink and visibility ------------------------------------------ */
    memset(&group->ink_bounds, 0, sizeof(group->ink_bounds));
    if (group->glyph_count == 0u) {
        group->ink_flags = QW_PDF_LAYOUT_INK_EMPTY;
    } else if (any_valid_ink) {
        group->ink_flags = QW_PDF_LAYOUT_INK_VALID;
        group->ink_bounds = ink_union;
    } else if (all_empty_ink) {
        group->ink_flags = QW_PDF_LAYOUT_INK_EMPTY;
    } else {
        group->ink_flags = QW_PDF_LAYOUT_INK_UNKNOWN;
    }
    if (group->glyph_count > 0u) {
        group->visibility = best_visibility;
    } else if (group->has_actual) {
        group->visibility = QW_PDF_LAYOUT_VISIBILITY_SEMANTIC_ONLY;
    } else if (group->is_whitespace) {
        group->visibility = QW_PDF_LAYOUT_VISIBILITY_BLANK;
    } else {
        group->visibility = QW_PDF_LAYOUT_VISIBILITY_UNKNOWN;
    }

    /* ---- 6. cluster flags ------------------------------------------------ */
    group->flags = 0u;
    if (group->is_whitespace) {
        group->flags |= QW_PDF_LAYOUT_CLUSTER_FLAG_WHITESPACE;
    }
    if (group->glyph_count == 0u) {
        group->flags |= QW_PDF_LAYOUT_CLUSTER_FLAG_GLYPHLESS;
    }
    if (group->is_combining) {
        group->flags |= QW_PDF_LAYOUT_CLUSTER_FLAG_COMBINING;
    }
    if (group->is_ligature) {
        group->flags |= QW_PDF_LAYOUT_CLUSTER_FLAG_LIGATURE;
    }
    if (group->has_actual) {
        group->flags |= QW_PDF_LAYOUT_CLUSTER_FLAG_ACTUAL_TEXT;
    }
    if (group->scalar_count == 0u) {
        group->flags |= QW_PDF_LAYOUT_CLUSTER_FLAG_UNMAPPED;
    }
    if (group->visibility == QW_PDF_LAYOUT_VISIBILITY_SEMANTIC_ONLY) {
        group->flags |= QW_PDF_LAYOUT_CLUSTER_FLAG_SEMANTIC_ONLY;
    }
    (void)info;
    return 1;
}

static int complex_emit_scope(QwPdfLayoutBuilder *builder,
                              const QwPdfLayoutSnapshot *base,
                              const QwPdfLayoutScope *scope, QwError *error) {
    QwPdfLayoutScopeDesc desc;
    size_t name_length = 0u;
    size_t content_size = 0u;
    const uint8_t *content;
    const char *name;
    memset(&desc, 0, sizeof(desc));
    content = qw_pdf_layout_scope_content(base, scope->id, &content_size);
    name = qw_pdf_layout_scope_name(base, scope->id, &name_length);
    (void)name_length;
    desc.kind = scope->kind;
    desc.parent = scope->parent;
    desc.object_number = scope->object_number;
    desc.generation = scope->generation;
    desc.name = name;
    desc.content = content_size > 0u ? content : NULL;
    desc.content_size = (uint64_t)content_size;
    desc.form_matrix = scope->form_matrix;
    return qw_pdf_layout_builder_add_scope(builder, &desc, NULL, error) ==
           QW_STATUS_OK;
}

static int complex_emit_font(QwPdfLayoutBuilder *builder,
                             const QwPdfLayoutSnapshot *base,
                             const QwPdfLayoutFont *font, QwError *error) {
    QwPdfLayoutFontDesc desc;
    memset(&desc, 0, sizeof(desc));
    desc.kind = font->kind;
    desc.embedding = font->embedding;
    desc.source = font->source;
    desc.units_per_em = font->units_per_em;
    desc.flags = font->flags;
    desc.resource_name = qw_pdf_layout_font_resource_name(base, font->id, NULL);
    desc.base_name = qw_pdf_layout_font_base_name(base, font->id, NULL);
    desc.family_name = qw_pdf_layout_font_family_name(base, font->id, NULL);
    return qw_pdf_layout_builder_add_font(builder, &desc, NULL, error) ==
           QW_STATUS_OK;
}

void qw_pdf_complex_options_init(QwPdfComplexOptions *options) {
    if (options != NULL) {
        memset(options, 0, sizeof(*options));
        options->struct_size = sizeof(*options);
    }
}

int qw_pdf_complex_layout_refine(
    const QwPdfLayoutSnapshot *base, QwPdfDocument *document,
    const QwPdfPage *page, QwArena *arena,
    const QwPdfComplexOptions *options, QwReport *report,
    QwPdfLayoutSnapshot **out_snapshot, QwError *error) {
    QwPdfLayoutInfo info;
    QwPdfLayoutPageInfo page_info;
    const QwPdfLayoutPageInfo *base_page_info;
    QwComplexSpanList spans;
    int32_t *span_of_source = NULL;
    uint8_t *source_is_blank = NULL;
    uint8_t *source_is_combining = NULL;
    uint32_t *glyph_new_index = NULL;
    int32_t *old_glyph_group = NULL;
    ComplexGroup *groups = NULL;
    QwComplexOrderCluster *order = NULL;
    uint32_t *logical_order = NULL;
    QwPdfLayoutDirection *directions = NULL;
    uint8_t *rtl_flags = NULL;
    QwPdfLayoutBuilder *builder = NULL;
    QwPdfLayoutSnapshot *snapshot = NULL;
    QwError local_error;
    QwStatus status;
    uint32_t group_count = 0u;
    uint32_t next_glyph = 0u;
    uint32_t index;

    if (out_snapshot == NULL) {
        return complex_fail(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                            QW_PDF_COMPLEX_ERROR_INVALID_ARGUMENT,
                            "missing snapshot output");
    }
    *out_snapshot = NULL;
    if (base == NULL || arena == NULL || !complex_options_valid(options)) {
        return complex_fail(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                            QW_PDF_COMPLEX_ERROR_INVALID_ARGUMENT,
                            "base snapshot, arena and options are required");
    }
    qw_error_clear(&local_error);
    status = qw_pdf_layout_snapshot_validate(base, &local_error);
    if (status != QW_STATUS_OK) {
        if (error != NULL) {
            *error = local_error;
        }
        return (int)status;
    }
    if (qw_pdf_layout_snapshot_info(base, &info) != QW_STATUS_OK ||
        info.cluster_count == 0u) {
        return complex_fail(error, QW_STATUS_ERR_EMPTY,
                            QW_PDF_LAYOUT_ERROR_EMPTY,
                            "base snapshot has no clusters");
    }
    base_page_info = qw_pdf_layout_page_info(base);
    if (base_page_info == NULL) {
        return complex_fail(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                            QW_PDF_COMPLEX_ERROR_INVALID_ARGUMENT,
                            "base snapshot has no page info");
    }
    {
        int base_supported = complex_base_supported(base, &info, error);
        if (base_supported <= 0) {
            /* Failure returns a negative QwStatus (-5) and fills `error`;
             * a plain `if (!...)` would treat that as true. */
            return base_supported < 0 ? base_supported
                                      : (int)QW_STATUS_ERR_UNSUPPORTED;
        }
    }

    /* ---- 1. /ActualText scan + per-source binding ----------------------- */
    memset(&spans, 0, sizeof(spans));
    if (!qw_pdf_complex_scan_spans(arena, document, page, base, report,
                                   &spans, error)) {
        return complex_fail(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                            QW_PDF_COMPLEX_ERROR_OUT_OF_MEMORY,
                            "cannot scan marked content for /ActualText");
    }
    span_of_source = (int32_t *)qw_arena_alloc(
        arena, (size_t)info.source_count * sizeof(int32_t),
        sizeof(int32_t));
    source_is_blank = (uint8_t *)qw_arena_alloc(
        arena, (size_t)info.source_count, 1u);
    source_is_combining = (uint8_t *)qw_arena_alloc(
        arena, (size_t)info.source_count, 1u);
    glyph_new_index = (uint32_t *)qw_arena_alloc(
        arena, (size_t)info.glyph_count * sizeof(uint32_t),
        sizeof(uint32_t));
    old_glyph_group = (int32_t *)qw_arena_alloc(
        arena, (size_t)info.glyph_count * sizeof(int32_t),
        sizeof(int32_t));
    groups = (ComplexGroup *)qw_arena_alloc(
        arena, (size_t)info.source_count * sizeof(ComplexGroup),
        sizeof(void *));
    order = (QwComplexOrderCluster *)qw_arena_alloc(
        arena, (size_t)info.source_count * sizeof(QwComplexOrderCluster),
        sizeof(void *));
    logical_order = (uint32_t *)qw_arena_alloc(
        arena, (size_t)info.source_count * sizeof(uint32_t),
        sizeof(uint32_t));
    directions = (QwPdfLayoutDirection *)qw_arena_alloc(
        arena, (size_t)info.source_count * sizeof(QwPdfLayoutDirection),
        sizeof(QwPdfLayoutDirection));
    rtl_flags = (uint8_t *)qw_arena_alloc(arena, (size_t)info.source_count,
                                          1u);
    if (span_of_source == NULL || source_is_blank == NULL ||
        source_is_combining == NULL || glyph_new_index == NULL ||
        old_glyph_group == NULL || groups == NULL || order == NULL ||
        logical_order == NULL || directions == NULL || rtl_flags == NULL) {
        return complex_fail(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                            QW_PDF_COMPLEX_ERROR_OUT_OF_MEMORY,
                            "cannot allocate complex layout workspace");
    }
    if (!complex_bind_spans(arena, base, &info, &spans, span_of_source)) {
        return complex_fail(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                            QW_PDF_COMPLEX_ERROR_OUT_OF_MEMORY,
                            "cannot bind /ActualText spans to sources");
    }
    for (index = 0u; index < info.source_count; ++index) {
        const QwPdfLayoutSourceChar *src =
            qw_pdf_layout_source(base, index);
        source_is_blank[index] =
            (uint8_t)(src->glyph_count == 0u ? 1u : 0u);
        source_is_combining[index] = 0u;
        if (src->glyph_count > 0u && src->unicode_count > 0u) {
            const uint32_t *u = qw_pdf_layout_unicode(
                base, src->unicode_offset, src->unicode_count);
            uint32_t k;
            int all_combining = u != NULL ? 1 : 0;
            for (k = 0u; u != NULL && k < src->unicode_count; ++k) {
                if (!qw_pdf_complex_is_combining(u[k])) {
                    all_combining = 0;
                }
            }
            source_is_combining[index] = (uint8_t)(all_combining ? 1u : 0u);
        }
    }
    for (index = 0u; index < info.glyph_count; ++index) {
        glyph_new_index[index] = QW_COMPLEX_NO_INDEX;
        old_glyph_group[index] = -1;
    }

    /* ---- 2. cluster grouping (paint/source order) ----------------------- */
    index = 0u;
    while (index < info.source_count) {
        uint32_t first = index;
        uint32_t last;
        int32_t span = span_of_source[first];
        if (span >= 0) {
            uint32_t next = first + 1u;
            while (next < info.source_count &&
                   span_of_source[next] == span) {
                next++;
            }
            last = next;
        } else {
            uint32_t next = first + 1u;
            while (next < info.source_count) {
                const QwPdfLayoutSourceChar *prev =
                    qw_pdf_layout_source(base, next - 1u);
                const QwPdfLayoutSourceChar *cur =
                    qw_pdf_layout_source(base, next);
                if (span_of_source[next] >= 0 ||
                    !source_is_combining[next] || source_is_blank[next] ||
                    source_is_blank[next - 1u] || prev->scope != cur->scope) {
                    break;
                }
                next++;
            }
            last = next;
        }
        if (!complex_fill_group(arena, base, &info, &spans, source_is_blank,
                                source_is_combining, span_of_source, first,
                                last - first, &groups[group_count],
                                &next_glyph, glyph_new_index,
                                old_glyph_group, group_count, error)) {
            return (int)QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        group_count++;
        index = last;
    }

    /* ---- 3. reading order, direction and RTL flags ---------------------- */
    for (index = 0u; index < group_count; ++index) {
        memset(&order[index], 0, sizeof(order[index]));
        order[index].scalars = groups[index].scalars;
        order[index].scalar_count = groups[index].scalar_count;
        order[index].origin = groups[index].origin;
        order[index].baseline = groups[index].baseline;
        order[index].advance = groups[index].advance;
        order[index].up = groups[index].up;
        order[index].is_whitespace = groups[index].is_whitespace;
    }
    if (!qw_pdf_complex_order_runs(arena, report, order, (size_t)group_count,
                                   logical_order, directions, rtl_flags,
                                   error)) {
        return complex_fail(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                            QW_PDF_COMPLEX_ERROR_OUT_OF_MEMORY,
                            "cannot allocate bidi workspace");
    }
    for (index = 0u; index < group_count; ++index) {
        groups[logical_order[index]].logical_index = index;
        groups[index].direction = directions[index];
        if (rtl_flags[index] != 0u) {
            groups[index].flags |= QW_PDF_LAYOUT_CLUSTER_FLAG_RTL;
        }
    }

    /* ---- 4. emit the refined snapshot through the public K1 builder ----- */
    page_info = *base_page_info;
    page_info.struct_size = sizeof(page_info);
    qw_error_clear(&local_error);
    status = qw_pdf_layout_builder_create(&page_info, NULL, &builder,
                                          &local_error);
    if (status != QW_STATUS_OK) {
        if (error != NULL) {
            *error = local_error;
        }
        return (int)status;
    }
    for (index = 0u; index < info.scope_count; ++index) {
        const QwPdfLayoutScope *scope = qw_pdf_layout_scope(base, index);
        if (scope == NULL || !complex_emit_scope(builder, base, scope,
                                                 &local_error)) {
            goto emit_failed;
        }
    }
    for (index = 0u; index < info.font_count; ++index) {
        const QwPdfLayoutFont *font = qw_pdf_layout_font(base, index);
        if (font == NULL || !complex_emit_font(builder, base, font,
                                               &local_error)) {
            goto emit_failed;
        }
    }
    for (index = 0u; index < info.source_count; ++index) {
        const QwPdfLayoutSourceChar *src =
            qw_pdf_layout_source(base, index);
        QwPdfLayoutSourceDesc desc;
        const uint32_t *u;
        memset(&desc, 0, sizeof(desc));
        desc.offset = src->offset;
        desc.scope = src->scope;
        desc.font = src->font;
        desc.cid = src->cid;
        desc.flags = src->flags;
        desc.span = src->span;
        desc.byte_length = src->byte_length;
        memcpy(desc.code_bytes, src->code_bytes, sizeof(desc.code_bytes));
        desc.mapping_source = src->mapping_source;
        desc.confidence = src->confidence;
        u = src->unicode_count > 0u
                ? qw_pdf_layout_unicode(base, src->unicode_offset,
                                        src->unicode_count)
                : NULL;
        desc.unicode = u;
        desc.unicode_count = src->unicode_count;
        desc.cluster = QW_PDF_LAYOUT_NO_CLUSTER;
        if (span_of_source[index] >= 0) {
            desc.flags |= QW_PDF_LAYOUT_SOURCE_FLAG_ACTUAL_TEXT;
        }
        if (src->glyph_count > 0u) {
            uint32_t new_index = glyph_new_index[src->glyph_first];
            if (new_index == QW_COMPLEX_NO_INDEX) {
                desc.glyph_first = 0u;
                desc.glyph_count = 0u;
                desc.flags |= QW_PDF_LAYOUT_SOURCE_FLAG_GLYPHLESS;
            } else {
                desc.glyph_first = new_index;
                desc.glyph_count = src->glyph_count;
            }
        }
        qw_error_clear(&local_error);
        if (qw_pdf_layout_builder_add_source(builder, &desc, NULL,
                                             &local_error) != QW_STATUS_OK) {
            goto emit_failed;
        }
    }
    for (index = 0u; index < info.glyph_count; ++index) {
        const QwPdfLayoutGlyph *glyph = qw_pdf_layout_glyph(base, index);
        QwPdfLayoutGlyphDesc desc;
        int32_t group;
        if (glyph_new_index[index] == QW_COMPLEX_NO_INDEX || glyph == NULL) {
            continue;
        }
        group = old_glyph_group[index];
        memset(&desc, 0, sizeof(desc));
        desc.matrix = glyph->matrix;
        desc.origin = glyph->origin;
        desc.baseline = glyph->baseline;
        desc.advance = glyph->advance;
        desc.selection_quad = glyph->selection_quad;
        desc.ink_bounds = glyph->ink_bounds;
        desc.font = glyph->font;
        desc.gid = glyph->gid;
        desc.source_first = glyph->source_first;
        desc.source_count = glyph->source_count;
        desc.flags = glyph->flags;
        desc.ink_flags = glyph->ink_flags;
        desc.mapping_source = glyph->mapping_source;
        desc.confidence = glyph->confidence;
        desc.visibility = glyph->visibility;
        desc.writing_mode = QW_PDF_LAYOUT_WRITING_HORIZONTAL;
        desc.direction =
            group >= 0 ? groups[group].direction
                       : QW_PDF_LAYOUT_DIRECTION_LTR;
        desc.unicode = glyph->unicode_count > 0u
                           ? qw_pdf_layout_unicode(base,
                                                   glyph->unicode_offset,
                                                   glyph->unicode_count)
                           : NULL;
        desc.unicode_count = glyph->unicode_count;
        desc.cluster = QW_PDF_LAYOUT_NO_CLUSTER;
        desc.logical_index = QW_PDF_LAYOUT_NO_INDEX;
        desc.paint_index = QW_PDF_LAYOUT_NO_INDEX;
        if (group >= 0) {
            if (source_is_combining[glyph->source_first] != 0u) {
                desc.flags |= QW_PDF_LAYOUT_GLYPH_FLAG_COMBINING;
            }
            if (groups[group].is_ligature) {
                desc.flags |= QW_PDF_LAYOUT_GLYPH_FLAG_LIGATURE;
            }
        }
        qw_error_clear(&local_error);
        if (qw_pdf_layout_builder_add_glyph(builder, &desc, NULL,
                                            &local_error) != QW_STATUS_OK) {
            goto emit_failed;
        }
    }
    for (index = 0u; index < group_count; ++index) {
        const ComplexGroup *group = &groups[index];
        QwPdfLayoutClusterDesc desc;
        memset(&desc, 0, sizeof(desc));
        desc.selection_quad = group->selection_quad;
        desc.ink_bounds = group->ink_bounds;
        desc.origin = group->origin;
        desc.baseline = group->baseline;
        desc.advance = group->advance;
        desc.logical_index = group->logical_index;
        desc.paint_index = QW_PDF_LAYOUT_NO_INDEX;
        desc.source_first = group->source_first;
        desc.source_count = group->source_count;
        desc.glyph_first = group->glyph_count > 0u ? group->glyph_first : 0u;
        desc.glyph_count = group->glyph_count;
        desc.flags = group->flags;
        desc.ink_flags = group->ink_flags;
        desc.visibility = group->visibility;
        desc.writing_mode = QW_PDF_LAYOUT_WRITING_HORIZONTAL;
        desc.direction = group->direction;
        desc.mapping_source = group->mapping_source;
        desc.confidence = group->confidence;
        desc.unicode = group->scalar_count > 0u ? group->scalars : NULL;
        desc.unicode_count = group->scalar_count;
        qw_error_clear(&local_error);
        if (qw_pdf_layout_builder_add_cluster(builder, &desc, NULL,
                                              &local_error) != QW_STATUS_OK) {
            goto emit_failed;
        }
    }
    qw_error_clear(&local_error);
    status = qw_pdf_layout_builder_finish(builder, &snapshot, &local_error);
    qw_pdf_layout_builder_destroy(builder);
    if (status != QW_STATUS_OK) {
        if (error != NULL) {
            *error = local_error;
        }
        return (int)status;
    }
    *out_snapshot = snapshot;
    return (int)QW_STATUS_OK;

emit_failed:
    qw_pdf_layout_builder_destroy(builder);
    if (error != NULL) {
        *error = local_error;
    }
    return (int)local_error.status;
}

int qw_pdf_complex_layout_build_page(
    QwPdfDocument *document, const QwPdfPage *page, QwArena *arena,
    const QwPdfLayoutBuildOptions *base_options,
    const QwPdfComplexOptions *options, QwReport *report,
    QwPdfLayoutSnapshot **out_snapshot, QwError *error) {
    QwPdfLayoutSnapshot *base = NULL;
    QwStatus status;
    if (out_snapshot == NULL) {
        return complex_fail(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                            QW_PDF_COMPLEX_ERROR_INVALID_ARGUMENT,
                            "missing snapshot output");
    }
    *out_snapshot = NULL;
    if (document == NULL || page == NULL || arena == NULL ||
        !complex_options_valid(options)) {
        return complex_fail(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                            QW_PDF_COMPLEX_ERROR_INVALID_ARGUMENT,
                            "document, page, arena and valid options are "
                            "required");
    }
    status = qw_pdf_layout_build_page(document, page, arena, base_options,
                                      report, &base, error);
    if (status != QW_STATUS_OK) {
        return (int)status;
    }
    status = qw_pdf_complex_layout_refine(base, document, page, arena,
                                          options, report, out_snapshot,
                                          error);
    qw_pdf_layout_snapshot_destroy(&base);
    return (int)status;
}
