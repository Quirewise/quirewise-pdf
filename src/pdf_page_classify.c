/*
 * T13 per-cluster visibility classification and MCID table finalisation.
 *
 * The K1 snapshot remains the owner of text, geometry and the base visibility
 * (Tr 3/7 -> INVISIBLE, unresolved font -> UNKNOWN, whitespace -> BLANK). This
 * module refines it with the paint state recorded by pdf_page_scan.c:
 *   - text render mode and the active fill/stroke channels;
 *   - fill/stroke alpha (all active channels alpha 0 -> hidden);
 *   - fill/stroke colours against the detected background (white by default;
 *     unknown under an image or a translucent fill);
 *   - MediaBox / CropBox / clipping geometry;
 *   - hidden optional-content layers;
 *   - later opaque rectangle/image paint covering the cluster;
 *   - zero/tiny em size.
 * A cluster is hidden only when at least one hidden reason is established; an
 * unresolved font stays UNKNOWN unless a deterministic hide (render mode,
 * alpha, layer, geometry, zero size) is also present. Unknown is never folded
 * into visible ink and hidden is never folded into the K1 snapshot.
 */

#include "pdf_page_analysis_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define T13_NO_ELEMENT 0xFFFFFFFFu

static int t13_classify_conflict(QwPdfPageAnalysis *result, uint32_t page_index,
                                 QwPdfStructConflictKind kind,
                                 const char *code, uint32_t mcid,
                                 int64_t object_number, const char *detail) {
    QwPdfStructConflict conflict;
    int status;

    memset(&conflict, 0, sizeof(conflict));
    conflict.kind = kind;
    conflict.page_index = page_index;
    conflict.mcid = mcid;
    conflict.object_number = object_number;
    conflict.code = code;
    conflict.detail = detail != NULL ? detail : "";
    status = t13_result_add_conflict(result, &conflict, detail);
    return status == QW_STATUS_ERR_RESOURCE_LIMIT ? QW_STATUS_OK : status;
}

/* --------------------------------------------------------------- matching --- */

static const T13TextSpan *t13_cluster_span(const QwPdfLayoutSnapshot *layout,
                                           const T13Scan *scan,
                                           const QwPdfLayoutCluster *cluster,
                                           uint32_t *out_index) {
    uint32_t scope = QW_PDF_LAYOUT_NO_SCOPE;
    uint64_t offset = 0u;
    int have = 0;
    size_t index;
    uint64_t best_length = 0u;
    uint32_t best = T13_NO_INDEX;

    *out_index = T13_NO_INDEX;
    if (cluster->source_count > 0u) {
        const QwPdfLayoutSourceChar *source =
            qw_pdf_layout_source(layout, cluster->source_first);
        if (source != NULL) {
            scope = source->scope;
            offset = source->offset;
            have = 1;
        }
    } else if (cluster->glyph_count > 0u) {
        const QwPdfLayoutGlyph *glyph =
            qw_pdf_layout_glyph(layout, cluster->glyph_first);
        if (glyph != NULL && glyph->scope != QW_PDF_LAYOUT_NO_SCOPE) {
            scope = glyph->scope;
            offset = glyph->offset;
            have = 1;
        }
    }
    if (!have) {
        return NULL;
    }
    for (index = 0u; index < scan->text_count; ++index) {
        const T13TextSpan *span = &scan->texts[index];
        if (span->scope == scope && offset >= span->start &&
            offset < span->end) {
            uint64_t length = span->end - span->start;
            if (best == T13_NO_INDEX || length < best_length) {
                best = (uint32_t)index;
                best_length = length;
            }
        }
    }
    if (best == T13_NO_INDEX) {
        return NULL;
    }
    *out_index = best;
    return &scan->texts[best];
}

static uint32_t t13_visible_image_count(const T13Scan *scan) {
    size_t index;
    uint32_t count = 0u;

    for (index = 0u; index < scan->image_count; ++index) {
        if (scan->images[index].visible && scan->images[index].alpha > 0.0) {
            count++;
        }
    }
    return count;
}

static int t13_cluster_has_text(const QwPdfLayoutSnapshot *layout,
                                const QwPdfLayoutCluster *cluster) {
    const uint32_t *unicode;
    uint32_t index;

    if (cluster->unicode_count == 0u) {
        return 0;
    }
    unicode = qw_pdf_layout_unicode(layout, cluster->unicode_offset,
                                    cluster->unicode_count);
    if (unicode == NULL) {
        return 0;
    }
    for (index = 0u; index < cluster->unicode_count; ++index) {
        if (unicode[index] != 0x20u && unicode[index] != 0x09u &&
            unicode[index] != 0x0Au && unicode[index] != 0x0Du) {
            return 1;
        }
    }
    return 0;
}

