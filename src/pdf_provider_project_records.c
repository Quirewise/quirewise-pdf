/* PDF provider Flow projection records: semantic cluster text, TeX spacing
 * recovery, reading-order lines, block records and real image records.
 * Flow emission, loss accounting and the per-page entry point live in
 * pdf_provider_project.c; shared records are in pdf_provider_project_internal.h. */
/* PDF provider Flow projection: semantic text + logical reading order -> IR.
 *
 * The Fixed view stays the fidelity projection built by pdf_provider.c.
 * This unit builds the logical Flow view that streaming targets use: the
 * searchable text (visible plus hidden OCR) in logical reading order, block
 * roles mapped to Flow blocks, real source images as figures, cross-page
 * paragraph continuations merged, and losses recorded for content the IR
 * cannot express. TeX word glue is recovered from the legacy text runs when
 * their non-space characters match the K1 line text. See the header comment. */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/internal/pdf_internal.h"
#include "quirewise/pdf/pdf_page_analysis.h"
#include "quirewise/pdf/pdf_reading_order.h"
#include "quirewise/pdf/pdf_semantic.h"
#include "pdf_provider_project.h"
#include "pdf_provider_project_internal.h"
#include "pdf_reading_order_internal.h"

/* -------------------------------------------------------------- helpers --- */

/* PDF user space (origin bottom-left) -> IR page space (origin top-left, y
 * down), normalising /Rotate like the fidelity projection does. */
void qw_proj_to_ir_bbox(const QwPdfPage *page, QwBBox *bbox) {
    double x0 = bbox->x0;
    double y0 = bbox->y0;
    double x1 = bbox->x1;
    double y1 = bbox->y1;
    int rotate = page->rotate < 0 ? 0 : page->rotate % 360;
    double mx0 = page->media_x0;
    double my0 = page->media_y0;
    double mx1 = page->media_x1;
    double my1 = page->media_y1;

    if (rotate == 90) {
        bbox->x0 = y0 - my0;
        bbox->x1 = y1 - my0;
        bbox->y0 = mx1 - x1;
        bbox->y1 = mx1 - x0;
    } else if (rotate == 180) {
        bbox->x0 = mx1 - x1;
        bbox->x1 = mx1 - x0;
        bbox->y0 = y0 - my0;
        bbox->y1 = y1 - my0;
    } else if (rotate == 270) {
        bbox->x0 = my1 - y1;
        bbox->x1 = my1 - y0;
        bbox->y0 = x0 - mx0;
        bbox->y1 = x1 - mx0;
    } else {
        bbox->x0 = x0 - mx0;
        bbox->x1 = x1 - mx0;
        bbox->y0 = my1 - y1;
        bbox->y1 = my1 - y0;
    }
    if (bbox->x1 < bbox->x0) {
        double swap = bbox->x0;
        bbox->x0 = bbox->x1;
        bbox->x1 = swap;
    }
    if (bbox->y1 < bbox->y0) {
        double swap = bbox->y0;
        bbox->y0 = bbox->y1;
        bbox->y1 = swap;
    }
}

static QwBBox qw_proj_ir_rect(const QwPdfPage *page, QwPdfLayoutRect rect) {
    QwBBox bbox;
    bbox.x0 = rect.x0;
    bbox.y0 = rect.y0;
    bbox.x1 = rect.x1;
    bbox.y1 = rect.y1;
    qw_proj_to_ir_bbox(page, &bbox);
    return bbox;
}

double qw_proj_confidence(uint32_t confidence) {
    switch (confidence) {
    case QW_PDF_READING_CONFIDENCE_HIGH:
        return 0.90;
    case QW_PDF_READING_CONFIDENCE_MEDIUM:
        return 0.60;
    case QW_PDF_READING_CONFIDENCE_LOW:
        return 0.35;
    default:
        return 0.50;
    }
}

void qw_proj_union_bbox(QwBBox *target, const QwBBox *other) {
    if (other->x0 < target->x0) target->x0 = other->x0;
    if (other->y0 < target->y0) target->y0 = other->y0;
    if (other->x1 > target->x1) target->x1 = other->x1;
    if (other->y1 > target->y1) target->y1 = other->y1;
}

static uint32_t qw_proj_font_flags(const char *base_name) {
    uint32_t flags = 0u;
    if (base_name == NULL) {
        return 0u;
    }
    if (strstr(base_name, "Bold") != NULL ||
        strstr(base_name, "bold") != NULL) {
        flags |= QW_STYLE_BOLD;
    }
    if (strstr(base_name, "Italic") != NULL ||
        strstr(base_name, "italic") != NULL ||
        strstr(base_name, "Oblique") != NULL ||
        strstr(base_name, "oblique") != NULL) {
        flags |= QW_STYLE_ITALIC;
    }
    return flags;
}

/* Soft line/paragraph join: a line break inside a paragraph becomes a space;
 * after a hyphenated line end no space is inserted (the authored hyphen stays,
 * e.g. "fabri-cate"). No spaces are added next to existing spaces. */
QwStatus qw_proj_append_piece(QwBuffer *out, const char *text,
                                     size_t bytes, int hyphen_break) {
    if (text == NULL || bytes == 0u) {
        return QW_STATUS_OK;
    }
    if (out->size > 0u && !hyphen_break) {
        unsigned char last = out->data[out->size - 1u];
        unsigned char first = (unsigned char)text[0];
        if (last != (unsigned char)' ' && first != (unsigned char)' ') {
            if (qw_buffer_append_byte(out, (uint8_t)' ') != QW_STATUS_OK) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
        }
    }
    return qw_buffer_append(out, text, bytes);
}

static int qw_proj_is_space_byte(unsigned char c) {
    return c == (unsigned char)' ' || c == (unsigned char)'\t' ||
           c == (unsigned char)'\n' || c == (unsigned char)'\r';
}

