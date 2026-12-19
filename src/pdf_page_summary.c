/*
 * T13 duplicate/overlay detection and page-class summary.
 *
 * Duplicates are identified by content AND geometry: clusters with equal
 * effective text, nearly identical origin, overlapping quad boxes and a
 * compatible baseline direction. Same text at different positions is not a
 * duplicate. Nothing is removed: groups only label members and drive the
 * page-level double-layer / visible-overlap flags and counters.
 */

#include "pdf_page_analysis_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------- text utils --- */

static size_t t13_utf8_size(uint32_t cp) {
    if (cp < 0x80u) return 1u;
    if (cp < 0x800u) return 2u;
    if (cp < 0x10000u) return 3u;
    return 4u;
}

static size_t t13_utf8_write(char *out, uint32_t cp) {
    if (cp < 0x80u) {
        out[0] = (char)cp;
        return 1u;
    }
    if (cp < 0x800u) {
        out[0] = (char)(0xC0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3Fu));
        return 2u;
    }
    if (cp < 0x10000u) {
        out[0] = (char)(0xE0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (cp & 0x3Fu));
        return 3u;
    }
    out[0] = (char)(0xF0u | (cp >> 18));
    out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
    out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
    out[3] = (char)(0x80u | (cp & 0x3Fu));
    return 4u;
}

static int t13_utf8_valid_scalar(uint32_t cp) {
    return cp <= 0x10FFFFu && !(cp >= 0xD800u && cp <= 0xDFFFu);
}

/* Effective text of a cluster: the /ActualText replacement when one applies
 * (the copy stream uses it too), otherwise the K1 Unicode scalars. Returns an
 * arena-owned UTF-8 string ("" when the cluster has no text). */
static char *t13_cluster_effective_text(const QwPdfPageAnalysis *result,
                                        const QwPdfLayoutSnapshot *layout,
                                        const QwPdfLayoutCluster *cluster,
                                        size_t cluster_index, QwArena *arena) {
    const QwPdfActualTextSpan *span = NULL;
    const uint32_t *unicode = NULL;
    size_t size = 0u;
    char *out;
    size_t position = 0u;
    uint32_t index;

    if (cluster_index < result->cluster_count) {
        uint32_t actual = result->clusters[cluster_index].actual_text_span;
        if (actual > 0u && actual <= result->actual_count) {
            span = &result->actual[actual - 1u];
        }
    }
    if (span != NULL) {
        size = strlen(span->text);
        out = (char *)qw_arena_alloc(arena, size + 1u, 1u);
        if (out == NULL) {
            return NULL;
        }
        memcpy(out, span->text, size + 1u);
        return out;
    }
    if (cluster->unicode_count == 0u) {
        out = (char *)qw_arena_alloc(arena, 1u, 1u);
        if (out != NULL) {
            out[0] = '\0';
        }
        return out;
    }
    unicode = qw_pdf_layout_unicode(layout, cluster->unicode_offset,
                                    cluster->unicode_count);
    if (unicode == NULL) {
        out = (char *)qw_arena_alloc(arena, 1u, 1u);
        if (out != NULL) {
            out[0] = '\0';
        }
        return out;
    }
    for (index = 0u; index < cluster->unicode_count; ++index) {
        if (t13_utf8_valid_scalar(unicode[index])) {
            size += t13_utf8_size(unicode[index]);
        }
    }
    out = (char *)qw_arena_alloc(arena, size + 1u, 1u);
    if (out == NULL) {
        return NULL;
    }
    for (index = 0u; index < cluster->unicode_count; ++index) {
        if (t13_utf8_valid_scalar(unicode[index])) {
            position += t13_utf8_write(out + position, unicode[index]);
        }
    }
    out[position] = '\0';
    return out;
}

/* ------------------------------------------------------------ duplicates --- */

typedef struct T13DupItem {
    uint32_t cluster;
    const char *text;
    QwPdfLayoutPoint origin;
    QwPdfLayoutRect bounds;
    QwPdfLayoutVector baseline;
    uint32_t visibility;
    uint32_t parent;
} T13DupItem;

static uint32_t t13_dup_find(T13DupItem *items, uint32_t index) {
    while (items[index].parent != index) {
        items[index].parent = items[items[index].parent].parent;
        index = items[index].parent;
    }
    return index;
}