static void t13_active_channels(uint32_t render_mode, int *fill, int *stroke,
                                int *known_mode) {
    *fill = 0;
    *stroke = 0;
    *known_mode = 1;
    switch (render_mode) {
    case 0u:
    case 4u:
        *fill = 1;
        break;
    case 1u:
    case 5u:
        *stroke = 1;
        break;
    case 2u:
    case 6u:
        *fill = 1;
        *stroke = 1;
        break;
    case 3u:
    case 7u:
        break;
    default:
        *fill = 1;
        *stroke = 1;
        *known_mode = 0;
        break;
    }
}

static int t13_rgb_matches_bg(uint32_t rgb, uint32_t bg) {
    int dr = (int)((rgb >> 16) & 0xFFu) - (int)((bg >> 16) & 0xFFu);
    int dg = (int)((rgb >> 8) & 0xFFu) - (int)((bg >> 8) & 0xFFu);
    int db = (int)(rgb & 0xFFu) - (int)(bg & 0xFFu);
    if (dr < 0) dr = -dr;
    if (dg < 0) dg = -dg;
    if (db < 0) db = -db;
    return dr <= T13_BG_MATCH_BYTE && dg <= T13_BG_MATCH_BYTE &&
           db <= T13_BG_MATCH_BYTE;
}

/* Background colour under a cluster before it is painted. The default page is
 * white; an opaque rectangle fill replaces it; an image or a translucent fill
 * makes the effective colour unknown (never guessed from pixels). */
static void t13_background_at(const QwPdfLayoutQuad *quad, uint32_t text_seq,
                              const T13Scan *scan, uint32_t *out_rgb,
                              int *out_known) {
    size_t index;
    uint32_t last_fill_seq = 0u;
    uint32_t last_image_seq = 0u;
    uint32_t last_fill_rgb = 0xFFFFFFu;
    double last_fill_alpha = 0.0;
    int last_fill_known = 0;

    *out_rgb = 0xFFFFFFu;
    *out_known = 1;
    for (index = 0u; index < scan->fill_count; ++index) {
        const T13FillPaint *fill = &scan->fills[index];
        if (fill->paint_seq >= text_seq) {
            continue;
        }
        if (t13_quad_rect_area(quad, &fill->bbox) > 0.0) {
            if (fill->paint_seq >= last_fill_seq) {
                last_fill_seq = fill->paint_seq;
                last_fill_rgb = fill->rgb;
                last_fill_alpha = fill->alpha;
                last_fill_known = fill->known ? 1 : 0;
            }
        }
    }
    for (index = 0u; index < scan->image_count; ++index) {
        const T13ImagePaint *image = &scan->images[index];
        if (!image->visible || image->alpha <= 0.0) {
            continue;
        }
        if (image->paint_seq >= text_seq) {
            continue;
        }
        if (t13_quad_rect_area(quad, &image->bbox) > 0.0 &&
            image->paint_seq > last_image_seq) {
            last_image_seq = image->paint_seq;
        }
    }
    if (last_image_seq > 0u && last_image_seq > last_fill_seq) {
        *out_known = 0;
        return;
    }
    if (last_fill_seq > 0u) {
        if (last_fill_alpha >= T13_ALPHA_OPAQUE && last_fill_known) {
            *out_rgb = last_fill_rgb;
            *out_known = 1;
        } else {
            *out_known = 0;
        }
        return;
    }
}

static void t13_covered_at(const QwPdfLayoutQuad *quad, uint32_t text_seq,
                           const T13Scan *scan, double area, int *full,
                           int *partial) {
    size_t index;

    *full = 0;
    *partial = 0;
    if (area <= T13_GEO_EPS) {
        return;
    }
    for (index = 0u; index < scan->fill_count; ++index) {
        const T13FillPaint *fill = &scan->fills[index];
        double coverage;
        if (fill->paint_seq <= text_seq || fill->alpha < T13_ALPHA_OPAQUE) {
            continue;
        }
        coverage = t13_quad_rect_area(quad, &fill->bbox) / area;
        if (coverage >= T13_COVER_FULL) {
            *full = 1;
            return;
        }
        if (coverage >= T13_COVER_PARTIAL) {
            *partial = 1;
        }
    }
    for (index = 0u; index < scan->image_count; ++index) {
        const T13ImagePaint *image = &scan->images[index];
        double coverage;
        if (!image->visible || image->paint_seq <= text_seq ||
            image->alpha < T13_ALPHA_OPAQUE) {
            continue;
        }
        coverage = t13_quad_rect_area(quad, &image->bbox) / area;
        if (coverage >= T13_COVER_FULL) {
            *full = 1;
            return;
        }
        if (coverage >= T13_COVER_PARTIAL) {
            *partial = 1;
        }
    }
}

