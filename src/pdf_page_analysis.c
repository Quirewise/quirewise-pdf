/*
 * T13 page analysis: entry point, owned result storage, geometry helpers and
 * public accessors. See pdf_page_analysis.h for the contract and
 * pdf_page_analysis_internal.h for the pipeline.
 */

#include "pdf_page_analysis_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* --------------------------------------------------------- arena helpers --- */

void *t13_arena_grow(QwArena *arena, void *old, size_t *capacity,
                     size_t element_size, size_t count, int *failed) {
    size_t needed;
    size_t next;
    void *grown;

    if (failed == NULL || capacity == NULL || element_size == 0u) {
        return old;
    }
    if (count <= *capacity) {
        return old;
    }
    next = *capacity == 0u ? 8u : *capacity;
    while (next < count) {
        if (next > (size_t)-1 / 2u) {
            *failed = 1;
            return old;
        }
        next *= 2u;
    }
    if (next > (size_t)-1 / element_size) {
        *failed = 1;
        return old;
    }
    needed = next * element_size;
    grown = qw_arena_alloc(arena, needed, 8u);
    if (grown == NULL) {
        *failed = 1;
        return old;
    }
    if (old != NULL && *capacity > 0u) {
        memcpy(grown, old, *capacity * element_size);
    }
    *capacity = next;
    return grown;
}

char *t13_arena_strdup(QwArena *arena, const char *text) {
    size_t length;
    char *copy;

    if (arena == NULL || text == NULL) {
        return NULL;
    }
    length = strlen(text);
    copy = (char *)qw_arena_alloc(arena, length + 1u, 1u);
    if (copy == NULL) {
        return NULL;
    }
    memcpy(copy, text, length + 1u);
    return copy;
}

/* ------------------------------------------------------------ result adds --- */

char *t13_result_strdup(QwPdfPageAnalysis *result, const char *text) {
    char *copy;
    size_t length;
    char **grown;
    size_t next_cap;

    if (result == NULL || text == NULL) {
        return NULL;
    }
    length = strlen(text);
    copy = (char *)malloc(length + 1u);
    if (copy == NULL) {
        return NULL;
    }
    memcpy(copy, text, length + 1u);
    if (result->string_count == result->string_cap) {
        next_cap = result->string_cap == 0u ? 16u : result->string_cap * 2u;
        grown = (char **)realloc(result->strings,
                                 next_cap * sizeof(*result->strings));
        if (grown == NULL) {
            free(copy);
            return NULL;
        }
        result->strings = grown;
        result->string_cap = next_cap;
    }
    result->strings[result->string_count++] = copy;
    return copy;
}