static void t13_dup_union(T13DupItem *items, uint32_t a, uint32_t b) {
    uint32_t ra = t13_dup_find(items, a);
    uint32_t rb = t13_dup_find(items, b);
    if (ra != rb) {
        if (ra < rb) {
            items[rb].parent = ra;
        } else {
            items[ra].parent = rb;
        }
    }
}

static int t13_same_place(const T13DupItem *a, const T13DupItem *b) {
    double dx = a->origin.x - b->origin.x;
    double dy = a->origin.y - b->origin.y;
    double dot;
    double norm_a;
    double norm_b;
    double overlap;

    if (hypot(dx, dy) > T13_DUP_ORIGIN_PT) {
        return 0;
    }
    norm_a = hypot(a->baseline.dx, a->baseline.dy);
    norm_b = hypot(b->baseline.dx, b->baseline.dy);
    if (norm_a > T13_GEO_EPS && norm_b > T13_GEO_EPS) {
        dot = (a->baseline.dx * b->baseline.dx +
               a->baseline.dy * b->baseline.dy) /
              (norm_a * norm_b);
        if (dot < 0.9) {
            return 0;
        }
    }
    overlap = t13_rect_intersection_area(&a->bounds, &b->bounds);
    return overlap > 0.0;
}

int t13_detect_duplicates(QwPdfPageAnalysis *result, const T13Scan *scan,
                          QwArena *arena, QwError *error) {
    const QwPdfLayoutSnapshot *layout = result->layout;
    T13DupItem *items;
    uint32_t *root_group;
    size_t index;
    size_t count = 0u;
    uint32_t group_id = 0u;

    (void)scan;
    if (result->cluster_count == 0u || layout == NULL) {
        return QW_STATUS_OK;
    }
    items = (T13DupItem *)qw_arena_zalloc(
        arena, result->cluster_count * sizeof(*items), 8u);
    if (items == NULL) {
        if (error != NULL) {
            qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                         QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                         "cannot allocate duplicate detection records");
        }
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    for (index = 0u; index < result->cluster_count; ++index) {
        const QwPdfLayoutCluster *cluster =
            qw_pdf_layout_cluster(layout, (uint32_t)index);
        const QwPdfClusterAnalysis *record = &result->clusters[index];
        char *text;

        if (cluster == NULL) {
            continue;
        }
        if (record->visibility == QW_PDF_ANALYSIS_VISIBILITY_BLANK) {
            continue;
        }
        text = t13_cluster_effective_text(result, layout, cluster, index,
                                          arena);
        if (text == NULL) {
            if (error != NULL) {
                qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                             QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                             "cannot extract cluster text for duplicate "
                             "detection");
            }
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        if (text[0] == '\0') {
            continue;
        }
        items[count].cluster = (uint32_t)index;
        items[count].text = text;
        items[count].origin = cluster->origin;
        items[count].baseline = cluster->baseline;
        t13_quad_bounds(&cluster->selection_quad, &items[count].bounds);
        items[count].visibility = (uint32_t)record->visibility;
        items[count].parent = (uint32_t)count;
        count++;
    }
    if (count < 2u) {
        return QW_STATUS_OK;
    }

    /* Pairwise union-find. */
    for (index = 0u; index < count; ++index) {
        size_t other;
        for (other = index + 1u; other < count; ++other) {
            if (strcmp(items[index].text, items[other].text) != 0) {
                continue;
            }
            if (!t13_same_place(&items[index], &items[other])) {
                continue;
            }
            t13_dup_union(items, (uint32_t)index, (uint32_t)other);
        }
    }

    root_group = (uint32_t *)qw_arena_zalloc(
        arena, count * sizeof(*root_group), 8u);
    if (root_group == NULL) {
        if (error != NULL) {
            qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                         QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                         "cannot allocate duplicate groups");
        }
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    for (index = 0u; index < count; ++index) {
        root_group[index] = 0u;
    }
    /* Assign group ids in increasing first-cluster order. */
    for (index = 0u; index < count; ++index) {
        uint32_t root = t13_dup_find(items, (uint32_t)index);
        size_t probe;
        uint32_t members = 0u;
        uint32_t visible = 0u;
        uint32_t hidden = 0u;
        uint32_t first_cluster;
        uint32_t last_cluster;
        QwPdfLayoutRect envelope;
        QwPdfDuplicateGroup group;
        uint32_t kind;

        if (root_group[root] != 0u) {
            continue;
        }
        first_cluster = 0xFFFFFFFFu;
        last_cluster = 0u;
        envelope.x0 = envelope.y0 = 0.0;
        envelope.x1 = envelope.y1 = 0.0;
        for (probe = 0u; probe < count; ++probe) {
            uint32_t probe_root;
            if (t13_dup_find(items, (uint32_t)probe) != root) {
                continue;
            }
            probe_root = items[probe].cluster;
            if (members == 0u) {
                envelope = items[probe].bounds;
            } else {
                if (items[probe].bounds.x0 < envelope.x0)
                    envelope.x0 = items[probe].bounds.x0;
                if (items[probe].bounds.y0 < envelope.y0)
                    envelope.y0 = items[probe].bounds.y0;
                if (items[probe].bounds.x1 > envelope.x1)
                    envelope.x1 = items[probe].bounds.x1;
                if (items[probe].bounds.y1 > envelope.y1)
                    envelope.y1 = items[probe].bounds.y1;
            }
            if (probe_root < first_cluster) first_cluster = probe_root;
            if (probe_root > last_cluster) last_cluster = probe_root;
            if (items[probe].visibility ==
                QW_PDF_ANALYSIS_VISIBILITY_VISIBLE) {
                visible++;
            } else if (items[probe].visibility ==
                       QW_PDF_ANALYSIS_VISIBILITY_HIDDEN) {
                hidden++;
            }
            members++;
        }
        if (members < 2u) {
            continue;
        }
        if (visible > 0u && hidden > 0u) {
            kind = QW_PDF_DUPLICATE_HIDDEN_PAIR;
        } else if (visible > 0u) {
            kind = QW_PDF_DUPLICATE_VISIBLE_OVERLAP;
        } else if (hidden > 0u) {
            kind = QW_PDF_DUPLICATE_HIDDEN_ONLY;
        } else {
            continue; /* only unknown members: no duplicate claim */
        }
        group_id++;
        root_group[root] = group_id;
        memset(&group, 0, sizeof(group));
        group.group_id = group_id;
        group.kind = kind;
        group.member_count = members;
        group.visible_count = visible;
        group.hidden_count = hidden;
        group.first_cluster = first_cluster;
        group.last_cluster = last_cluster;
        group.bbox = envelope;
        group.text = items[index].text;
        {
            int status = t13_result_add_group(result, &group);
            if (status != QW_STATUS_OK) {
                if (error != NULL) {
                    qw_error_set(error, status,
                                 status == QW_STATUS_ERR_RESOURCE_LIMIT
                                     ? QW_PDF_PAGE_ANALYSIS_ERROR_LIMIT
                                     : QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                                 status == QW_STATUS_ERR_RESOURCE_LIMIT
                                     ? "too many duplicate groups for one page"
                                     : "cannot append duplicate group");
                }
                return status;
            }
        }
        for (probe = 0u; probe < count; ++probe) {
            uint32_t cluster;
            if (t13_dup_find(items, (uint32_t)probe) != root) {
                continue;
            }
            cluster = items[probe].cluster;
            result->clusters[cluster].duplicate_group = group_id;
            result->clusters[cluster].duplicate_kind = kind;
            result->clusters[cluster].cluster_flags |=
                QW_PDF_CLUSTER_FLAG_DUPLICATE_MEMBER;
        }
    }
    return QW_STATUS_OK;
}