static double t13_cluster_em(const QwPdfLayoutSnapshot *layout,
                             const QwPdfLayoutCluster *cluster, int *known) {
    *known = 0;
    if (cluster->glyph_count > 0u) {
        const QwPdfLayoutGlyph *glyph =
            qw_pdf_layout_glyph(layout, cluster->glyph_first);
        if (glyph != NULL) {
            *known = 1;
            return hypot(glyph->matrix.a, glyph->matrix.b);
        }
    }
    if (cluster->source_count > 0u) {
        *known = 1;
        return hypot(cluster->advance.dx, cluster->advance.dy) /
               (double)cluster->source_count;
    }
    return 0.0;
}

static uint32_t t13_find_element_index(const QwPdfPageAnalysis *result,
                                       uint32_t mcid) {
    size_t index;
    size_t child;

    if (mcid == T13_NO_MCID) {
        return T13_NO_ELEMENT;
    }
    for (index = 0u; index < result->element_count; ++index) {
        const QwPdfStructElement *element = &result->elements[index];
        for (child = 0u; child < element->mcid_count; ++child) {
            if (result->element_mcids[element->mcid_offset + child] == mcid) {
                return (uint32_t)index;
            }
        }
    }
    return T13_NO_ELEMENT;
}

static uint32_t t13_type3_count(const QwPdfLayoutSnapshot *layout,
                                const QwPdfLayoutCluster *cluster) {
    if (cluster->source_count == 0u) {
        return 0u;
    }
    {
        const QwPdfLayoutSourceChar *source =
            qw_pdf_layout_source(layout, cluster->source_first);
        const QwPdfLayoutFont *font;
        if (source == NULL || source->font == QW_PDF_LAYOUT_NO_FONT) {
            return 0u;
        }
        font = qw_pdf_layout_font(layout, source->font);
        if (font != NULL && font->kind == QW_PDF_LAYOUT_FONT_TYPE3) {
            return 1u;
        }
    }
    return 0u;
}

/* --------------------------------------------------------------- classify --- */

