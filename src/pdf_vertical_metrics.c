/*
 * T09 vertical-writing metrics: /W2 and /DW2 parsing for CIDFonts.
 * See pdf_vertical_metrics.h for the model and the fallback rules.
 */

#include "pdf_vertical_metrics.h"

#include <math.h>
#include <string.h>

#define QW_PDF_DEFAULT_DW2_V1Y 880.0
#define QW_PDF_DEFAULT_DW2_W1Y (-1000.0)

static int vm_bad_argument(QwError *error) {
    if (error != NULL) {
        qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                     "pdf/vertical/invalid_argument",
                     "invalid vertical metrics arguments");
    }
    return (int)QW_STATUS_ERR_INVALID_ARGUMENT;
}

static int vm_oom(QwError *error) {
    if (error != NULL) {
        qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                     "pdf/vertical/out_of_memory",
                     "cannot allocate vertical layout metrics");
    }
    return (int)QW_STATUS_ERR_OUT_OF_MEMORY;
}

static int vm_push_entry(QwArena *arena, QwPdfW2Entry **entries,
                         size_t *count, size_t *capacity,
                         const QwPdfW2Entry *entry, QwError *error) {
    if (*count == *capacity) {
        size_t next = *capacity ? *capacity * 2u : 8u;
        QwPdfW2Entry *grown;
        if (next > SIZE_MAX / sizeof(QwPdfW2Entry)) {
            return vm_oom(error);
        }
        grown = (QwPdfW2Entry *)qw_arena_alloc(arena, next * sizeof(*grown),
                                               sizeof(void *));
        if (grown == NULL) {
            return vm_oom(error);
        }
        if (*entries != NULL) {
            memcpy(grown, *entries, *count * sizeof(*grown));
        }
        *entries = grown;
        *capacity = next;
    }
    (*entries)[(*count)++] = *entry;
    return QW_STATUS_OK;
}

static int vm_number_ok(double value) {
    return isfinite(value) && value <= 1e9 && value >= -1e9;
}

static void vm_parse_dw2(QwPdfDocument *document, QwPdfObj *cidfont,
                         QwPdfVerticalMetrics *out) {
    QwPdfObj *dw2 = qw_pdf_resolve(
        document, qw_pdf_dict_get(document, cidfont, "DW2"));
    double v_y;
    double w1y;
    if (dw2 == NULL || dw2->kind != QW_PDF_ARRAY ||
        dw2->value.array.count < 2u) {
        return;
    }
    v_y = qw_pdf_obj_number(
        document, qw_pdf_array_get(document, dw2, 0u), QW_PDF_DEFAULT_DW2_V1Y);
    w1y = qw_pdf_obj_number(
        document, qw_pdf_array_get(document, dw2, 1u), QW_PDF_DEFAULT_DW2_W1Y);
    if (!vm_number_ok(v_y) || !vm_number_ok(w1y)) {
        return;
    }
    out->dw2_v1y = v_y;
    out->dw2_w1y = w1y;
    out->has_dw2 = 1;
}

