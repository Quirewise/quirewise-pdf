/*
 * T13 logical copy masks.
 *
 * Every cluster contributes its effective text (marked-content or structure
 * /ActualText once per span, otherwise its K1 Unicode scalars). Whitespace
 * clusters inherit the copy class of the nearest non-blank cluster and
 * contribute one U+0020 when that class (or BLANK) is selected. Unmapped
 * clusters contribute no characters; no replacement text is fabricated.
 *
 * The 32 possible copy masks are precomputed at analysis time so a copy call
 * returns a borrowed buffer in O(1).
 */

#include "pdf_page_analysis_internal.h"

#include <stdlib.h>
#include <string.h>

static size_t t13_copy_utf8_write(char *out, uint32_t cp) {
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

static int t13_copy_valid_scalar(uint32_t cp) {
    return cp <= 0x10FFFFu && !(cp >= 0xD800u && cp <= 0xDFFFu);
}

static int t13_copy_prepare(QwPdfPageAnalysis *result, QwArena *arena,
                            uint32_t **out_order, QwError *error) {
    const QwPdfLayoutSnapshot *layout = result->layout;
    QwPdfLayoutInfo info;
    uint32_t *order;
    uint8_t *previous;
    uint8_t *following;
    size_t count;
    size_t index;

    *out_order = NULL;
    if (layout == NULL || result->cluster_count == 0u) {
        result->cluster_effective_class = (uint8_t *)calloc(
            result->cluster_count > 0u ? result->cluster_count : 1u, 1u);
        if (result->cluster_effective_class == NULL) {
            if (error != NULL) {
                qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                             QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                             "cannot allocate copy classes");
            }
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        return QW_STATUS_OK;
    }
    memset(&info, 0, sizeof(info));
    if (qw_pdf_layout_snapshot_info(layout, &info) != QW_STATUS_OK) {
        return QW_STATUS_ERR_INTERNAL;
    }
    count = info.cluster_count;
    order = (uint32_t *)qw_arena_zalloc(arena, count * sizeof(*order), 8u);
    previous = (uint8_t *)qw_arena_zalloc(arena, count, 1u);
    following = (uint8_t *)qw_arena_zalloc(arena, count, 1u);
    result->cluster_effective_class = (uint8_t *)calloc(count, 1u);
    if (order == NULL || previous == NULL || following == NULL ||
        result->cluster_effective_class == NULL) {
        if (error != NULL) {
            qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                         QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                         "cannot allocate copy order");
        }
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    for (index = 0u; index < count; ++index) {
        uint32_t cluster = qw_pdf_layout_cluster_for_logical(
            layout, (uint32_t)index);
        if (cluster == QW_PDF_LAYOUT_NO_INDEX || cluster >= count) {
            cluster = (uint32_t)index;
        }
        order[index] = cluster;
    }
    {
        uint8_t last = 0xFFu;
        for (index = 0u; index < count; ++index) {
            uint32_t cluster = order[index];
            uint8_t cls = (uint8_t)result->clusters[cluster].copy_class;
            if (cls != (uint8_t)QW_PDF_COPY_CLASS_BLANK) {
                last = cls;
            }
            previous[index] = last;
        }
    }
    {
        uint8_t next = 0xFFu;
        for (index = count; index > 0u; --index) {
            uint32_t cluster = order[index - 1u];
            uint8_t cls = (uint8_t)result->clusters[cluster].copy_class;
            if (cls != (uint8_t)QW_PDF_COPY_CLASS_BLANK) {
                next = cls;
            }
            following[index - 1u] = next;
        }
    }
    for (index = 0u; index < count; ++index) {
        uint32_t cluster = order[index];
        uint8_t cls = (uint8_t)result->clusters[cluster].copy_class;
        if (cls == (uint8_t)QW_PDF_COPY_CLASS_BLANK) {
            if (previous[index] != 0xFFu) {
                cls = previous[index];
            } else if (following[index] != 0xFFu) {
                cls = following[index];
            } else {
                cls = (uint8_t)QW_PDF_COPY_CLASS_BLANK;
            }
        }
        result->cluster_effective_class[cluster] = cls;
    }
    *out_order = order;
    return QW_STATUS_OK;
}

static unsigned t13_copy_class_bit(uint8_t cls) {
    switch (cls) {
    case (uint8_t)QW_PDF_COPY_CLASS_VISIBLE:
        return QW_PDF_COPY_MASK_VISIBLE;
    case (uint8_t)QW_PDF_COPY_CLASS_HIDDEN:
        return QW_PDF_COPY_MASK_HIDDEN;
    case (uint8_t)QW_PDF_COPY_CLASS_OCR:
        return QW_PDF_COPY_MASK_OCR;
    case (uint8_t)QW_PDF_COPY_CLASS_UNKNOWN:
        return QW_PDF_COPY_MASK_UNKNOWN;
    case (uint8_t)QW_PDF_COPY_CLASS_BLANK:
        return QW_PDF_COPY_MASK_BLANK;
    default:
        return 0u;
    }
}

static int t13_copy_selected(const QwPdfPageAnalysis *result, uint32_t cluster,
                             unsigned mask) {
    const QwPdfClusterAnalysis *record = &result->clusters[cluster];
    uint8_t effective = result->cluster_effective_class[cluster];
    int blank = record->copy_class == QW_PDF_COPY_CLASS_BLANK;

    if ((mask & t13_copy_class_bit(effective)) != 0u) {
        return 1;
    }
    if (blank && (mask & QW_PDF_COPY_MASK_BLANK) != 0u) {
        return 1;
    }
    return 0;
}

int t13_build_copy(QwPdfPageAnalysis *result, QwArena *arena, QwError *error) {
    const QwPdfLayoutSnapshot *layout = result->layout;
    uint32_t *order = NULL;
    size_t count = result->cluster_count;
    unsigned mask;
    int status;

    status = t13_copy_prepare(result, arena, &order, error);
    if (status != QW_STATUS_OK) {
        return status;
    }
    for (mask = 0u; mask < 32u; ++mask) {
        QwBuffer buffer;
        uint8_t *emitted = NULL;
        size_t index;
        char *text;

        qw_buffer_init(&buffer);
        if (result->actual_count > 0u) {
            emitted = (uint8_t *)calloc(result->actual_count, 1u);
            if (emitted == NULL) {
                qw_buffer_free(&buffer);
                if (error != NULL) {
                    qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                 QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                                 "cannot allocate ActualText copy state");
                }
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
        }
        for (index = 0u; index < count; ++index) {
            uint32_t cluster = order != NULL ? order[index] : (uint32_t)index;
            const QwPdfClusterAnalysis *record = &result->clusters[cluster];
            const QwPdfLayoutCluster *layout_cluster;
            uint32_t actual;

            if (!t13_copy_selected(result, cluster, mask)) {
                continue;
            }
            actual = result->cluster_actual != NULL
                         ? result->cluster_actual[cluster]
                         : 0u;
            if (actual > 0u && actual <= result->actual_count) {
                if (emitted != NULL && !emitted[actual - 1u]) {
                    const char *replacement = result->actual[actual - 1u].text;
                    emitted[actual - 1u] = 1u;
                    if (replacement != NULL && replacement[0] != '\0') {
                        if (qw_buffer_append(&buffer, replacement,
                                             strlen(replacement)) !=
                            QW_STATUS_OK) {
                            free(emitted);
                            qw_buffer_free(&buffer);
                            if (error != NULL) {
                                qw_error_set(
                                    error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                    QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                                    "cannot build copy buffer");
                            }
                            return QW_STATUS_ERR_OUT_OF_MEMORY;
                        }
                    }
                }
                continue;
            }
            if (record->copy_class == QW_PDF_COPY_CLASS_BLANK) {
                if (qw_buffer_append_byte(&buffer, (uint8_t)' ') !=
                    QW_STATUS_OK) {
                    free(emitted);
                    qw_buffer_free(&buffer);
                    if (error != NULL) {
                        qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                     QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                                     "cannot build copy buffer");
                    }
                    return QW_STATUS_ERR_OUT_OF_MEMORY;
                }
                continue;
            }
            layout_cluster =
                layout != NULL ? qw_pdf_layout_cluster(layout, cluster) : NULL;
            if (layout_cluster == NULL || layout_cluster->unicode_count == 0u) {
                continue;
            }
            {
                const uint32_t *unicode = qw_pdf_layout_unicode(
                    layout, layout_cluster->unicode_offset,
                    layout_cluster->unicode_count);
                uint32_t scalar;
                if (unicode == NULL) {
                    continue;
                }
                for (scalar = 0u; scalar < layout_cluster->unicode_count;
                     ++scalar) {
                    size_t length;
                    char bytes[4];
                    if (!t13_copy_valid_scalar(unicode[scalar])) {
                        continue;
                    }
                    length = t13_copy_utf8_write(bytes, unicode[scalar]);
                    if (qw_buffer_append(&buffer, bytes, length) !=
                        QW_STATUS_OK) {
                        free(emitted);
                        qw_buffer_free(&buffer);
                        if (error != NULL) {
                            qw_error_set(
                                error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                                "cannot build copy buffer");
                        }
                        return QW_STATUS_ERR_OUT_OF_MEMORY;
                    }
                }
            }
        }
        free(emitted);
        text = (char *)malloc(buffer.size + 1u);
        if (text == NULL) {
            qw_buffer_free(&buffer);
            if (error != NULL) {
                qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                             QW_PDF_PAGE_ANALYSIS_ERROR_OUT_OF_MEMORY,
                             "cannot allocate copy text");
            }
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        if (buffer.size > 0u && buffer.data != NULL) {
            memcpy(text, buffer.data, buffer.size);
        }
        text[buffer.size] = '\0';
        result->copy_text[mask] = text;
        result->copy_bytes[mask] = buffer.size;
        qw_buffer_free(&buffer);
    }
    return QW_STATUS_OK;
}