/* --------------------------------------------------------------- summary --- */

static void t13_view_rect(const QwPdfPageAnalysis *result, QwPdfLayoutRect *out,
                          int *valid) {
    *valid = 0;
    out->x0 = out->y0 = out->x1 = out->y1 = 0.0;
    if (!result->media_valid) {
        return;
    }
    *out = result->media_box;
    if (t13_rect_valid(&result->crop_box)) {
        if (result->crop_box.x0 > out->x0) out->x0 = result->crop_box.x0;
        if (result->crop_box.y0 > out->y0) out->y0 = result->crop_box.y0;
        if (result->crop_box.x1 < out->x1) out->x1 = result->crop_box.x1;
        if (result->crop_box.y1 < out->y1) out->y1 = result->crop_box.y1;
    }
    *valid = t13_rect_valid(out);
}

int t13_build_summary(QwPdfPageAnalysis *result, const T13Scan *scan,
                      QwArena *arena, QwError *error) {
    QwPdfPageAnalysisInfo *info = &result->info;
    QwPdfLayoutRect view;
    int view_valid = 0;
    uint32_t visible_images = 0u;
    uint32_t hidden_images = 0u;
    uint32_t covering = 0u;
    double max_coverage = 0.0;
    size_t index;
    int heuristic = 0;
    int ocr_clusters = 0;
    int double_layer = 0;
    int visible_overlap = 0;
    int hidden_duplicate = 0;
    int has_artifact = 0;
    int has_type3 = 0;
    int has_unmapped = 0;
    int has_transparent = 0;
    int has_out_of_page = 0;
    int has_outside_crop = 0;
    int has_clipped = 0;
    int has_tiny_or_zero = 0;
    int has_covered = 0;
    int has_closed_layer = 0;
    int has_bg_text = 0;
    int color_unknown_present = 0;
    QwPdfSemanticInfo semantic_info;
    uint32_t real_images = 0u;
    QwPdfPageClass page_class;
    QwPdfPageClassConfidence confidence;
    uint32_t old_page_index;
    uint32_t old_page_count;
    uint32_t old_flags2;

    (void)arena;
    (void)error;
    memset(&semantic_info, 0, sizeof(semantic_info));
    if (result->semantic != NULL) {
        (void)qw_pdf_semantic_result_info(result->semantic, &semantic_info);
        real_images = semantic_info.image_count;
    }

    t13_view_rect(result, &view, &view_valid);
    for (index = 0u; index < scan->image_count; ++index) {
        const T13ImagePaint *image = &scan->images[index];
        double coverage = 0.0;
        if (!image->visible || image->alpha <= 0.0) {
            hidden_images++;
            continue;
        }
        visible_images++;
        if (view_valid && result->view_area > T13_GEO_EPS) {
            coverage = t13_quad_rect_area(
                           &(QwPdfLayoutQuad){
                               .corner = {{image->bbox.x0, image->bbox.y0},
                                          {image->bbox.x1, image->bbox.y0},
                                          {image->bbox.x1, image->bbox.y1},
                                          {image->bbox.x0, image->bbox.y1}}},
                           &view) /
                       result->view_area;
        }
        if (coverage > max_coverage) {
            max_coverage = coverage;
        }
        if (coverage >= T13_SCAN_COVERAGE) {
            covering++;
        }
    }
    (void)hidden_images;

    old_page_index = result->info.page_index;
    old_page_count = result->info.page_count;
    old_flags2 = result->info.flags2;
    memset(&result->info, 0, sizeof(result->info));
    info->struct_size = sizeof(*info);
    info->model_version_major = QW_PDF_PAGE_ANALYSIS_MODEL_VERSION_MAJOR;
    info->model_version_minor = QW_PDF_PAGE_ANALYSIS_MODEL_VERSION_MINOR;
    info->model_version_patch = QW_PDF_PAGE_ANALYSIS_MODEL_VERSION_PATCH;
    info->abi_version = QW_PDF_PAGE_ANALYSIS_ABI_VERSION;
    info->page_index = old_page_index;
    info->page_count = old_page_count;
    info->flags2 = old_flags2;
    info->cluster_count = (uint32_t)result->cluster_count;
    info->actual_text_span_count = (uint32_t)result->actual_count;
    info->marked_content_count = scan->marked_content_count;
    info->mcid_count = (uint32_t)result->mcid_count;
    info->struct_element_count = (uint32_t)result->element_count;
    info->conflict_count = (uint32_t)result->conflict_count;
    info->duplicate_group_count = (uint32_t)result->group_count;
    info->diagnostic_count = (uint32_t)result->diagnostic_count;
    info->image_count = real_images;
    info->page_covering_image_count = covering;
    info->page_image_coverage = max_coverage;

    for (index = 0u; index < result->cluster_count; ++index) {
        const QwPdfClusterAnalysis *cluster = &result->clusters[index];
        int ocr = cluster->copy_class == QW_PDF_COPY_CLASS_OCR;
        int visible =
            cluster->visibility == QW_PDF_ANALYSIS_VISIBILITY_VISIBLE;
        int hidden =
            cluster->visibility == QW_PDF_ANALYSIS_VISIBILITY_HIDDEN;
        int unknown =
            cluster->visibility == QW_PDF_ANALYSIS_VISIBILITY_UNKNOWN;
        uint32_t reasons = cluster->visibility_reasons;

        if (visible) info->visible_cluster_count++;
        if (hidden) info->hidden_cluster_count++;
        if (unknown) info->unknown_cluster_count++;
        if (cluster->visibility == QW_PDF_ANALYSIS_VISIBILITY_BLANK) {
            info->blank_cluster_count++;
        }
        if (cluster->cluster_flags & QW_PDF_CLUSTER_FLAG_UNMAPPED) {
            info->unmapped_cluster_count++;
            has_unmapped = 1;
        }
        if (cluster->cluster_flags & QW_PDF_CLUSTER_FLAG_GLYPHLESS) {
            info->glyphless_cluster_count++;
        }
        if (cluster->cluster_flags & QW_PDF_CLUSTER_FLAG_TYPE3) {
            info->type3_cluster_count++;
            has_type3 = 1;
        }
        if (cluster->cluster_flags & QW_PDF_CLUSTER_FLAG_ARTIFACT) {
            has_artifact = 1;
        }
        if (cluster->cluster_flags & QW_PDF_CLUSTER_FLAG_COLOR_UNKNOWN) {
            color_unknown_present = 1;
        }
        if (reasons & QW_PDF_HIDDEN_REASON_RENDER_MODE) {
            info->tr_hidden_cluster_count++;
        }
        if (reasons & QW_PDF_HIDDEN_REASON_PAINT_MATCHES_BACKGROUND) {
            info->color_hidden_cluster_count++;
            has_bg_text = 1;
        }
        if (reasons & QW_PDF_HIDDEN_REASON_ALPHA_ZERO) {
            info->alpha_hidden_cluster_count++;
        }
        if (reasons & (QW_PDF_HIDDEN_REASON_OUT_OF_PAGE |
                       QW_PDF_HIDDEN_REASON_OUTSIDE_CROP_BOX |
                       QW_PDF_HIDDEN_REASON_CLIPPED_OUT)) {
            info->geometry_hidden_cluster_count++;
        }
        if (reasons & QW_PDF_HIDDEN_REASON_LAYER_OFF) {
            info->layer_hidden_cluster_count++;
            has_closed_layer = 1;
        }
        if (reasons & QW_PDF_HIDDEN_REASON_COVERED) {
            info->covered_hidden_cluster_count++;
            has_covered = 1;
        }
        if (reasons & (QW_PDF_HIDDEN_REASON_ZERO_SIZE |
                       QW_PDF_HIDDEN_REASON_TINY_SIZE)) {
            info->tiny_or_zero_cluster_count++;
            has_tiny_or_zero = 1;
        }
        if (reasons & QW_PDF_HIDDEN_REASON_OUT_OF_PAGE) {
            has_out_of_page = 1;
        }
        if (reasons & QW_PDF_HIDDEN_REASON_OUTSIDE_CROP_BOX) {
            has_outside_crop = 1;
        }
        if (reasons & QW_PDF_HIDDEN_REASON_CLIPPED_OUT) {
            has_clipped = 1;
        }
        if (cluster->hidden_certainty == QW_PDF_ANALYSIS_CERTAINTY_LIKELY) {
            heuristic = 1;
        }
        if (cluster->fill_alpha < 1.0 - 1e-6 ||
            cluster->stroke_alpha < 1.0 - 1e-6) {
            has_transparent = 1;
        }
        if (ocr) {
            ocr_clusters++;
        }
    }
    for (index = 0u; index < result->group_count; ++index) {
        const QwPdfDuplicateGroup *group = &result->groups[index];
        if (group->kind == QW_PDF_DUPLICATE_HIDDEN_PAIR) {
            double_layer = 1;
            hidden_duplicate = 1;
            info->hidden_duplicate_cluster_count += group->member_count;
        } else if (group->kind == QW_PDF_DUPLICATE_HIDDEN_ONLY) {
            hidden_duplicate = 1;
            info->hidden_duplicate_cluster_count += group->member_count;
        } else if (group->kind == QW_PDF_DUPLICATE_VISIBLE_OVERLAP) {
            visible_overlap = 1;
            info->visible_overlap_cluster_count += group->member_count;
        }
    }

    /* Page class. */
    if (info->visible_cluster_count > 0u) {
        page_class = visible_images > 0u ? QW_PDF_PAGE_CLASS_VISIBLE_TEXT_AND_IMAGE
                                         : QW_PDF_PAGE_CLASS_VISIBLE_TEXT_ONLY;
    } else if (info->hidden_cluster_count > 0u) {
        page_class = visible_images > 0u ? QW_PDF_PAGE_CLASS_HIDDEN_TEXT_AND_IMAGE
                                         : QW_PDF_PAGE_CLASS_HIDDEN_TEXT_ONLY;
    } else if (info->unknown_cluster_count > 0u) {
        page_class = QW_PDF_PAGE_CLASS_UNRECOGNIZED;
    } else if (visible_images > 0u) {
        page_class = QW_PDF_PAGE_CLASS_IMAGE_ONLY;
    } else if (scan->vector_paint) {
        page_class = QW_PDF_PAGE_CLASS_VECTOR_ONLY;
    } else if (info->blank_cluster_count > 0u) {
        page_class = QW_PDF_PAGE_CLASS_WHITESPACE_TEXT_ONLY;
    } else {
        page_class = QW_PDF_PAGE_CLASS_EMPTY;
    }
    info->page_class = page_class;

    if ((old_flags2 & QW_PDF_PAGE_FLAG2_ANALYSIS_INCOMPLETE) != 0u ||
        page_class == QW_PDF_PAGE_CLASS_UNRECOGNIZED) {
        confidence = QW_PDF_PAGE_CONFIDENCE_LOW;
    } else if (heuristic || info->unknown_cluster_count > 0u ||
               color_unknown_present) {
        confidence = QW_PDF_PAGE_CONFIDENCE_MEDIUM;
    } else {
        confidence = QW_PDF_PAGE_CONFIDENCE_HIGH;
    }
    info->confidence = confidence;
    if (heuristic) {
        info->flags2 |= QW_PDF_PAGE_FLAG2_CLASS_HEURISTIC;
    }

    /* Evidence flags. */
    if (result->cluster_count > 0u) {
        info->flags |= QW_PDF_PAGE_FLAG_HAS_TEXT_LAYER;
    }
    if (info->visible_cluster_count > 0u) {
        info->flags |= QW_PDF_PAGE_FLAG_HAS_VISIBLE_TEXT;
    }
    if (info->hidden_cluster_count > 0u) {
        info->flags |= QW_PDF_PAGE_FLAG_HAS_HIDDEN_TEXT;
    }
    if (info->unknown_cluster_count > 0u) {
        info->flags |= QW_PDF_PAGE_FLAG_HAS_UNKNOWN_TEXT;
    }
    if (real_images > 0u) {
        info->flags |= QW_PDF_PAGE_FLAG_HAS_REAL_IMAGES;
    }
    if (covering > 0u) {
        info->flags |= QW_PDF_PAGE_FLAG_HAS_PAGE_COVERING_IMAGE |
                       QW_PDF_PAGE_FLAG_SCAN_CANDIDATE;
    }
    if (ocr_clusters > 0) {
        info->flags |= QW_PDF_PAGE_FLAG_HIDDEN_OCR_LAYER;
    }
    if (double_layer) {
        info->flags |= QW_PDF_PAGE_FLAG_DOUBLE_TEXT_LAYER;
    }
    if (visible_overlap) {
        info->flags |= QW_PDF_PAGE_FLAG_HAS_VISIBLE_OVERLAP;
    }
    if (hidden_duplicate) {
        info->flags |= QW_PDF_PAGE_FLAG_HAS_HIDDEN_DUPLICATE_GROUP;
    }
    if (info->blank_cluster_count > 0u) {
        info->flags |= QW_PDF_PAGE_FLAG_HAS_BLANK_TEXT;
    }
    if (result->actual_count > 0u) {
        info->flags |= QW_PDF_PAGE_FLAG_HAS_ACTUAL_TEXT;
    }
    if (scan->marked_content_count > 0u) {
        info->flags |= QW_PDF_PAGE_FLAG_HAS_MARKED_CONTENT;
    }
    if (result->structure_tree) {
        info->flags |= QW_PDF_PAGE_FLAG_HAS_STRUCTURE_TREE;
    }
    if (result->page_tagged) {
        info->flags |= QW_PDF_PAGE_FLAG_PAGE_TAGGED;
    } else {
        info->flags |= QW_PDF_PAGE_FLAG_UNTAGGED;
    }
    if (result->structure_tree && result->page_tagged &&
        result->conflict_count == 0u && !result->structure_truncated) {
        info->flags |= QW_PDF_PAGE_FLAG_STRUCTURE_VALID;
    }
    if (result->conflict_count > 0u) {
        info->flags |= QW_PDF_PAGE_FLAG_STRUCTURE_CONFLICT;
    }
    if (has_artifact) {
        info->flags |= QW_PDF_PAGE_FLAG_HAS_ARTIFACTS;
    }
    if (has_closed_layer) {
        info->flags |= QW_PDF_PAGE_FLAG_HAS_CLOSED_LAYER_TEXT;
    }
    if (has_bg_text) {
        info->flags |= QW_PDF_PAGE_FLAG_HAS_WHITE_OR_BG_TEXT;
    }
    if (has_out_of_page) {
        info->flags |= QW_PDF_PAGE_FLAG_HAS_OUT_OF_PAGE_TEXT;
    }
    if (has_outside_crop) {
        info->flags |= QW_PDF_PAGE_FLAG_HAS_OUTSIDE_CROP_TEXT;
    }
    if (has_clipped) {
        info->flags |= QW_PDF_PAGE_FLAG_HAS_CLIPPED_TEXT;
    }
    if (has_tiny_or_zero) {
        info->flags |= QW_PDF_PAGE_FLAG_HAS_TINY_OR_ZERO_SIZE_TEXT;
    }
    if (has_transparent) {
        info->flags |= QW_PDF_PAGE_FLAG_HAS_TRANSPARENT_TEXT;
    }
    if (has_covered) {
        info->flags |= QW_PDF_PAGE_FLAG_HAS_COVERED_TEXT;
    }
    if (has_type3) {
        info->flags |= QW_PDF_PAGE_FLAG_HAS_TYPE3_TEXT;
    }
    if (has_unmapped) {
        info->flags |= QW_PDF_PAGE_FLAG_HAS_UNMAPPED_TEXT;
    }
    if (scan->vector_paint) {
        info->flags |= QW_PDF_PAGE_FLAG_HAS_VECTOR_PAINT;
    }
    if (result->structure_truncated) {
        info->flags2 |= QW_PDF_PAGE_FLAG2_STRUCTURE_TRUNCATED;
    }
    if (color_unknown_present) {
        info->flags2 |= QW_PDF_PAGE_FLAG2_COLOR_UNKNOWN_PRESENT;
    }

    /* Text byte counts come from the precomputed copy masks. */
    info->visible_text_bytes = (uint32_t)result->copy_bytes[QW_PDF_COPY_MASK_VISIBLE];
    info->hidden_text_bytes = (uint32_t)result->copy_bytes[QW_PDF_COPY_MASK_HIDDEN];
    info->ocr_text_bytes = (uint32_t)result->copy_bytes[QW_PDF_COPY_MASK_OCR];
    info->unknown_text_bytes = (uint32_t)result->copy_bytes[QW_PDF_COPY_MASK_UNKNOWN];
    info->searchable_text_bytes =
        (uint32_t)result->copy_bytes[QW_PDF_COPY_MASK_SEARCHABLE];
    info->all_text_bytes = (uint32_t)result->copy_bytes[0x1Fu];
    return QW_STATUS_OK;
}