int t13_result_add_actual(QwPdfPageAnalysis *result,
                          const QwPdfActualTextSpan *span) {
    QwPdfActualTextSpan copy;
    size_t next_cap;

    if (result == NULL || span == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (result->actual_count >= T13_MAX_ACTUAL) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (result->actual_count == result->actual_cap) {
        next_cap = result->actual_cap == 0u ? 8u : result->actual_cap * 2u;
        {
            QwPdfActualTextSpan *grown = (QwPdfActualTextSpan *)realloc(
                result->actual, next_cap * sizeof(*result->actual));
            if (grown == NULL) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            result->actual = grown;
            result->actual_cap = next_cap;
        }
    }
    copy = *span;
    copy.tag = span->tag != NULL ? t13_result_strdup(result, span->tag) : NULL;
    copy.text = t13_result_strdup(result, span->text != NULL ? span->text : "");
    if (copy.text == NULL || (span->tag != NULL && copy.tag == NULL)) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    result->actual[result->actual_count++] = copy;
    return QW_STATUS_OK;
}

int t13_result_add_element(QwPdfPageAnalysis *result,
                           const QwPdfStructElement *element,
                           uint32_t *out_index) {
    QwPdfStructElement copy;
    size_t next_cap;

    if (result == NULL || element == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (result->element_count == result->element_cap) {
        next_cap = result->element_cap == 0u ? 8u : result->element_cap * 2u;
        {
            QwPdfStructElement *grown = (QwPdfStructElement *)realloc(
                result->elements, next_cap * sizeof(*result->elements));
            if (grown == NULL) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            result->elements = grown;
            result->element_cap = next_cap;
        }
    }
    copy = *element;
    copy.tag = element->tag != NULL ? t13_result_strdup(result, element->tag)
                                    : NULL;
    copy.actual_text = element->actual_text != NULL
                           ? t13_result_strdup(result, element->actual_text)
                           : NULL;
    if ((element->tag != NULL && copy.tag == NULL) ||
        (element->actual_text != NULL && copy.actual_text == NULL)) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (out_index != NULL) {
        *out_index = (uint32_t)result->element_count;
    }
    result->elements[result->element_count++] = copy;
    return QW_STATUS_OK;
}

int t13_result_add_element_mcid(QwPdfPageAnalysis *result, uint32_t mcid) {
    size_t next_cap;

    if (result == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (result->element_mcid_count == result->element_mcid_cap) {
        next_cap = result->element_mcid_cap == 0u
                       ? 16u
                       : result->element_mcid_cap * 2u;
        {
            uint32_t *grown = (uint32_t *)realloc(
                result->element_mcids, next_cap * sizeof(*result->element_mcids));
            if (grown == NULL) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            result->element_mcids = grown;
            result->element_mcid_cap = next_cap;
        }
    }
    result->element_mcids[result->element_mcid_count++] = mcid;
    return QW_STATUS_OK;
}

int t13_result_add_mcid(QwPdfPageAnalysis *result,
                        const QwPdfMcidInfo *info) {
    size_t next_cap;

    if (result == NULL || info == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (result->mcid_count == result->mcid_cap) {
        next_cap = result->mcid_cap == 0u ? 8u : result->mcid_cap * 2u;
        {
            QwPdfMcidInfo *grown = (QwPdfMcidInfo *)realloc(
                result->mcids, next_cap * sizeof(*result->mcids));
            if (grown == NULL) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            result->mcids = grown;
            result->mcid_cap = next_cap;
        }
    }
    result->mcids[result->mcid_count++] = *info;
    return QW_STATUS_OK;
}

int t13_result_add_conflict(QwPdfPageAnalysis *result,
                            const QwPdfStructConflict *conflict,
                            const char *detail) {
    QwPdfStructConflict copy;
    size_t next_cap;

    if (result == NULL || conflict == NULL || conflict->code == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (result->conflict_count >= T13_MAX_CONFLICTS) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (result->conflict_count == result->conflict_cap) {
        next_cap = result->conflict_cap == 0u ? 8u : result->conflict_cap * 2u;
        {
            QwPdfStructConflict *grown = (QwPdfStructConflict *)realloc(
                result->conflicts, next_cap * sizeof(*result->conflicts));
            if (grown == NULL) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            result->conflicts = grown;
            result->conflict_cap = next_cap;
        }
    }
    copy = *conflict;
    copy.code = t13_result_strdup(result, conflict->code);
    copy.detail = t13_result_strdup(result, detail != NULL ? detail : "");
    if (copy.code == NULL || copy.detail == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    result->conflicts[result->conflict_count++] = copy;
    return QW_STATUS_OK;
}

int t13_result_add_group(QwPdfPageAnalysis *result,
                         const QwPdfDuplicateGroup *group) {
    QwPdfDuplicateGroup copy;
    size_t next_cap;

    if (result == NULL || group == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (result->group_count >= T13_MAX_DUPLICATE_GROUPS) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (result->group_count == result->group_cap) {
        next_cap = result->group_cap == 0u ? 8u : result->group_cap * 2u;
        {
            QwPdfDuplicateGroup *grown = (QwPdfDuplicateGroup *)realloc(
                result->groups, next_cap * sizeof(*result->groups));
            if (grown == NULL) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            result->groups = grown;
            result->group_cap = next_cap;
        }
    }
    copy = *group;
    copy.text = t13_result_strdup(result, group->text != NULL ? group->text
                                                              : "");
    if (copy.text == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    result->groups[result->group_count++] = copy;
    return QW_STATUS_OK;
}

void t13_result_destroy_internal(QwPdfPageAnalysis *result) {
    size_t index;

    if (result == NULL) {
        return;
    }
    if (result->semantic != NULL) {
        qw_pdf_semantic_result_destroy(result->semantic);
    }
    for (index = 0u; index < result->string_count; ++index) {
        free(result->strings[index]);
    }
    free(result->strings);
    for (index = 0u; index < 32u; ++index) {
        free(result->copy_text[index]);
    }
    free(result->diagnostics);
    free(result->clusters);
    free(result->actual);
    free(result->elements);
    free(result->element_mcids);
    free(result->element_actual_span);
    free(result->mcid_parent_mismatch);
    free(result->mcids);
    free(result->conflicts);
    free(result->groups);
    free(result->cluster_actual);
    free(result->cluster_scan_span);
    free(result->cluster_effective_class);
    free(result);
}

/* ------------------------------------------------------------- geometry --- */

int t13_rect_valid(const QwPdfLayoutRect *rect) {
    return rect != NULL && isfinite(rect->x0) && isfinite(rect->y0) &&
           isfinite(rect->x1) && isfinite(rect->y1) &&
           rect->x1 > rect->x0 && rect->y1 > rect->y0;
}

int t13_rect_contains_point(const QwPdfLayoutRect *rect, double x, double y) {
    return rect != NULL && x >= rect->x0 && x <= rect->x1 && y >= rect->y0 &&
           y <= rect->y1;
}

double t13_rect_intersection_area(const QwPdfLayoutRect *a,
                                  const QwPdfLayoutRect *b) {
    double x0;
    double y0;
    double x1;
    double y1;

    if (!t13_rect_valid(a) || !t13_rect_valid(b)) {
        return 0.0;
    }
    x0 = a->x0 > b->x0 ? a->x0 : b->x0;
    y0 = a->y0 > b->y0 ? a->y0 : b->y0;
    x1 = a->x1 < b->x1 ? a->x1 : b->x1;
    y1 = a->y1 < b->y1 ? a->y1 : b->y1;
    if (x1 <= x0 || y1 <= y0) {
        return 0.0;
    }
    return (x1 - x0) * (y1 - y0);
}

void t13_quad_bounds(const QwPdfLayoutQuad *quad, QwPdfLayoutRect *out) {
    int i;

    if (quad == NULL || out == NULL) {
        return;
    }
    out->x0 = out->x1 = quad->corner[0].x;
    out->y0 = out->y1 = quad->corner[0].y;
    for (i = 1; i < 4; ++i) {
        double x = quad->corner[i].x;
        double y = quad->corner[i].y;
        if (x < out->x0) out->x0 = x;
        if (x > out->x1) out->x1 = x;
        if (y < out->y0) out->y0 = y;
        if (y > out->y1) out->y1 = y;
    }
}

double t13_quad_area(const QwPdfLayoutQuad *quad) {
    double sum = 0.0;
    int i;

    if (quad == NULL) {
        return 0.0;
    }
    for (i = 0; i < 4; ++i) {
        int next = (i + 1) % 4;
        sum += quad->corner[i].x * quad->corner[next].y -
               quad->corner[next].x * quad->corner[i].y;
    }
    return fabs(sum) * 0.5;
}

typedef struct T13Point {
    double x;
    double y;
} T13Point;

static size_t t13_clip_edge(const T13Point *in, size_t count, T13Point *out,
                            int edge, double value) {
    size_t i;
    size_t produced = 0u;

    for (i = 0u; i < count; ++i) {
        T13Point a = in[i];
        T13Point b = in[(i + 1u) % count];
        double av;
        double bv;
        int a_in;
        int b_in;
        switch (edge) {
        case 0: av = a.x; bv = b.x; break; /* x >= value */
        case 1: av = -a.x; bv = -b.x; break; /* x <= value */
        case 2: av = a.y; bv = b.y; break; /* y >= value */
        default: av = -a.y; bv = -b.y; break; /* y <= value */
        }
        a_in = av >= value;
        b_in = bv >= value;
        if (a_in) {
            out[produced++] = a;
        }
        if (a_in != b_in) {
            double denom = av - bv;
            double t = denom != 0.0 ? (av - value) / denom : 0.0;
            T13Point p;
            p.x = a.x + (b.x - a.x) * t;
            p.y = a.y + (b.y - a.y) * t;
            out[produced++] = p;
        }
    }
    return produced;
}

double t13_quad_rect_area(const QwPdfLayoutQuad *quad,
                          const QwPdfLayoutRect *rect) {
    T13Point buffer_a[12];
    T13Point buffer_b[12];
    size_t count;
    int i;
    double area = 0.0;

    if (quad == NULL || !t13_rect_valid(rect)) {
        return 0.0;
    }
    count = 4u;
    for (i = 0; i < 4; ++i) {
        buffer_a[i].x = quad->corner[i].x;
        buffer_a[i].y = quad->corner[i].y;
    }
    count = t13_clip_edge(buffer_a, count, buffer_b, 0, rect->x0);
    count = t13_clip_edge(buffer_b, count, buffer_a, 1, -rect->x1);
    count = t13_clip_edge(buffer_a, count, buffer_b, 2, rect->y0);
    count = t13_clip_edge(buffer_b, count, buffer_a, 3, -rect->y1);
    if (count < 3u) {
        return 0.0;
    }
    for (i = 0; i < (int)count; ++i) {
        size_t next = ((size_t)i + 1u) % count;
        area += buffer_a[i].x * buffer_a[next].y -
                buffer_a[next].x * buffer_a[i].y;
    }
    return fabs(area) * 0.5;
}

/* ------------------------------------------------------------ diagnostics --- */

static int t13_add_diagnostic(QwPdfPageAnalysis *result, const QwWarning *w) {
    QwWarning *grown;
    QwWarning copy;

    if (result == NULL || w == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    grown = (QwWarning *)realloc(result->diagnostics,
                                 (result->diagnostic_count + 1u) *
                                     sizeof(*result->diagnostics));
    if (grown == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    result->diagnostics = grown;
    memset(&copy, 0, sizeof(copy));
    copy.code = w->code != NULL ? t13_result_strdup(result, w->code) : NULL;
    copy.message =
        w->message != NULL ? t13_result_strdup(result, w->message) : NULL;
    copy.location =
        w->location != NULL ? t13_result_strdup(result, w->location) : NULL;
    if ((w->code != NULL && copy.code == NULL) ||
        (w->message != NULL && copy.message == NULL) ||
        (w->location != NULL && copy.location == NULL)) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    result->diagnostics[result->diagnostic_count++] = copy;
    return QW_STATUS_OK;
}

static int t13_copy_semantic_diagnostics(QwPdfPageAnalysis *result) {
    size_t count = qw_pdf_semantic_diagnostic_count(result->semantic);
    size_t index;

    for (index = 0u; index < count; ++index) {
        const QwWarning *w = qw_pdf_semantic_diagnostic(result->semantic, index);
        int status = t13_add_diagnostic(result, w);
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
    return QW_STATUS_OK;
}

static int t13_copy_own_diagnostics(QwPdfPageAnalysis *result,
                                    QwReport *own_report, QwReport *caller) {
    size_t count = qw_report_warning_count(own_report);
    size_t index;

    for (index = 0u; index < count; ++index) {
        const QwWarning *w = qw_report_warning(own_report, index);
        int status;
        if (w == NULL) {
            continue;
        }
        if (caller != NULL) {
            (void)qw_report_add_warning(caller, w->code, w->message,
                                        w->location);
        }
        status = t13_add_diagnostic(result, w);
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
    return QW_STATUS_OK;
}

/* ---------------------------------------------------------- public entry --- */

static void t13_set_error(QwError *error, QwStatus status, const char *code,
                          const char *message) {
    if (error != NULL) {
        qw_error_set(error, status, code, message);
    }
}

int qw_pdf_analyze_page(QwPdfDocument *document, const QwPdfPage *page,
                        QwArena *arena, unsigned flags, QwReport *report,
                        QwPdfPageAnalysis **out_analysis, QwError *error) {
    QwPdfSemanticResult *semantic = NULL;
    QwPdfPageAnalysis *result = NULL;
    QwReport *own_report = NULL;
    T13Scan scan;
    QwError local_error;
    QwStatus status;
    size_t page_count;
    size_t page_index = 0u;
    int found = 0;
    unsigned semantic_flags;

    if (out_analysis == NULL) {
        t13_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                      QW_PDF_PAGE_ANALYSIS_ERROR_INVALID_ARGUMENT,
                      "missing analysis output");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_analysis = NULL;
    if (document == NULL || page == NULL || arena == NULL) {
        t13_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                      QW_PDF_PAGE_ANALYSIS_ERROR_INVALID_ARGUMENT,
                      "document, page and arena are required");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if ((flags & ~(unsigned)QW_PDF_TEXT_SKIP_GLYPH_IMAGES) != 0u) {
        t13_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                      QW_PDF_PAGE_ANALYSIS_ERROR_INVALID_ARGUMENT,
                      "unknown page analysis flag");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    page_count = qw_pdf_page_count(document);
    {
        size_t index;
        for (index = 0u; index < page_count; ++index) {
            if (qw_pdf_page(document, index) == page) {
                page_index = index;
                found = 1;
                break;
            }
        }
    }
    if (!found) {
        t13_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                      QW_PDF_PAGE_ANALYSIS_ERROR_INVALID_ARGUMENT,
                      "page does not belong to the document");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }

    semantic_flags = (flags & QW_PDF_TEXT_SKIP_GLYPH_IMAGES) != 0u
                         ? (unsigned)QW_PDF_TEXT_SKIP_GLYPH_IMAGES
                         : 0u;
    qw_error_clear(&local_error);
    status = qw_pdf_extract_semantic(document, page, arena, semantic_flags,
                                     report, &semantic, &local_error);
    if (status != QW_STATUS_OK) {
        if (error != NULL) {
            *error = local_error;
        }
        return status;
    }

    own_report = qw_report_create();
    if (own_report == NULL) {
        qw_pdf_semantic_result_destroy(semantic);
        t13_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                      QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                      "cannot allocate the analysis report");
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }

    result = (QwPdfPageAnalysis *)calloc(1u, sizeof(*result));
    if (result == NULL) {
        qw_report_destroy(own_report);
        qw_pdf_semantic_result_destroy(semantic);
        t13_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                      QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                      "cannot allocate the page analysis result");
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    result->semantic = semantic;
    result->layout = qw_pdf_semantic_layout(semantic);
    result->info.struct_size = sizeof(result->info);
    result->info.model_version_major = QW_PDF_PAGE_ANALYSIS_MODEL_VERSION_MAJOR;
    result->info.model_version_minor = QW_PDF_PAGE_ANALYSIS_MODEL_VERSION_MINOR;
    result->info.model_version_patch = QW_PDF_PAGE_ANALYSIS_MODEL_VERSION_PATCH;
    result->info.abi_version = QW_PDF_PAGE_ANALYSIS_ABI_VERSION;
    result->info.page_index = (uint32_t)page_index;
    result->info.page_count = (uint32_t)page_count;

    /* Page boxes mirror the K1 page_info normalisation. They are needed even
     * when the page has no text (layout == NULL). */
    result->media_box.x0 = page->media_x0;
    result->media_box.y0 = page->media_y0;
    result->media_box.x1 = page->media_x1;
    result->media_box.y1 = page->media_y1;
    if (!(result->media_box.x1 > result->media_box.x0)) {
        double a = result->media_box.x0;
        result->media_box.x0 = result->media_box.x1;
        result->media_box.x1 = a;
    }
    if (!(result->media_box.y1 > result->media_box.y0)) {
        double a = result->media_box.y0;
        result->media_box.y0 = result->media_box.y1;
        result->media_box.y1 = a;
    }
    result->media_valid = t13_rect_valid(&result->media_box);
    if (page->has_crop && page->crop_x1 > page->crop_x0 &&
        page->crop_y1 > page->crop_y0) {
        result->crop_box.x0 = page->crop_x0;
        result->crop_box.y0 = page->crop_y0;
        result->crop_box.x1 = page->crop_x1;
        result->crop_box.y1 = page->crop_y1;
    } else {
        result->crop_box = result->media_box;
    }
    result->view_area =
        t13_rect_intersection_area(&result->media_box, &result->crop_box);

    t13_scan_init(&scan, document, page, arena);
    status = t13_scan_page(document, page, arena, &scan, own_report,
                           &local_error);
    if (status != QW_STATUS_OK) {
        t13_result_destroy_internal(result);
        qw_report_destroy(own_report);
        if (error != NULL) {
            *error = local_error;
        }
        return status;
    }
    if (!result->media_valid || scan.incomplete) {
        result->info.flags2 |= QW_PDF_PAGE_FLAG2_ANALYSIS_INCOMPLETE;
    }
    if (scan.oc_partial) {
        result->info.flags2 |= QW_PDF_PAGE_FLAG2_OC_PARTIAL;
    }
    if (scan.clip_approx_seen) {
        result->info.flags2 |= QW_PDF_PAGE_FLAG2_CLIP_APPROXIMATED;
    }

    status = t13_structure_analyze(result, document, page, (uint32_t)page_index,
                                   arena, own_report, &scan, &local_error);
    if (status != QW_STATUS_OK) {
        t13_result_destroy_internal(result);
        qw_report_destroy(own_report);
        if (error != NULL) {
            *error = local_error;
        }
        return status;
    }
    status = t13_classify_clusters(result, &scan, arena, own_report,
                                   &local_error);
    if (status != QW_STATUS_OK) {
        t13_result_destroy_internal(result);
        qw_report_destroy(own_report);
        if (error != NULL) {
            *error = local_error;
        }
        return status;
    }
    status = t13_finalize_mcids(result, &scan, arena, (uint32_t)page_index,
                                &local_error);
    if (status != QW_STATUS_OK) {
        t13_result_destroy_internal(result);
        qw_report_destroy(own_report);
        if (error != NULL) {
            *error = local_error;
        }
        return status;
    }
    status = t13_detect_duplicates(result, &scan, arena, &local_error);
    if (status != QW_STATUS_OK) {
        t13_result_destroy_internal(result);
        qw_report_destroy(own_report);
        if (error != NULL) {
            *error = local_error;
        }
        return status;
    }
    status = t13_build_copy(result, arena, &local_error);
    if (status != QW_STATUS_OK) {
        t13_result_destroy_internal(result);
        qw_report_destroy(own_report);
        if (error != NULL) {
            *error = local_error;
        }
        return status;
    }
    status = t13_build_summary(result, &scan, arena, &local_error);
    if (status != QW_STATUS_OK) {
        t13_result_destroy_internal(result);
        qw_report_destroy(own_report);
        if (error != NULL) {
            *error = local_error;
        }
        return status;
    }
    status = t13_copy_semantic_diagnostics(result);
    if (status == QW_STATUS_OK) {
        status = t13_copy_own_diagnostics(result, own_report, report);
    }
    qw_report_destroy(own_report);
    if (status != QW_STATUS_OK) {
        t13_result_destroy_internal(result);
        t13_set_error(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                      QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                      "cannot copy page analysis diagnostics");
        return status;
    }
    result->info.diagnostic_count = (uint32_t)result->diagnostic_count;
    *out_analysis = result;
    return QW_STATUS_OK;
}

void qw_pdf_page_analysis_destroy(QwPdfPageAnalysis *analysis) {
    t13_result_destroy_internal(analysis);
}

/* ------------------------------------------------------------- accessors --- */

QwStatus qw_pdf_page_analysis_info(const QwPdfPageAnalysis *analysis,
                                   QwPdfPageAnalysisInfo *out_info) {
    if (out_info != NULL) {
        memset(out_info, 0, sizeof(*out_info));
        out_info->struct_size = sizeof(*out_info);
    }
    if (analysis == NULL || out_info == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_info = analysis->info;
    out_info->struct_size = sizeof(*out_info);
    return QW_STATUS_OK;
}

const QwPdfSemanticResult *qw_pdf_page_analysis_semantic(
    const QwPdfPageAnalysis *analysis) {
    return analysis != NULL ? analysis->semantic : NULL;
}

const QwPdfLayoutSnapshot *qw_pdf_page_analysis_layout(
    const QwPdfPageAnalysis *analysis) {
    return analysis != NULL ? analysis->layout : NULL;
}

size_t qw_pdf_page_analysis_image_count(const QwPdfPageAnalysis *analysis) {
    return analysis != NULL
               ? qw_pdf_semantic_image_count(analysis->semantic)
               : 0u;
}

const QwPdfSemanticImage *qw_pdf_page_analysis_image(
    const QwPdfPageAnalysis *analysis, size_t index) {
    if (analysis == NULL) {
        return NULL;
    }
    return qw_pdf_semantic_image(analysis->semantic, index);
}

size_t qw_pdf_page_analysis_cluster_count(const QwPdfPageAnalysis *analysis) {
    return analysis != NULL ? analysis->cluster_count : 0u;
}

const QwPdfClusterAnalysis *qw_pdf_page_analysis_cluster(
    const QwPdfPageAnalysis *analysis, size_t index) {
    if (analysis == NULL || index >= analysis->cluster_count) {
        return NULL;
    }
    return &analysis->clusters[index];
}

size_t qw_pdf_page_analysis_actual_text_count(
    const QwPdfPageAnalysis *analysis) {
    return analysis != NULL ? analysis->actual_count : 0u;
}

const QwPdfActualTextSpan *qw_pdf_page_analysis_actual_text(
    const QwPdfPageAnalysis *analysis, size_t index) {
    if (analysis == NULL || index >= analysis->actual_count) {
        return NULL;
    }
    return &analysis->actual[index];
}

size_t qw_pdf_page_analysis_struct_element_count(
    const QwPdfPageAnalysis *analysis) {
    return analysis != NULL ? analysis->element_count : 0u;
}

const QwPdfStructElement *qw_pdf_page_analysis_struct_element(
    const QwPdfPageAnalysis *analysis, size_t index) {
    if (analysis == NULL || index >= analysis->element_count) {
        return NULL;
    }
    return &analysis->elements[index];
}

const uint32_t *qw_pdf_page_analysis_element_mcids(
    const QwPdfPageAnalysis *analysis, size_t element_index,
    uint32_t *out_count) {
    const QwPdfStructElement *element;

    if (out_count != NULL) {
        *out_count = 0u;
    }
    if (analysis == NULL || element_index >= analysis->element_count) {
        return NULL;
    }
    element = &analysis->elements[element_index];
    if (element->mcid_count == 0u) {
        return NULL;
    }
    if (out_count != NULL) {
        *out_count = element->mcid_count;
    }
    return &analysis->element_mcids[element->mcid_offset];
}

size_t qw_pdf_page_analysis_mcid_count(const QwPdfPageAnalysis *analysis) {
    return analysis != NULL ? analysis->mcid_count : 0u;
}

const QwPdfMcidInfo *qw_pdf_page_analysis_mcid(
    const QwPdfPageAnalysis *analysis, size_t index) {
    if (analysis == NULL || index >= analysis->mcid_count) {
        return NULL;
    }
    return &analysis->mcids[index];
}

size_t qw_pdf_page_analysis_conflict_count(
    const QwPdfPageAnalysis *analysis) {
    return analysis != NULL ? analysis->conflict_count : 0u;
}

const QwPdfStructConflict *qw_pdf_page_analysis_conflict(
    const QwPdfPageAnalysis *analysis, size_t index) {
    if (analysis == NULL || index >= analysis->conflict_count) {
        return NULL;
    }
    return &analysis->conflicts[index];
}

size_t qw_pdf_page_analysis_duplicate_group_count(
    const QwPdfPageAnalysis *analysis) {
    return analysis != NULL ? analysis->group_count : 0u;
}

const QwPdfDuplicateGroup *qw_pdf_page_analysis_duplicate_group(
    const QwPdfPageAnalysis *analysis, size_t index) {
    if (analysis == NULL || index >= analysis->group_count) {
        return NULL;
    }
    return &analysis->groups[index];
}

QwStatus qw_pdf_page_analysis_copy(const QwPdfPageAnalysis *analysis,
                                   unsigned copy_mask, const char **out_text,
                                   size_t *out_bytes) {
    unsigned slot;

    if (out_text != NULL) {
        *out_text = NULL;
    }
    if (out_bytes != NULL) {
        *out_bytes = 0u;
    }
    if (analysis == NULL || out_text == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    slot = copy_mask & 0x1Fu;
    *out_text = analysis->copy_text[slot] != NULL
                    ? analysis->copy_text[slot]
                    : "";
    if (out_bytes != NULL) {
        *out_bytes = analysis->copy_bytes[slot];
    }
    return QW_STATUS_OK;
}

size_t qw_pdf_page_analysis_diagnostic_count(
    const QwPdfPageAnalysis *analysis) {
    return analysis != NULL ? analysis->diagnostic_count : 0u;
}

const QwWarning *qw_pdf_page_analysis_diagnostic(
    const QwPdfPageAnalysis *analysis, size_t index) {
    if (analysis == NULL || index >= analysis->diagnostic_count) {
        return NULL;
    }
    return &analysis->diagnostics[index];
}

uint32_t qw_pdf_page_analysis_abi_version(void) {
    return QW_PDF_PAGE_ANALYSIS_ABI_VERSION;
}

const char *qw_pdf_page_analysis_model_version_string(void) {
    return "1.0.0";
}