static int vm_parse_w2(QwPdfDocument *document, QwPdfObj *cidfont,
                       QwArena *arena, QwPdfVerticalMetrics *out,
                       QwError *error) {
    QwPdfObj *w2 = qw_pdf_resolve(
        document, qw_pdf_dict_get(document, cidfont, "W2"));
    QwPdfW2Entry *entries = NULL;
    size_t count = 0u;
    size_t capacity = 0u;
    size_t index = 0u;
    size_t total;
    int status;

    if (w2 == NULL || w2->kind != QW_PDF_ARRAY) {
        return QW_STATUS_OK;
    }
    total = w2->value.array.count;
    while (index < total) {
        QwPdfObj *first_obj = qw_pdf_array_get(document, w2, index);
        QwPdfObj *next;
        QwPdfObj *last_obj;
        long long first;
        long long last;
        double w1y;
        double v1x;
        double v1y;
        QwPdfW2Entry entry;

        if (first_obj == NULL) {
            break;
        }
        first = qw_pdf_obj_int(document, first_obj, 0);
        index++;
        if (index >= total) {
            break;
        }
        next = qw_pdf_array_get(document, w2, index);
        if (next == NULL) {
            break;
        }
        if (next->kind == QW_PDF_ARRAY) {
            size_t item;
            size_t item_count = next->value.array.count;
            if (first < 0 || first > 0xFFFFFFFFLL) {
                index++;
                continue;
            }
            for (item = 0u; item + 2u < item_count; item += 3u) {
                w1y = qw_pdf_obj_number(
                    document, qw_pdf_array_get(document, next, item), 0.0);
                v1x = qw_pdf_obj_number(
                    document, qw_pdf_array_get(document, next, item + 1u), 0.0);
                v1y = qw_pdf_obj_number(
                    document, qw_pdf_array_get(document, next, item + 2u), 0.0);
                if (!vm_number_ok(w1y) || !vm_number_ok(v1x) ||
                    !vm_number_ok(v1y) ||
                    (uint64_t)first + (uint64_t)(item / 3u) > 0xFFFFFFFFull) {
                    continue;
                }
                entry.first = (uint32_t)(first + (long long)(item / 3u));
                entry.last = entry.first;
                entry.w1y = w1y;
                entry.v1x = v1x;
                entry.v1y = v1y;
                status = vm_push_entry(arena, &entries, &count, &capacity,
                                       &entry, error);
                if (status != QW_STATUS_OK) {
                    return status;
                }
            }
            index++;
            continue;
        }
        /* Range form: cfirst clast w1y v1x v1y. */
        if (index + 3u >= total) {
            break;
        }
        last_obj = next;
        last = qw_pdf_obj_int(document, last_obj, -1);
        w1y = qw_pdf_obj_number(
            document, qw_pdf_array_get(document, w2, index + 1u), 0.0);
        v1x = qw_pdf_obj_number(
            document, qw_pdf_array_get(document, w2, index + 2u), 0.0);
        v1y = qw_pdf_obj_number(
            document, qw_pdf_array_get(document, w2, index + 3u), 0.0);
        index += 4u;
        if (last < first || first < 0 || last > 0xFFFFFFFFLL ||
            !vm_number_ok(w1y) || !vm_number_ok(v1x) || !vm_number_ok(v1y)) {
            continue;
        }
        entry.first = (uint32_t)first;
        entry.last = (uint32_t)last;
        entry.w1y = w1y;
        entry.v1x = v1x;
        entry.v1y = v1y;
        status = vm_push_entry(arena, &entries, &count, &capacity, &entry,
                               error);
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
    out->w2_entries = entries;
    out->w2_count = count;
    return QW_STATUS_OK;
}

int qw_pdf_vertical_metrics_load(QwPdfDocument *document, QwPdfObj *font_dict,
                                 QwArena *arena, QwPdfVerticalMetrics *out,
                                 QwError *error) {
    QwPdfObj *font;
    QwPdfObj *subtype;
    const char *subtype_name;
    QwPdfObj *cidfont = NULL;
    int status;

    if (out == NULL) {
        return vm_bad_argument(error);
    }
    memset(out, 0, sizeof(*out));
    out->dw2_v1y = QW_PDF_DEFAULT_DW2_V1Y;
    out->dw2_w1y = QW_PDF_DEFAULT_DW2_W1Y;
    if (document == NULL || font_dict == NULL || arena == NULL) {
        return vm_bad_argument(error);
    }
    font = qw_pdf_resolve(document, font_dict);
    if (font == NULL ||
        (font->kind != QW_PDF_DICT && font->kind != QW_PDF_STREAM)) {
        return vm_bad_argument(error);
    }
    subtype = qw_pdf_dict_get(document, font, "Subtype");
    subtype_name = qw_pdf_obj_name(document, subtype);
    if (subtype_name == NULL || strcmp(subtype_name, "Type0") != 0) {
        out->fallback_defaults = 1;
        return QW_STATUS_OK;
    }
    out->is_type0 = 1;
    {
        QwPdfObj *descendants = qw_pdf_resolve(
            document, qw_pdf_dict_get(document, font, "DescendantFonts"));
        if (descendants != NULL && descendants->kind == QW_PDF_ARRAY) {
            QwPdfObj *first = qw_pdf_array_get(document, descendants, 0u);
            if (first != NULL && (first->kind == QW_PDF_DICT ||
                                  first->kind == QW_PDF_STREAM)) {
                cidfont = first;
            }
        }
    }
    if (cidfont == NULL) {
        out->fallback_defaults = 1;
        return QW_STATUS_OK;
    }
    vm_parse_dw2(document, cidfont, out);
    status = vm_parse_w2(document, cidfont, arena, out, error);
    if (status != QW_STATUS_OK) {
        return status;
    }
    return QW_STATUS_OK;
}

void qw_pdf_vertical_metric_lookup(const QwPdfVerticalMetrics *metrics,
                                   uint32_t cid, uint32_t code,
                                   double width_1000,
                                   QwPdfVerticalGlyphMetric *out) {
#ifdef QUIREWISE_PDF_USE_LAYOUT
    QwLayoutVerticalMetrics converted;
    QwLayoutVerticalMetric resolved;
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    if (metrics == NULL) {
        qwl_vertical_resolve(NULL, cid, code, width_1000, &resolved);
    } else {
        converted.is_composite = metrics->is_type0;
        converted.dw2_v1y = metrics->dw2_v1y;
        converted.dw2_w1y = metrics->dw2_w1y;
        converted.entries = metrics->w2_entries;
        converted.entry_count = metrics->w2_count;
        qwl_vertical_resolve(&converted, cid, code, width_1000, &resolved);
    }
    out->w1y = resolved.w1y;
    out->v1x = resolved.v1x;
    out->v1y = resolved.v1y;
    out->v1x_from_width = resolved.v1x_from_width;
    out->source = (QwPdfVerticalMetricSource)resolved.source;
#else
    uint32_t key;
    size_t index;

    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->w1y = QW_PDF_DEFAULT_DW2_W1Y;
    out->v1x = width_1000 / 2.0;
    out->v1y = QW_PDF_DEFAULT_DW2_V1Y;
    out->v1x_from_width = 1;
    out->source = QW_PDF_VERTICAL_METRIC_NONE;
    if (metrics == NULL) {
        return;
    }
    out->w1y = metrics->dw2_w1y;
    out->v1y = metrics->dw2_v1y;
    out->source = metrics->is_type0 ? QW_PDF_VERTICAL_METRIC_DW2
                                    : QW_PDF_VERTICAL_METRIC_NONE;
    if (!metrics->is_type0) {
        return;
    }
    key = cid != QW_PDF_LAYOUT_NO_CID ? cid : code;
    for (index = 0u; index < metrics->w2_count; ++index) {
        const QwPdfW2Entry *entry = &metrics->w2_entries[index];
        if (key >= entry->first && key <= entry->last) {
            out->w1y = entry->w1y;
            out->v1x = entry->v1x;
            out->v1y = entry->v1y;
            out->v1x_from_width = 0;
            out->source = QW_PDF_VERTICAL_METRIC_W2_ARRAY;
            return;
        }
    }
#endif
}

const char *qw_pdf_vertical_metric_source_name(
    QwPdfVerticalMetricSource source) {
#ifdef QUIREWISE_PDF_USE_LAYOUT
    return qwl_vertical_source_name((QwLayoutVerticalSource)source);
#else
    switch (source) {
    case QW_PDF_VERTICAL_METRIC_W2_ARRAY:
        return "w2_array";
    case QW_PDF_VERTICAL_METRIC_DW2:
        return "dw2";
    case QW_PDF_VERTICAL_METRIC_NONE:
    default:
        return "none";
    }
#endif
}