int t13_classify_clusters(QwPdfPageAnalysis *result, const T13Scan *scan,
                          QwArena *arena, QwReport *report, QwError *error) {
    const QwPdfLayoutSnapshot *layout = result->layout;
    size_t cluster_count = 0u;
    uint32_t visible_images = t13_visible_image_count(scan);
    size_t index;

    (void)arena;
    (void)report;
    if (layout != NULL) {
        QwPdfLayoutInfo info;
        if (qw_pdf_layout_snapshot_info(layout, &info) == QW_STATUS_OK) {
            cluster_count = info.cluster_count;
        }
    }
    result->cluster_count = cluster_count;
    if (cluster_count > 0u) {
        result->clusters = (QwPdfClusterAnalysis *)calloc(
            cluster_count, sizeof(*result->clusters));
        result->cluster_actual =
            (uint32_t *)calloc(cluster_count, sizeof(*result->cluster_actual));
        result->cluster_scan_span =
            (uint32_t *)calloc(cluster_count, sizeof(*result->cluster_scan_span));
        if (result->clusters == NULL || result->cluster_actual == NULL ||
            result->cluster_scan_span == NULL) {
            if (error != NULL) {
                qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                             QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                             "cannot allocate cluster analysis records");
            }
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        for (index = 0u; index < cluster_count; ++index) {
            result->cluster_scan_span[index] = T13_NO_INDEX;
        }
    }

    for (index = 0u; index < cluster_count; ++index) {
        const QwPdfLayoutCluster *cluster =
            qw_pdf_layout_cluster(layout, (uint32_t)index);
        QwPdfClusterAnalysis *record = &result->clusters[index];
        const T13TextSpan *span;
        uint32_t span_index = T13_NO_INDEX;
        uint32_t reasons = 0u;
        int certain = 0;
        int color_unknown = 0;
        int blank;
        int k1_unknown;
        int active_fill = 0;
        int active_stroke = 0;
        int mode_known = 1;
        int has_span;
        QwPdfLayoutQuad quad;
        double area;
        double media_cov = 0.0;
        double crop_cov = 0.0;
        double clip_cov = 0.0;
        double view_cov = 0.0;
        QwPdfLayoutRect crop_rect;
        QwPdfLayoutRect clip_rect;
        QwPdfLayoutRect view_rect;
        int crop_valid;
        int clip_active;
        int clip_ok = 0;
        double em = 0.0;
        int em_known = 0;
        uint32_t mcid = T13_NO_MCID;
        uint32_t element_index = T13_NO_ELEMENT;
        uint32_t actual_span = 0u;
        uint32_t type3;
        int unmapped;
        int glyphless;

        if (cluster == NULL) {
            continue;
        }
        memset(record, 0, sizeof(*record));
        record->cluster_id = cluster->id;
        record->paint_index = cluster->paint_index;
        record->logical_index = cluster->logical_index;
        record->layout_visibility = cluster->visibility;
        record->render_mode = T13_NO_INDEX;
        record->mcid = T13_NO_MCID;
        record->fill_alpha = 1.0;
        record->stroke_alpha = 1.0;

        span = t13_cluster_span(layout, scan, cluster, &span_index);
        result->cluster_scan_span[index] = span_index;
        has_span = span != NULL;
        if (has_span) {
            record->render_mode = span->render_mode;
            record->fill_rgb = span->fill_rgb;
            record->stroke_rgb = span->stroke_rgb;
            record->fill_alpha = span->fill_alpha;
            record->stroke_alpha = span->stroke_alpha;
            mcid = span->mcid;
            if (span->actual_span > 0u &&
                span->actual_span <= result->actual_count) {
                actual_span = span->actual_span;
            }
        } else {
            color_unknown = 1;
        }

        blank = cluster->visibility == QW_PDF_LAYOUT_VISIBILITY_BLANK;
        k1_unknown = cluster->visibility == QW_PDF_LAYOUT_VISIBILITY_UNKNOWN;
        unmapped =
            (cluster->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_UNMAPPED) != 0u;
        glyphless =
            (cluster->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_GLYPHLESS) != 0u ||
            cluster->glyph_count == 0u;
        type3 = t13_type3_count(layout, cluster);

        record->mcid = mcid;
        record->actual_text_span = actual_span;
        if (has_span && span->artifact) {
            record->cluster_flags |= QW_PDF_CLUSTER_FLAG_ARTIFACT;
        }

        quad = cluster->selection_quad;
        area = t13_quad_area(&quad);
        {
            QwPdfLayoutRect bounds;
            t13_quad_bounds(&quad, &bounds);
            if (area <= T13_GEO_EPS) {
                area = t13_rect_intersection_area(&bounds, &bounds);
            }
        }

        /* Geometry coverage against MediaBox / CropBox / active clip. */
        crop_rect = result->crop_box;
        crop_valid = t13_rect_valid(&crop_rect);
        clip_active = has_span && span->clip_valid;
        if (clip_active) {
            clip_rect.x0 = span->clip_x0;
            clip_rect.y0 = span->clip_y0;
            clip_rect.x1 = span->clip_x1;
            clip_rect.y1 = span->clip_y1;
            clip_ok = t13_rect_valid(&clip_rect);
        }
        view_rect = result->media_box;
        if (crop_valid) {
            view_rect.x0 = view_rect.x0 > crop_rect.x0 ? view_rect.x0
                                                       : crop_rect.x0;
            view_rect.y0 = view_rect.y0 > crop_rect.y0 ? view_rect.y0
                                                       : crop_rect.y0;
            view_rect.x1 = view_rect.x1 < crop_rect.x1 ? view_rect.x1
                                                       : crop_rect.x1;
            view_rect.y1 = view_rect.y1 < crop_rect.y1 ? view_rect.y1
                                                       : crop_rect.y1;
        }
        if (clip_active) {
            if (!clip_ok) {
                view_rect.x1 = view_rect.x0;
                view_rect.y1 = view_rect.y0;
            } else {
                view_rect.x0 = view_rect.x0 > clip_rect.x0 ? view_rect.x0
                                                           : clip_rect.x0;
                view_rect.y0 = view_rect.y0 > clip_rect.y0 ? view_rect.y0
                                                           : clip_rect.y0;
                view_rect.x1 = view_rect.x1 < clip_rect.x1 ? view_rect.x1
                                                           : clip_rect.x1;
                view_rect.y1 = view_rect.y1 < clip_rect.y1 ? view_rect.y1
                                                           : clip_rect.y1;
            }
        }
        if (area > T13_GEO_EPS) {
            if (result->media_valid) {
                media_cov =
                    t13_quad_rect_area(&quad, &result->media_box) / area;
            }
            if (result->media_valid && crop_valid) {
                crop_cov = t13_quad_rect_area(&quad, &crop_rect) / area;
            }
            if (clip_active) {
                clip_cov = clip_ok ? t13_quad_rect_area(&quad, &clip_rect) / area
                                   : 0.0;
            }
            if (t13_rect_valid(&view_rect)) {
                view_cov = t13_quad_rect_area(&quad, &view_rect) / area;
            }
        }
        record->media_coverage = media_cov;
        record->view_coverage = view_cov;
        record->clip_coverage = clip_active ? clip_cov : 0.0;

        if (blank) {
            record->visibility = QW_PDF_ANALYSIS_VISIBILITY_BLANK;
            record->copy_class = QW_PDF_COPY_CLASS_BLANK;
            record->visibility_reasons = 0u;
            record->hidden_certainty = QW_PDF_ANALYSIS_CERTAINTY_NONE;
            record->cluster_flags |= QW_PDF_CLUSTER_FLAG_BLANK;
            if (actual_span > 0u && actual_span <= result->actual_count) {
                record->actual_text_span = actual_span;
                record->cluster_flags |= QW_PDF_CLUSTER_FLAG_HAS_ACTUAL_TEXT;
                result->cluster_actual[index] = actual_span;
            }
            if (unmapped) {
                record->cluster_flags |= QW_PDF_CLUSTER_FLAG_UNMAPPED;
            }
            if (glyphless) {
                record->cluster_flags |= QW_PDF_CLUSTER_FLAG_GLYPHLESS;
            }
            continue;
        }

        /* Base K1 reasons. */
        if (cluster->visibility == QW_PDF_LAYOUT_VISIBILITY_INVISIBLE) {
            reasons |= QW_PDF_HIDDEN_REASON_RENDER_MODE;
            certain = 1;
        }
        if (cluster->visibility == QW_PDF_LAYOUT_VISIBILITY_SEMANTIC_ONLY) {
            reasons |= QW_PDF_HIDDEN_REASON_SEMANTIC_ONLY;
            certain = 1;
        }
        if (k1_unknown) {
            reasons |= QW_PDF_HIDDEN_REASON_FONT_UNRESOLVED;
        }

        if (has_span) {
            int alpha_fill_active;
            int alpha_stroke_active;
            int bg_known = 1;
            uint32_t bg_rgb = 0xFFFFFFu;
            int covered_full = 0;
            int covered_partial = 0;

            if (span->oc_hidden) {
                reasons |= QW_PDF_HIDDEN_REASON_LAYER_OFF;
                certain = 1;
            }
            if (span->clip_approx) {
                record->cluster_flags |= QW_PDF_CLUSTER_FLAG_CLIP_APPROXIMATED;
            }
            if (span->render_mode == 3u || span->render_mode == 7u) {
                reasons |= QW_PDF_HIDDEN_REASON_RENDER_MODE;
                certain = 1;
            }
            t13_active_channels(
                span->render_mode == T13_NO_INDEX ? 0xFFFFFFFFu
                                                  : span->render_mode,
                &active_fill, &active_stroke, &mode_known);
            alpha_fill_active = active_fill && span->fill_alpha <= T13_GEO_EPS;
            alpha_stroke_active =
                active_stroke && span->stroke_alpha <= T13_GEO_EPS;
            if ((active_fill || active_stroke) &&
                (!active_fill || alpha_fill_active) &&
                (!active_stroke || alpha_stroke_active)) {
                reasons |= QW_PDF_HIDDEN_REASON_ALPHA_ZERO;
                certain = 1;
            }

            /* Geometry hidden reasons (skipped when the page box is unusable). */
            if (result->media_valid && area > T13_GEO_EPS) {
                if (media_cov <= T13_GEO_EPS) {
                    reasons |= QW_PDF_HIDDEN_REASON_OUT_OF_PAGE;
                    certain = 1;
                } else if (crop_valid && crop_cov <= T13_GEO_EPS) {
                    reasons |= QW_PDF_HIDDEN_REASON_OUTSIDE_CROP_BOX;
                    certain = 1;
                } else if (clip_active && view_cov <= T13_GEO_EPS) {
                    reasons |= QW_PDF_HIDDEN_REASON_CLIPPED_OUT;
                    certain = 1;
                }
                if (media_cov > T13_GEO_EPS && media_cov < 0.999) {
                    record->cluster_flags |=
                        QW_PDF_CLUSTER_FLAG_PARTIALLY_OUTSIDE_VIEW;
                }
                if (crop_valid && crop_cov > T13_GEO_EPS && crop_cov < 0.999) {
                    record->cluster_flags |=
                        QW_PDF_CLUSTER_FLAG_PARTIALLY_OUTSIDE_VIEW;
                }
                if (clip_active && clip_cov > T13_GEO_EPS &&
                    clip_cov < 0.999) {
                    record->cluster_flags |=
                        QW_PDF_CLUSTER_FLAG_PARTIALLY_CLIPPED;
                }
            }

            em = t13_cluster_em(layout, cluster, &em_known);
            record->effective_em_size = em;
            if (em_known) {
                if (em <= T13_EM_ZERO_EPS) {
                    reasons |= QW_PDF_HIDDEN_REASON_ZERO_SIZE;
                    certain = 1;
                } else if (em < T13_TINY_EM_PT) {
                    reasons |= QW_PDF_HIDDEN_REASON_TINY_SIZE;
                }
            }

            /* Colour/coverage heuristics add nothing once the cluster is
             * already deterministically hidden (Tr 3/7, alpha 0, hidden
             * layer, geometry, zero size). */
            if (!certain) {
                /* Colour against the detected background. */
                t13_background_at(&quad, span->paint_seq, scan, &bg_rgb,
                                  &bg_known);
                if (!mode_known || !bg_known) {
                    color_unknown = 1;
                } else {
                    int all_known = 1;
                    int all_match = 1;
                    if (active_fill) {
                        if (!span->fill_known) {
                            all_known = 0;
                        } else {
                            if (!t13_rgb_matches_bg(span->fill_rgb, bg_rgb)) {
                                all_match = 0;
                            }
                        }
                    }
                    if (active_stroke) {
                        if (!span->stroke_known) {
                            all_known = 0;
                        } else {
                            if (!t13_rgb_matches_bg(span->stroke_rgb, bg_rgb)) {
                                all_match = 0;
                            }
                        }
                    }
                    if (all_known && (active_fill || active_stroke) &&
                        all_match) {
                        reasons |=
                            QW_PDF_HIDDEN_REASON_PAINT_MATCHES_BACKGROUND;
                    } else if (!all_known) {
                        color_unknown = 1;
                    }
                }

                /* Later opaque paint covering the cluster. */
                t13_covered_at(&quad, span->paint_seq, scan, area,
                               &covered_full, &covered_partial);
                if (covered_full) {
                    reasons |= QW_PDF_HIDDEN_REASON_COVERED;
                } else if (covered_partial) {
                    record->cluster_flags |=
                        QW_PDF_CLUSTER_FLAG_PARTIALLY_COVERED;
                }
            }
        } else {
            /* No paint state matched: only K1's own visibility is available. */
            em = t13_cluster_em(layout, cluster, &em_known);
            record->effective_em_size = em;
            if (em_known && em <= T13_EM_ZERO_EPS) {
                reasons |= QW_PDF_HIDDEN_REASON_ZERO_SIZE;
                certain = 1;
            } else if (em_known && em < T13_TINY_EM_PT) {
                reasons |= QW_PDF_HIDDEN_REASON_TINY_SIZE;
            }
        }

        if (color_unknown) {
            reasons |= QW_PDF_HIDDEN_REASON_COLOR_UNKNOWN;
            record->cluster_flags |= QW_PDF_CLUSTER_FLAG_COLOR_UNKNOWN;
        }

        /* Resolve effective visibility. Unknown stays unknown unless a
         * deterministic hide applies. */
        if (k1_unknown && !certain) {
            record->visibility = QW_PDF_ANALYSIS_VISIBILITY_UNKNOWN;
            record->copy_class = QW_PDF_COPY_CLASS_UNKNOWN;
            record->hidden_certainty = QW_PDF_ANALYSIS_CERTAINTY_NONE;
        } else if (reasons & ~(uint32_t)QW_PDF_HIDDEN_REASON_COLOR_UNKNOWN) {
            record->visibility = QW_PDF_ANALYSIS_VISIBILITY_HIDDEN;
            record->hidden_certainty =
                certain ? QW_PDF_ANALYSIS_CERTAINTY_CERTAIN
                        : QW_PDF_ANALYSIS_CERTAINTY_LIKELY;
            if (visible_images > 0u &&
                t13_cluster_has_text(layout, cluster)) {
                record->copy_class = QW_PDF_COPY_CLASS_OCR;
                record->cluster_flags |= QW_PDF_CLUSTER_FLAG_OCR_CLASS;
            } else {
                record->copy_class = QW_PDF_COPY_CLASS_HIDDEN;
            }
        } else {
            record->visibility = QW_PDF_ANALYSIS_VISIBILITY_VISIBLE;
            record->copy_class = QW_PDF_COPY_CLASS_VISIBLE;
            record->hidden_certainty = QW_PDF_ANALYSIS_CERTAINTY_NONE;
        }
        record->visibility_reasons = reasons;

        if (unmapped) {
            record->cluster_flags |= QW_PDF_CLUSTER_FLAG_UNMAPPED;
        }
        if (glyphless) {
            record->cluster_flags |= QW_PDF_CLUSTER_FLAG_GLYPHLESS;
        }
        if (type3) {
            record->cluster_flags |= QW_PDF_CLUSTER_FLAG_TYPE3;
        }
        if (mcid != T13_NO_MCID) {
            record->cluster_flags |= QW_PDF_CLUSTER_FLAG_TAGGED;
        }
        if (result->page_tagged && mcid == T13_NO_MCID) {
            record->cluster_flags |= QW_PDF_CLUSTER_FLAG_UNTAGGED_CONTENT;
        }
        element_index = t13_find_element_index(result, mcid);
        if (element_index != T13_NO_ELEMENT) {
            record->struct_element = result->elements[element_index].ordinal;
            if (record->visibility == QW_PDF_ANALYSIS_VISIBILITY_HIDDEN) {
                record->cluster_flags |= QW_PDF_CLUSTER_FLAG_TAGGED_HIDDEN;
            }
            if (actual_span == 0u &&
                result->element_actual_span != NULL &&
                result->element_actual_span[element_index] > 0u) {
                actual_span = result->element_actual_span[element_index];
            }
        }
        if (actual_span > 0u && actual_span <= result->actual_count) {
            record->actual_text_span = actual_span;
            record->cluster_flags |= QW_PDF_CLUSTER_FLAG_HAS_ACTUAL_TEXT;
        } else {
            record->actual_text_span = 0u;
        }
        result->cluster_actual[index] = actual_span;
    }
    /* Update /ActualText span usage counts and the ASSIGNED flag. */
    for (index = 0u; index < cluster_count; ++index) {
        uint32_t actual = result->cluster_actual[index];
        if (actual > 0u && actual <= result->actual_count) {
            result->actual[actual - 1u].cluster_count++;
            result->actual[actual - 1u].source_flags |=
                QW_PDF_ACTUAL_TEXT_FLAG_ASSIGNED;
        }
    }
    return QW_STATUS_OK;
}