size_t qw_proj_trim_bounds(const char *text, size_t bytes,
                                  size_t *start, size_t *end) {
    *start = 0u;
    *end = bytes;
    while (*start < *end && qw_proj_is_space_byte((unsigned char)text[*start])) {
        (*start)++;
    }
    while (*end > *start &&
           qw_proj_is_space_byte((unsigned char)text[*end - 1u])) {
        (*end)--;
    }
    return *end - *start;
}

/* 1 when the trimmed text ends in clause/sentence punctuation. */
int qw_proj_ends_terminal(const char *text, size_t bytes) {
    size_t start;
    size_t end;
    if (text == NULL || bytes == 0u) {
        return 1;
    }
    qw_proj_trim_bounds(text, bytes, &start, &end);
    if (start >= end) {
        return 1;
    }
    {
        unsigned char last = (unsigned char)text[end - 1u];
        if (last == (unsigned char)'.' || last == (unsigned char)'!' ||
            last == (unsigned char)'?' || last == (unsigned char)':' ||
            last == (unsigned char)';') {
            return 1;
        }
    }
    if (end - start >= 3u) {
        const char *tail = text + end - 3u;
        if (memcmp(tail, "\xE3\x80\x82", 3u) == 0 || /* U+3002 */
            memcmp(tail, "\xEF\xBC\x81", 3u) == 0 || /* U+FF01 */
            memcmp(tail, "\xEF\xBC\x9F", 3u) == 0 || /* U+FF1F */
            memcmp(tail, "\xEF\xBC\x9A", 3u) == 0 || /* U+FF1A */
            memcmp(tail, "\xEF\xBC\x9B", 3u) == 0) { /* U+FF1B */
            return 1;
        }
    }
    return 0;
}

/* 1 when `text` starts with a section number ("1 ", "2.1 ", "3.2"). */
int qw_proj_starts_numbered(const char *text, size_t bytes) {
    size_t start;
    size_t end;
    size_t position;
    if (text == NULL || bytes == 0u) {
        return 0;
    }
    qw_proj_trim_bounds(text, bytes, &start, &end);
    if (start >= end || text[start] < '0' || text[start] > '9') {
        return 0;
    }
    position = start;
    while (position < end &&
           ((text[position] >= '0' && text[position] <= '9') ||
            text[position] == '.')) {
        position++;
    }
    return position < end && qw_proj_is_space_byte((unsigned char)text[position]);
}

/* ------------------------------------------------------------- records --- */

/* --------------------------------------------------- cluster text model --- */

void qw_proj_clusters_free(QwProjClusters *clusters) {
    size_t i;
    if (clusters == NULL) {
        return;
    }
    if (clusters->text != NULL) {
        for (i = 0; i < clusters->count; i++) {
            free(clusters->text[i]);
        }
        free(clusters->text);
    }
    free(clusters->length);
    free(clusters->selected);
    free(clusters->analysis_index);
    memset(clusters, 0, sizeof(*clusters));
}

/* Maps each complex-layout cluster to a page-analysis-layout cluster. The
 * two snapshots share geometry but the logical layout runs the complex-text refinement
 * (ActualText spans, RTL and complex groups), so their cluster spaces differ
 * whenever a span is collapsed. Equal cluster counts with matching origins use
 * the identity mapping; otherwise clusters are matched by origin/bbox in
 * layout order, consuming each analysis cluster at most once. */