/* ---------------------------------------------------------- MCID finalise --- */

typedef struct T13McidEntry {
    uint32_t mcid;
} T13McidEntry;

static int t13_mcid_compare(const void *a, const void *b) {
    uint32_t left = ((const T13McidEntry *)a)->mcid;
    uint32_t right = ((const T13McidEntry *)b)->mcid;
    return left < right ? -1 : (left > right ? 1 : 0);
}

int t13_finalize_mcids(QwPdfPageAnalysis *result, const T13Scan *scan,
                       QwArena *arena, uint32_t page_index, QwError *error) {
    T13McidEntry *entries = NULL;
    size_t entry_count = 0u;
    size_t entry_cap = 0u;
    size_t index;
    int failed = 0;
    int status = QW_STATUS_OK;

    /* Collect the union of content and structure MCIDs. */
    for (index = 0u; index < scan->mcid_count; ++index) {
        uint32_t mcid = scan->mcids[index].mcid;
        size_t probe;
        int found = 0;
        if (mcid == T13_NO_MCID) {
            continue;
        }
        for (probe = 0u; probe < entry_count; ++probe) {
            if (entries[probe].mcid == mcid) {
                found = 1;
                break;
            }
        }
        if (found) {
            continue;
        }
        entries = (T13McidEntry *)t13_arena_grow(arena, entries, &entry_cap,
                                                 sizeof(*entries),
                                                 entry_count + 1u, &failed);
        if (failed) {
            if (error != NULL) {
                qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                             QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                             "cannot collect content MCIDs");
            }
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        entries[entry_count++].mcid = mcid;
    }
    for (index = 0u; index < result->element_count; ++index) {
        const QwPdfStructElement *element = &result->elements[index];
        size_t child;
        for (child = 0u; child < element->mcid_count; ++child) {
            uint32_t mcid =
                result->element_mcids[element->mcid_offset + child];
            size_t probe;
            int found = 0;
            for (probe = 0u; probe < entry_count; ++probe) {
                if (entries[probe].mcid == mcid) {
                    found = 1;
                    break;
                }
            }
            if (found) {
                continue;
            }
            entries = (T13McidEntry *)t13_arena_grow(arena, entries,
                                                     &entry_cap,
                                                     sizeof(*entries),
                                                     entry_count + 1u, &failed);
            if (failed) {
                if (error != NULL) {
                    qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                 QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                                 "cannot collect structure MCIDs");
                }
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            entries[entry_count++].mcid = mcid;
        }
    }
    if (entry_count > 1u) {
        qsort(entries, entry_count, sizeof(*entries), t13_mcid_compare);
    }

    for (index = 0u; index < entry_count; ++index) {
        uint32_t mcid = entries[index].mcid;
        QwPdfMcidInfo info;
        size_t probe;
        size_t child;
        uint32_t actual_flag = 0u;
        memset(&info, 0, sizeof(info));
        info.mcid = mcid;
        for (probe = 0u; probe < scan->mcid_count; ++probe) {
            if (scan->mcids[probe].mcid == mcid) {
                info.content_occurrences++;
            }
        }
        for (probe = 0u; probe < result->cluster_count; ++probe) {
            const QwPdfClusterAnalysis *cluster = &result->clusters[probe];
            if (cluster->mcid != mcid) {
                continue;
            }
            info.cluster_count++;
            if (cluster->visibility == QW_PDF_ANALYSIS_VISIBILITY_VISIBLE) {
                info.visible_count++;
            } else if (cluster->visibility ==
                       QW_PDF_ANALYSIS_VISIBILITY_HIDDEN) {
                info.hidden_count++;
            } else if (cluster->visibility ==
                       QW_PDF_ANALYSIS_VISIBILITY_UNKNOWN) {
                info.unknown_count++;
            }
        }
        for (probe = 0u; probe < result->element_count; ++probe) {
            const QwPdfStructElement *element = &result->elements[probe];
            for (child = 0u; child < element->mcid_count; ++child) {
                if (result->element_mcids[element->mcid_offset + child] ==
                    mcid) {
                    if (info.struct_element == 0u) {
                        info.struct_element = element->ordinal;
                    }
                    info.struct_element_count++;
                    if (element->actual_text != NULL) {
                        actual_flag = 1u;
                    }
                }
            }
        }
        for (probe = 0u; probe < result->actual_count; ++probe) {
            const QwPdfActualTextSpan *span = &result->actual[probe];
            if ((span->source_flags & QW_PDF_ACTUAL_TEXT_FLAG_MARKED_CONTENT) &&
                span->mcid == mcid) {
                actual_flag = 1u;
            }
        }
        if (info.content_occurrences > 0u) {
            info.flags |= QW_PDF_MCID_FLAG_IN_CONTENT;
        }
        if (info.struct_element_count > 0u) {
            info.flags |= QW_PDF_MCID_FLAG_IN_STRUCTURE;
        }
        if (info.content_occurrences > 1u) {
            info.flags |= QW_PDF_MCID_FLAG_DUPLICATE_CONTENT;
        }
        if (info.struct_element_count > 1u) {
            info.flags |= QW_PDF_MCID_FLAG_DUPLICATE_STRUCT;
        }
        if (info.struct_element_count > 0u && info.content_occurrences == 0u) {
            info.flags |= QW_PDF_MCID_FLAG_MISSING_IN_CONTENT;
        }
        if (info.content_occurrences > 0u && info.struct_element_count == 0u) {
            info.flags |= QW_PDF_MCID_FLAG_UNTAGGED;
        }
        if (result->mcid_parent_mismatch != NULL &&
            mcid <= T13_MAX_MCID && result->mcid_parent_mismatch[mcid]) {
            info.flags |= QW_PDF_MCID_FLAG_PARENT_MISMATCH;
        }
        if (info.hidden_count > 0u) {
            info.flags |= QW_PDF_MCID_FLAG_HIDDEN_CONTENT;
        }
        if (actual_flag) {
            info.flags |= QW_PDF_MCID_FLAG_ACTUAL_TEXT;
        }
        status = t13_result_add_mcid(result, &info);
        if (status != QW_STATUS_OK) {
            if (error != NULL) {
                qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                             QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                             "cannot append MCID record");
            }
            return status;
        }
    }

    /* Tagged hidden content: a structure element whose MCIDs own hidden
     * clusters is recorded as a conflict; nothing is removed from the page. */
    for (index = 0u; index < result->element_count; ++index) {
        QwPdfStructElement *element = &result->elements[index];
        size_t child;
        size_t probe;
        uint32_t hidden_mcid = T13_NO_MCID;
        uint32_t hidden_clusters = 0u;
        for (child = 0u; child < element->mcid_count; ++child) {
            uint32_t mcid =
                result->element_mcids[element->mcid_offset + child];
            for (probe = 0u; probe < result->cluster_count; ++probe) {
                const QwPdfClusterAnalysis *cluster = &result->clusters[probe];
                if (cluster->mcid == mcid &&
                    cluster->visibility == QW_PDF_ANALYSIS_VISIBILITY_HIDDEN) {
                    if (hidden_mcid == T13_NO_MCID) {
                        hidden_mcid = mcid;
                    }
                    hidden_clusters++;
                }
            }
        }
        if (hidden_clusters > 0u) {
            char detail[128];
            element->flags |= QW_PDF_ELEMENT_FLAG_HIDDEN_CONTENT |
                              QW_PDF_ELEMENT_FLAG_TAGGED_HIDDEN;
            snprintf(detail, sizeof(detail),
                     "structure element %u has %u hidden cluster(s) under "
                     "MCID %u",
                     (unsigned)element->ordinal, (unsigned)hidden_clusters,
                     (unsigned)hidden_mcid);
            status = t13_classify_conflict(
                result, page_index,
                QW_PDF_STRUCT_CONFLICT_TAGGED_HIDDEN_CONTENT,
                QW_PDF_STRUCT_CONFLICT_CODE_TAGGED_HIDDEN_CONTENT,
                hidden_mcid, element->object_number, detail);
            if (status != QW_STATUS_OK) {
                if (error != NULL) {
                    qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                 QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                                 "cannot record tagged hidden content conflict");
                }
                return status;
            }
        }
    }
    return QW_STATUS_OK;
}