static QwStatus qw_proj_map_clusters(uint32_t **out_map,
                                     const QwPdfReadingOrder *order,
                                     const QwPdfLayoutSnapshot *layout_t14,
                                     const QwPdfLayoutSnapshot *layout_t13,
                                     size_t t14_count, size_t analysis_count) {
    uint32_t *map;
    uint8_t *used;
    size_t t;
    int identity;

    *out_map = NULL;
    map = (uint32_t *)calloc(t14_count > 0u ? t14_count : 1u,
                             sizeof(uint32_t));
    used = (uint8_t *)calloc(analysis_count > 0u ? analysis_count : 1u, 1u);
    if (map == NULL || used == NULL) {
        free(map);
        free(used);
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    identity = t14_count == analysis_count && t14_count > 0u &&
               layout_t14 != NULL && layout_t13 != NULL;
    for (t = 0u; identity && t < t14_count; t++) {
        const QwPdfLayoutCluster *a = qw_pdf_layout_cluster(layout_t14,
                                                            (uint32_t)t);
        const QwPdfLayoutCluster *b = qw_pdf_layout_cluster(layout_t13,
                                                            (uint32_t)t);
        if (a == NULL || b == NULL || fabs(a->origin.x - b->origin.x) > 0.5 ||
            fabs(a->origin.y - b->origin.y) > 0.5) {
            identity = 0;
        }
    }
    if (identity) {
        for (t = 0u; t < t14_count; t++) {
            map[t] = (uint32_t)t;
        }
        free(used);
        *out_map = map;
        return QW_STATUS_OK;
    }
    (void)order;
    for (t = 0u; t < t14_count; t++) {
        const QwPdfLayoutCluster *target =
            layout_t14 != NULL
                ? qw_pdf_layout_cluster(layout_t14, (uint32_t)t)
                : NULL;
        double ox = target != NULL ? target->origin.x : 0.0;
        double oy = target != NULL ? target->origin.y : 0.0;
        double tx0 = target != NULL ? target->selection_quad.corner[0].x : 0.0;
        double ty0 = target != NULL ? target->selection_quad.corner[0].y : 0.0;
        double tx1 = tx0;
        double ty1 = ty0;
        double best_origin = 1e30;
        double best_center = 1e30;
        double best_cx = 0.0;
        double best_cy = 0.0;
        size_t best_origin_index = analysis_count;
        size_t best_center_index = analysis_count;
        size_t a;

        if (target != NULL) {
            int c;
            for (c = 0; c < 4; c++) {
                double x = target->selection_quad.corner[c].x;
                double y = target->selection_quad.corner[c].y;
                if (c == 0 || x < tx0) tx0 = x;
                if (c == 0 || y < ty0) ty0 = y;
                if (c == 0 || x > tx1) tx1 = x;
                if (c == 0 || y > ty1) ty1 = y;
            }
            best_cx = 0.5 * (tx0 + tx1);
            best_cy = 0.5 * (ty0 + ty1);
        }
        for (a = 0u; a < analysis_count; a++) {
            const QwPdfLayoutCluster *candidate =
                layout_t13 != NULL
                    ? qw_pdf_layout_cluster(layout_t13, (uint32_t)a)
                    : NULL;
            double dx;
            double dy;
            double dist;
            if (candidate == NULL || used[a] != 0u) {
                continue;
            }
            dx = candidate->origin.x - ox;
            dy = candidate->origin.y - oy;
            dist = dx * dx + dy * dy;
            if (dist < best_origin) {
                best_origin = dist;
                best_origin_index = a;
                if (dist <= 0.0625) {
                    break;
                }
            }
        }
        if (best_origin_index < analysis_count && best_origin <= 0.25) {
            map[t] = (uint32_t)best_origin_index;
            used[best_origin_index] = 1u;
            continue;
        }
        /* No exact origin (collapsed ActualText/group, or reordered clusters):
         * pick the unused analysis cluster whose origin lies in the target cluster box,
         * else the closest unused origin, else any unused cluster. */
        for (a = 0u; a < analysis_count; a++) {
            const QwPdfLayoutCluster *candidate =
                layout_t13 != NULL
                    ? qw_pdf_layout_cluster(layout_t13, (uint32_t)a)
                    : NULL;
            double dx;
            double dy;
            double dist;
            if (candidate == NULL || used[a] != 0u) {
                continue;
            }
            if (candidate->origin.x >= tx0 - 0.25 &&
                candidate->origin.x <= tx1 + 0.25 &&
                candidate->origin.y >= ty0 - 0.25 &&
                candidate->origin.y <= ty1 + 0.25) {
                dx = candidate->origin.x - best_cx;
                dy = candidate->origin.y - best_cy;
                dist = dx * dx + dy * dy;
                if (dist < best_center) {
                    best_center = dist;
                    best_center_index = a;
                }
            }
        }
        if (best_center_index >= analysis_count) {
            best_center = 1e30;
            for (a = 0u; a < analysis_count; a++) {
                const QwPdfLayoutCluster *candidate =
                    layout_t13 != NULL
                        ? qw_pdf_layout_cluster(layout_t13, (uint32_t)a)
                        : NULL;
                double dx;
                double dy;
                double dist;
                if (candidate == NULL || used[a] != 0u) {
                    continue;
                }
                dx = candidate->origin.x - ox;
                dy = candidate->origin.y - oy;
                dist = dx * dx + dy * dy;
                if (dist < best_center) {
                    best_center = dist;
                    best_center_index = a;
                }
            }
        }
        if (best_center_index < analysis_count) {
            map[t] = (uint32_t)best_center_index;
            used[best_center_index] = 1u;
        } else if (best_origin_index < analysis_count) {
            map[t] = (uint32_t)best_origin_index;
            used[best_origin_index] = 1u;
        } else {
            map[t] = analysis_count > 0u ? 0u : 0u;
        }
    }
    free(used);
    *out_map = map;
    return QW_STATUS_OK;
}

QwStatus qw_proj_prepare_clusters(QwProjClusters *clusters,
                                         const QwPdfReadingOrder *order,
                                         const QwPdfPageAnalysis *analysis,
                                         const QwPdfLayoutSnapshot *layout) {
    size_t count = qw_pdf_reading_order_cluster_count(order);
    size_t analysis_count = qw_pdf_page_analysis_cluster_count(analysis);
    const QwPdfLayoutSnapshot *analysis_layout =
        qw_pdf_page_analysis_layout(analysis);
    size_t actual_text = qw_pdf_page_analysis_actual_text_count(analysis);
    size_t cid;
    size_t position;
    uint8_t *effective = NULL;
    uint32_t *map = NULL;
    QwStatus status;

    memset(clusters, 0, sizeof(*clusters));
    clusters->count = count;
    clusters->analysis_count = analysis_count;
    clusters->actual_text_count = actual_text;
    if (count > 0u) {
        clusters->text = (char **)calloc(count, sizeof(char *));
        clusters->length = (size_t *)calloc(count, sizeof(size_t));
        clusters->selected = (uint8_t *)calloc(count, 1u);
    }
    if (analysis_count > 0u) {
        effective = (uint8_t *)calloc(analysis_count, 1u);
    }
    if ((count > 0u && (clusters->text == NULL || clusters->length == NULL ||
                        clusters->selected == NULL)) ||
        (analysis_count > 0u && effective == NULL)) {
        free(effective);
        qw_proj_clusters_free(clusters);
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    status = qw_proj_map_clusters(&map, order, layout, analysis_layout, count,
                                  analysis_count);
    if (status != QW_STATUS_OK) {
        free(effective);
        qw_proj_clusters_free(clusters);
        return status;
    }
    clusters->analysis_index = map;

    /* Whitespace clusters travel with the text layer they belong to (analysis
     * logical copy): inherit the effective copy class of the nearest
     * non-blank cluster in K1 logical order. */
    if (analysis_count > 0u) {
        uint8_t last = 0xFFu;
        uint8_t next = 0xFFu;
        size_t step;
        for (step = 0u; step < analysis_count; step++) {
            uint32_t cluster = analysis_layout != NULL
                                   ? qw_pdf_layout_cluster_for_logical(
                                         analysis_layout, (uint32_t)step)
                                   : (uint32_t)step;
            const QwPdfClusterAnalysis *ca;
            uint8_t cls;
            if (cluster >= analysis_count) {
                cluster = (uint32_t)step;
            }
            ca = qw_pdf_page_analysis_cluster(analysis, cluster);
            cls = ca != NULL ? (uint8_t)ca->copy_class : 0u;
            if (cls != (uint8_t)QW_PDF_COPY_CLASS_BLANK) {
                last = cls;
            }
            effective[cluster] = last;
        }
        for (step = analysis_count; step > 0u; step--) {
            uint32_t cluster = analysis_layout != NULL
                                   ? qw_pdf_layout_cluster_for_logical(
                                         analysis_layout,
                                         (uint32_t)(step - 1u))
                                   : (uint32_t)(step - 1u);
            const QwPdfClusterAnalysis *ca;
            uint8_t cls;
            if (cluster >= analysis_count) {
                cluster = (uint32_t)(step - 1u);
            }
            ca = qw_pdf_page_analysis_cluster(analysis, cluster);
            cls = ca != NULL ? (uint8_t)ca->copy_class : 0u;
            if (cls != (uint8_t)QW_PDF_COPY_CLASS_BLANK) {
                next = cls;
            }
            if (effective[cluster] == 0xFFu) {
                effective[cluster] = next != 0xFFu
                                         ? next
                                         : (uint8_t)QW_PDF_COPY_CLASS_BLANK;
            }
        }
    }

    /* Analysis statistics over the full analysis cluster space. */
    for (cid = 0; cid < analysis_count; cid++) {
        const QwPdfClusterAnalysis *ca =
            qw_pdf_page_analysis_cluster(analysis, cid);
        uint8_t cls;
        if (ca == NULL) {
            continue;
        }
        cls = effective[cid];
        if (cls == (uint8_t)QW_PDF_COPY_CLASS_VISIBLE ||
            cls == (uint8_t)QW_PDF_COPY_CLASS_OCR) {
            if (cls == (uint8_t)QW_PDF_COPY_CLASS_OCR &&
                ca->copy_class != QW_PDF_COPY_CLASS_BLANK) {
                clusters->ocr_selected++;
            }
            if ((ca->cluster_flags & QW_PDF_CLUSTER_FLAG_UNMAPPED) != 0u &&
                ca->actual_text_span == 0u) {
                clusters->unmapped_visible++;
            }
            continue;
        }
        if ((ca->cluster_flags & QW_PDF_CLUSTER_FLAG_BLANK) != 0u) {
            continue; /* whitespace without a text layer is not lost text */
        }
        clusters->nonblank_hidden++;
        if ((ca->cluster_flags & QW_PDF_CLUSTER_FLAG_TYPE3) != 0u &&
            (ca->visibility_reasons &
             ~(uint32_t)QW_PDF_HIDDEN_REASON_OUT_OF_PAGE) == 0u &&
            (ca->visibility_reasons &
             (uint32_t)QW_PDF_HIDDEN_REASON_OUT_OF_PAGE) != 0u) {
            clusters->type3_out_of_page++;
        }
        if (ca->copy_class == QW_PDF_COPY_CLASS_HIDDEN) {
            if (ca->duplicate_kind == QW_PDF_DUPLICATE_HIDDEN_PAIR) {
                clusters->dedup_hidden++;
            } else {
                clusters->hidden_omitted++;
            }
        } else if (ca->copy_class == QW_PDF_COPY_CLASS_UNKNOWN) {
            clusters->unknown_omitted++;
        }
    }

    /* Effective selection in reading-order cluster space. */
    for (cid = 0; cid < count; cid++) {
        uint32_t a = clusters->analysis_index[cid];
        if (a < analysis_count &&
            (effective[a] == (uint8_t)QW_PDF_COPY_CLASS_VISIBLE ||
             effective[a] == (uint8_t)QW_PDF_COPY_CLASS_OCR)) {
            clusters->selected[cid] = 1u;
        }
    }

    for (position = 0; position < count; position++) {
        uint32_t cluster_id = qw_pdf_reading_order_cluster(order, position);
        const QwPdfClusterAnalysis *ca;
        const QwPdfLayoutCluster *k1;
        QwBuffer buffer;
        if (cluster_id >= count || clusters->selected[cluster_id] == 0u) {
            continue;
        }
        ca = clusters->analysis_index[cluster_id] < analysis_count
                 ? qw_pdf_page_analysis_cluster(
                       analysis, clusters->analysis_index[cluster_id])
                 : NULL;
        k1 = layout != NULL ? qw_pdf_layout_cluster(layout, cluster_id) : NULL;
        qw_buffer_init(&buffer);
        /* ActualText wins for every occurrence (the analysis replaces each cluster
         * by its span text); the complex-text snapshot may carry it once per span
         * only. Collapsed ActualText groups in the complex snapshot map to the
         * span's first analysis cluster and stay a single substitution. */
        if (ca != NULL && ca->actual_text_span != 0u &&
            ca->actual_text_span <= actual_text) {
            const QwPdfActualTextSpan *span =
                qw_pdf_page_analysis_actual_text(analysis,
                                                 ca->actual_text_span - 1u);
            if (span != NULL && span->text != NULL) {
                (void)qw_buffer_append_cstr(&buffer, span->text);
            }
        }
        if (buffer.size == 0u && k1 != NULL &&
            !(ca != NULL && ca->actual_text_span != 0u &&
              ca->actual_text_span <= actual_text)) {
            const uint32_t *unicode = qw_pdf_layout_unicode(
                layout, k1->unicode_offset, k1->unicode_count);
            uint32_t scalar_index;
            for (scalar_index = 0u;
                 unicode != NULL && scalar_index < k1->unicode_count;
                 scalar_index++) {
                char encoded[4];
                uint32_t written;
                if (!ro_valid_scalar(unicode[scalar_index])) {
                    continue;
                }
                written = ro_utf8_encode(unicode[scalar_index], encoded);
                (void)qw_buffer_append(&buffer, encoded, (size_t)written);
            }
        }
        if (buffer.size == 0u && ca != NULL &&
            (ca->cluster_flags & QW_PDF_CLUSTER_FLAG_BLANK) != 0u) {
            /* Analysis logical copy: a selected whitespace cluster contributes one
             * U+0020 even when it carries no Unicode mapping. */
            (void)qw_buffer_append_byte(&buffer, (uint8_t)' ');
        }
        if (buffer.size == 0u && k1 != NULL &&
            (k1->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_WHITESPACE) != 0u) {
            (void)qw_buffer_append_byte(&buffer, (uint8_t)' ');
        }
        if (buffer.size > 0u) {
            clusters->text[position] = (char *)malloc(buffer.size + 1u);
            if (clusters->text[position] == NULL) {
                qw_buffer_free(&buffer);
                qw_proj_clusters_free(clusters);
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            memcpy(clusters->text[position], buffer.data, buffer.size);
            clusters->text[position][buffer.size] = '\0';
            clusters->length[position] = buffer.size;
        }
        qw_buffer_free(&buffer);
    }
    free(effective);
    return QW_STATUS_OK;
}

/* ------------------------------------------------ legacy text overlay --- */

/* Compares two strings ignoring ASCII spaces. */
static int qw_proj_same_without_spaces(const char *left, size_t left_bytes,
                                       const char *right,
                                       size_t right_bytes) {
    size_t i = 0u;
    size_t j = 0u;
    for (;;) {
        while (i < left_bytes &&
               qw_proj_is_space_byte((unsigned char)left[i])) {
            i++;
        }
        while (j < right_bytes &&
               qw_proj_is_space_byte((unsigned char)right[j])) {
            j++;
        }
        if (i >= left_bytes || j >= right_bytes) {
            return i >= left_bytes && j >= right_bytes;
        }
        if (left[i] != right[j]) {
            return 0;
        }
        i++;
        j++;
    }
}

/* Recovers TeX word glue (and any other legacy spacing) for one horizontal
 * LTR line: legacy runs whose centre lies in the line box are concatenated
 * left to right and adopted when their non-space characters match the K1 line
 * text. Legacy word-gap insertion then becomes the line's spaces while the
 * order, visibility, duplicate and ActualText semantics stay with K1 and the
 * page analysis. */
static QwStatus qw_proj_apply_legacy_spacing(QwBuffer *buffer,
                                              const QwPdfPageText *legacy,
                                              const QwPdfReadingLine *line) {
    const QwPdfTextRun **matched = NULL;
    size_t matched_count = 0u;
    size_t index;
    size_t insert_at;
    double margin = 2.0;
    QwBuffer overlay;
    int same;

    if (legacy == NULL || legacy->run_count == 0u || line == NULL ||
        buffer->size == 0u) {
        return QW_STATUS_OK;
    }
    if (line->writing_mode != QW_PDF_LAYOUT_WRITING_HORIZONTAL ||
        line->direction != QW_PDF_LAYOUT_DIRECTION_LTR ||
        (line->flags & (QW_PDF_READING_LINE_FLAG_RTL |
                        QW_PDF_READING_LINE_FLAG_VERTICAL)) != 0u) {
        return QW_STATUS_OK;
    }
    matched = (const QwPdfTextRun **)malloc(legacy->run_count *
                                            sizeof(QwPdfTextRun *));
    if (matched == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    for (index = 0u; index < legacy->run_count; index++) {
        const QwPdfTextRun *run = &legacy->runs[index];
        double center_x;
        double center_y;
        if (run->is_image || run->text == NULL || run->text[0] == '\0') {
            continue;
        }
        center_x = (run->bbox.x0 + run->bbox.x1) * 0.5;
        center_y = (run->bbox.y0 + run->bbox.y1) * 0.5;
        if (center_x < line->bbox.x0 - margin ||
            center_x > line->bbox.x1 + margin ||
            center_y < line->bbox.y0 - margin ||
            center_y > line->bbox.y1 + margin) {
            continue;
        }
        /* Insertion sort by left edge (run counts per line are tiny). */
        insert_at = matched_count;
        while (insert_at > 0u &&
               matched[insert_at - 1u]->bbox.x0 > run->bbox.x0) {
            matched[insert_at] = matched[insert_at - 1u];
            insert_at--;
        }
        matched[insert_at] = run;
        matched_count++;
    }
    if (matched_count == 0u) {
        free(matched);
        return QW_STATUS_OK;
    }
    qw_buffer_init(&overlay);
    for (index = 0u; index < matched_count; index++) {
        if (qw_buffer_append_cstr(&overlay, matched[index]->text) !=
            QW_STATUS_OK) {
            qw_buffer_free(&overlay);
            free(matched);
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
    }
    free(matched);
    {
        size_t start;
        size_t end;
        qw_proj_trim_bounds((const char *)overlay.data, overlay.size, &start,
                            &end);
        same = start < end &&
               qw_proj_same_without_spaces(
                   (const char *)overlay.data + start, end - start,
                   (const char *)buffer->data, buffer->size);
        if (same) {
            buffer->size = 0u;
            if (qw_buffer_append(buffer, overlay.data + start, end - start) !=
                QW_STATUS_OK) {
                qw_buffer_free(&overlay);
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
        }
    }
    qw_buffer_free(&overlay);
    return QW_STATUS_OK;
}

/* --------------------------------------------------------- line records --- */

void qw_proj_lines_free(QwProjLines *lines) {
    size_t i;
    if (lines == NULL) {
        return;
    }
    if (lines->text != NULL) {
        for (i = 0; i < lines->count; i++) {
            free(lines->text[i]);
        }
        free(lines->text);
    }
    free(lines->bytes);
    free(lines->style);
    free(lines->script);
    memset(lines, 0, sizeof(*lines));
}

QwStatus qw_proj_build_lines(QwProjLines *lines,
                                    const QwPdfReadingOrder *order,
                                    const QwProjClusters *clusters,
                                    const QwPdfLayoutSnapshot *layout,
                                    const QwPdfPageAnalysis *analysis,
                                    const QwPdfPageText *legacy) {
    size_t line_count = qw_pdf_reading_order_line_count(order);
    size_t index;

    memset(lines, 0, sizeof(*lines));
    lines->count = line_count;
    if (line_count > 0u) {
        lines->text = (char **)calloc(line_count, sizeof(char *));
        lines->bytes = (size_t *)calloc(line_count, sizeof(size_t));
        lines->style = (QwProjStyle *)calloc(line_count, sizeof(QwProjStyle));
        lines->script = (size_t *)calloc(line_count, sizeof(size_t));
    }
    if (line_count > 0u &&
        (lines->text == NULL || lines->bytes == NULL ||
         lines->style == NULL || lines->script == NULL)) {
        qw_proj_lines_free(lines);
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }

    for (index = 0; index < line_count; index++) {
        const QwPdfReadingLine *line = qw_pdf_reading_order_line(order, index);
        QwProjStyle style;
        QwBuffer buffer;
        double max_size = 0.0;
        size_t script = 0u;
        size_t offset;

        memset(&style, 0, sizeof(style));
        if (line == NULL) {
            continue;
        }
        /* First pass: maximum selected glyph size on the line. */
        for (offset = 0u; offset < line->cluster_count; offset++) {
            uint32_t cid;
            const QwPdfLayoutCluster *k1;
            const QwPdfLayoutGlyph *glyph;
            double size;
            size_t position = line->cluster_first + offset;
            cid = qw_pdf_reading_order_cluster(order, position);
            if (cid >= clusters->count || clusters->selected[cid] == 0u ||
                layout == NULL) {
                continue;
            }
            k1 = qw_pdf_layout_cluster(layout, cid);
            if (k1 == NULL || k1->glyph_count == 0u) {
                continue;
            }
            glyph = qw_pdf_layout_glyph(layout, k1->glyph_first);
            if (glyph == NULL) {
                continue;
            }
            size = hypot(glyph->matrix.a, glyph->matrix.b);
            if (size <= 0.0) {
                size = hypot(glyph->matrix.c, glyph->matrix.d);
            }
            if (size > max_size) {
                max_size = size;
            }
        }
        qw_buffer_init(&buffer);
        for (offset = 0u; offset < line->cluster_count; offset++) {
            uint32_t cid;
            const QwPdfClusterAnalysis *ca;
            const QwPdfLayoutCluster *k1;
            size_t position = line->cluster_first + offset;
            if (clusters->text[position] != NULL) {
                (void)qw_buffer_append(&buffer, clusters->text[position],
                                       clusters->length[position]);
            }
            cid = qw_pdf_reading_order_cluster(order, position);
            if (cid >= clusters->count || clusters->selected[cid] == 0u ||
                layout == NULL) {
                continue;
            }
            ca = clusters->analysis_index != NULL &&
                         clusters->analysis_index[cid] < clusters->analysis_count
                     ? qw_pdf_page_analysis_cluster(
                           analysis, clusters->analysis_index[cid])
                     : NULL;
            k1 = qw_pdf_layout_cluster(layout, cid);
            if (k1 == NULL || k1->glyph_count == 0u) {
                continue;
            }
            {
                const QwPdfLayoutGlyph *glyph =
                    qw_pdf_layout_glyph(layout, k1->glyph_first);
                const QwPdfLayoutFont *font;
                size_t name_length = 0u;
                double size;
                if (glyph == NULL) {
                    continue;
                }
                size = hypot(glyph->matrix.a, glyph->matrix.b);
                if (size <= 0.0) {
                    size = hypot(glyph->matrix.c, glyph->matrix.d);
                }
                if (max_size > 0.0 && size > 0.0 &&
                    size < max_size * 0.80) {
                    script++;
                }
                if (style.valid) {
                    continue;
                }
                font = qw_pdf_layout_font(layout, glyph->font);
                style.valid = 1;
                style.font_size = size;
                style.font_name =
                    font != NULL
                        ? qw_pdf_layout_font_base_name(layout, glyph->font,
                                                       &name_length)
                        : NULL;
                style.flags = qw_proj_font_flags(style.font_name);
                if (ca != NULL &&
                    (ca->cluster_flags &
                     QW_PDF_CLUSTER_FLAG_COLOR_UNKNOWN) == 0u) {
                    style.color = 0xFF000000u | (ca->fill_rgb & 0xFFFFFFu);
                }
            }
        }
        if (buffer.size > 0u) {
            QwStatus overlay_status =
                qw_proj_apply_legacy_spacing(&buffer, legacy, line);
            if (overlay_status != QW_STATUS_OK) {
                qw_buffer_free(&buffer);
                qw_proj_lines_free(lines);
                return overlay_status;
            }
        }
        lines->style[index] = style;
        lines->script[index] = script;
        if (buffer.size > 0u) {
            lines->text[index] = (char *)malloc(buffer.size + 1u);
            if (lines->text[index] == NULL) {
                qw_buffer_free(&buffer);
                qw_proj_lines_free(lines);
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            memcpy(lines->text[index], buffer.data, buffer.size);
            lines->text[index][buffer.size] = '\0';
            lines->bytes[index] = buffer.size;
        }
        qw_buffer_free(&buffer);
    }
    return QW_STATUS_OK;
}

/* -------------------------------------------------------- block records --- */

void qw_proj_blocks_free(QwProjBlock *blocks, size_t count) {
    size_t i;
    if (blocks == NULL) {
        return;
    }
    for (i = 0; i < count; i++) {
        size_t cell;
        free(blocks[i].text);
        if (blocks[i].cells != NULL) {
            for (cell = 0; cell < blocks[i].rows * blocks[i].cols; cell++) {
                free(blocks[i].cells[cell]);
            }
            free(blocks[i].cells);
        }
    }
    free(blocks);
}

static QwBlockKind qw_proj_flow_kind(QwPdfReadingBlockKind kind,
                                     int *heading_level) {
    *heading_level = 0;
    switch (kind) {
    case QW_PDF_READING_BLOCK_TITLE:
        *heading_level = 1;
        return QW_BLOCK_HEADING;
    case QW_PDF_READING_BLOCK_HEADING:
        *heading_level = 2;
        return QW_BLOCK_HEADING;
    case QW_PDF_READING_BLOCK_CAPTION:
        return QW_BLOCK_CAPTION;
    case QW_PDF_READING_BLOCK_TABLE:
        return QW_BLOCK_TABLE;
    case QW_PDF_READING_BLOCK_FOOTNOTE:
        return QW_BLOCK_FOOTNOTE;
    default:
        return QW_BLOCK_PARAGRAPH;
    }
}

static QwStatus qw_proj_build_table(QwProjBlock *block,
                                    const QwPdfReadingOrder *order,
                                    const QwProjLines *lines) {
    const QwPdfReadingBlock *src = block->src;
    size_t rows = src->paragraph_count;
    size_t cols = 0u;
    size_t row;
    size_t pi;

    for (pi = 0u; pi < rows; pi++) {
        const QwPdfReadingParagraph *paragraph =
            qw_pdf_reading_order_paragraph(order,
                                           src->paragraph_first + pi);
        if (paragraph != NULL && paragraph->line_count > cols) {
            cols = paragraph->line_count;
        }
    }
    if (rows == 0u || cols == 0u) {
        return QW_STATUS_OK;
    }
    block->cells = (char **)calloc(rows * cols, sizeof(char *));
    if (block->cells == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    block->rows = rows;
    block->cols = cols;
    for (row = 0u; row < rows; row++) {
        const QwPdfReadingParagraph *paragraph =
            qw_pdf_reading_order_paragraph(order,
                                           src->paragraph_first + row);
        size_t offset;
        if (paragraph == NULL) {
            continue;
        }
        for (offset = 0u; offset < paragraph->line_count; offset++) {
            size_t li = paragraph->line_first + offset;
            if (li >= lines->count || lines->text[li] == NULL) {
                continue;
            }
            block->cells[row * cols + offset] =
                (char *)malloc(lines->bytes[li] + 1u);
            if (block->cells[row * cols + offset] == NULL) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            memcpy(block->cells[row * cols + offset], lines->text[li],
                   lines->bytes[li] + 1u);
            block->has_text = 1;
        }
    }
    return QW_STATUS_OK;
}

QwStatus qw_proj_build_blocks(QwProjBlock **out_blocks,
                                     size_t *out_count,
                                     const QwPdfPage *page,
                                     const QwPdfReadingOrder *order,
                                     const QwProjLines *lines) {
    size_t block_count = qw_pdf_reading_order_block_count(order);
    QwProjBlock *blocks;
    size_t index;

    *out_blocks = NULL;
    *out_count = 0u;
    if (block_count == 0u) {
        return QW_STATUS_OK;
    }
    blocks = (QwProjBlock *)calloc(block_count, sizeof(QwProjBlock));
    if (blocks == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    for (index = 0u; index < block_count; index++) {
        const QwPdfReadingBlock *src =
            qw_pdf_reading_order_block(order, index);
        QwProjBlock *block = &blocks[index];
        if (src == NULL) {
            continue;
        }
        block->src = src;
        block->t14_kind = src->kind;
        block->bbox = qw_proj_ir_rect(page, src->bbox);
        block->flow_kind = qw_proj_flow_kind(src->kind, &block->heading_level);
        if (src->kind == QW_PDF_READING_BLOCK_TABLE) {
            QwStatus status;
            block->is_table = 1;
            status = qw_proj_build_table(block, order, lines);
            if (status != QW_STATUS_OK) {
                qw_proj_blocks_free(blocks, block_count);
                return status;
            }
            continue;
        }
        {
            QwBuffer buffer;
            size_t li;
            int have_style = 0;
            int previous_ended_hyphen = 0;
            qw_buffer_init(&buffer);
            for (li = src->line_first;
                 li < src->line_first + src->line_count && li < lines->count;
                 li++) {
                int hyphen = previous_ended_hyphen;
                int line_ends_hyphen = 0;
                if (lines->text[li] == NULL) {
                    continue;
                }
                if (li < qw_pdf_reading_order_line_count(order) &&
                    lines->text[li] != NULL) {
                    const QwPdfReadingLine *line =
                        qw_pdf_reading_order_line(order, li);
                    if (line != NULL &&
                        (line->flags & QW_PDF_READING_LINE_FLAG_HYPHEN_END) !=
                            0u) {
                        line_ends_hyphen = 1;
                    }
                }
                if (!line_ends_hyphen &&
                    ro_text_ends_hyphen(lines->text[li], lines->bytes[li])) {
                    line_ends_hyphen = 1;
                }
                if (qw_proj_append_piece(&buffer, lines->text[li],
                                         lines->bytes[li],
                                         hyphen) != QW_STATUS_OK) {
                    qw_buffer_free(&buffer);
                    qw_proj_blocks_free(blocks, block_count);
                    return QW_STATUS_ERR_OUT_OF_MEMORY;
                }
                previous_ended_hyphen = line_ends_hyphen;
                if (!have_style && lines->style[li].valid) {
                    block->style = lines->style[li];
                    have_style = 1;
                }
                if (lines->script[li] > 0u) {
                    block->has_script = 1;
                }
            }
            if (buffer.size > 0u) {
                block->text = (char *)malloc(buffer.size + 1u);
                if (block->text == NULL) {
                    qw_buffer_free(&buffer);
                    qw_proj_blocks_free(blocks, block_count);
                    return QW_STATUS_ERR_OUT_OF_MEMORY;
                }
                memcpy(block->text, buffer.data, buffer.size);
                block->text[buffer.size] = '\0';
                block->text_bytes = buffer.size;
                block->has_text = 1;
            }
            qw_buffer_free(&buffer);
        }
        if (src->kind == QW_PDF_READING_BLOCK_FORMULA) {
            if (src->copyable == 0 ||
                (src->flags &
                 QW_PDF_READING_BLOCK_FLAG_GEOMETRY_ONLY_FORMULA) != 0u) {
                block->geometry_only = 1;
                block->has_text = 0;
            }
        }
    }
    *out_blocks = blocks;
    *out_count = block_count;
    return QW_STATUS_OK;
}

/* ------------------------------------------------------- image records --- */

static int qw_proj_image_insertion(const QwProjBlock *blocks,
                                   size_t block_count,
                                   const QwBBox *image) {
    size_t index;
    for (index = 0u; index < block_count; index++) {
        if (blocks[index].bbox.y0 >= image->y1) {
            return (int)index;
        }
    }
    for (index = 0u; index < block_count; index++) {
        if (blocks[index].bbox.y0 >= image->y0) {
            return (int)index;
        }
    }
    return (int)block_count;
}

/* Real source images in paint order: legacy runs with a resource name (the
 * synthetic glyph images generated by the fidelity projection have none).
 * When those differ from the semantic image inventory the semantic count
 * is kept with metadata-only figures and a warning is recorded. */
QwStatus qw_proj_load_images(QwProjImage **out_images,
                                    size_t *out_count,
                                    const QwPdfPageText *legacy,
                                    const QwPdfPage *page,
                                    const QwPdfPageAnalysis *analysis,
                                    const QwPdfPageAnalysisInfo *ainfo,
                                    const QwProjBlock *blocks,
                                    size_t block_count, QwArena *arena,
                                    QwReport *report, size_t page_index) {
    QwProjImage *images = NULL;
    size_t real_count = 0u;
    size_t index;

    *out_images = NULL;
    *out_count = 0u;
    if (legacy != NULL) {
        for (index = 0u; index < legacy->run_count; index++) {
            const QwPdfTextRun *run = &legacy->runs[index];
            if (run->is_image && run->image_name != NULL) {
                real_count++;
            }
        }
    }
    if (real_count > 0u && real_count == (size_t)ainfo->image_count) {
        images = (QwProjImage *)calloc(real_count, sizeof(QwProjImage));
        if (images == NULL) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        real_count = 0u;
        for (index = 0u; index < legacy->run_count; index++) {
            const QwPdfTextRun *run = &legacy->runs[index];
            QwProjImage *image;
            if (!run->is_image || run->image_name == NULL) {
                continue;
            }
            image = &images[real_count++];
            image->bbox = run->bbox;
            qw_proj_to_ir_bbox(page, &image->bbox);
            image->insertion =
                (size_t)qw_proj_image_insertion(blocks, block_count,
                                                &image->bbox);
            image->name = qw_arena_strdup(arena, run->image_name);
            image->media_type =
                run->image_media_type != NULL
                    ? qw_arena_strdup(arena, run->image_media_type)
                    : NULL;
            image->data = run->image_data;
            image->size = run->image_size;
            image->pixel_width = run->image_width;
            image->pixel_height = run->image_height;
        }
        *out_images = images;
        *out_count = real_count;
        return QW_STATUS_OK;
    }
    if ((size_t)ainfo->image_count == 0u) {
        return QW_STATUS_OK;
    }
    if (report != NULL) {
        char message[192];
        char location[32];
        snprintf(location, sizeof(location), "page %zu", page_index + 1u);
        snprintf(message, sizeof(message),
                 "semantic image inventory counts %u real image(s); the "
                 "legacy projection supplied %zu named image paint(s); the "
                 "figures keep the semantic inventory geometry without "
                 "decoded payloads",
                 (unsigned)ainfo->image_count, real_count);
        (void)qw_report_add_warning(report,
                                    "pdf/provider/image_projection_fallback",
                                    message, location);
    }
    images = (QwProjImage *)calloc((size_t)ainfo->image_count,
                                   sizeof(QwProjImage));
    if (images == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    real_count = 0u;
    for (index = 0u; index < (size_t)ainfo->image_count; index++) {
        const QwPdfSemanticImage *semantic =
            qw_pdf_page_analysis_image(analysis, index);
        QwProjImage *image;
        if (semantic == NULL) {
            continue;
        }
        image = &images[real_count++];
        image->bbox = qw_proj_ir_rect(page, semantic->bbox);
        image->insertion = (size_t)qw_proj_image_insertion(blocks, block_count,
                                                           &image->bbox);
        image->name = semantic->resource_name != NULL
                          ? qw_arena_strdup(arena, semantic->resource_name)
                          : NULL;
        image->media_type = "image/png";
        image->pixel_width = semantic->pixel_width;
        image->pixel_height = semantic->pixel_height;
    }
    *out_images = images;
    *out_count = real_count;
    return QW_STATUS_OK;
}
