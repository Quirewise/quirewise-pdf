/*
 * Semantic extraction: K1 layout snapshot + real-image inventory +
 * diagnostics. See include/quirewise/pdf/pdf_semantic.h for the contract.
 */

#include "quirewise/pdf/pdf_semantic.h"

#include <stdlib.h>
#include <string.h>

#include "pdf_horizontal_layout.h"
#include "pdf_complex_text.h"
#include "pdf_semantic_internal.h"

struct QwPdfSemanticResult {
    QwPdfSemanticInfo info;
    QwPdfLayoutSnapshot *layout;
    QwPdfSemanticImage *images;
    size_t image_count;
    char *strings;
    QwWarning *diagnostics;
    size_t diagnostic_count;
    char *diagnostic_strings;
};

static void t08_result_free(QwPdfSemanticResult *result) {
    if (result == NULL) {
        return;
    }
    if (result->layout != NULL) {
        qw_pdf_layout_snapshot_release(result->layout);
    }
    free(result->images);
    free(result->strings);
    free(result->diagnostics);
    free(result->diagnostic_strings);
    free(result);
}

static char *t08_pool_copy(char *pool, size_t *used, const char *text) {
    size_t length;
    char *target;
    if (text == NULL) {
        return NULL;
    }
    length = strlen(text);
    target = pool + *used;
    memcpy(target, text, length + 1u);
    *used += length + 1u;
    return target;
}

static size_t t08_text_bytes(const char *text) {
    return text != NULL ? strlen(text) + 1u : 0u;
}

static int t08_copy_images(QwPdfSemanticResult *result,
                           const QwPdfSemanticImage *source, size_t count) {
    size_t pool_size = 0u;
    size_t used = 0u;
    size_t index;

    if (count == 0u) {
        return 1;
    }
    for (index = 0u; index < count; ++index) {
        pool_size += t08_text_bytes(source[index].resource_name);
        pool_size += t08_text_bytes(source[index].scope_name);
        pool_size += t08_text_bytes(source[index].blend_mode);
    }
    result->images =
        (QwPdfSemanticImage *)calloc(count, sizeof(QwPdfSemanticImage));
    result->strings = pool_size > 0u ? (char *)malloc(pool_size) : NULL;
    if (result->images == NULL || (pool_size > 0u && result->strings == NULL)) {
        return 0;
    }
    memcpy(result->images, source, count * sizeof(QwPdfSemanticImage));
    for (index = 0u; index < count; ++index) {
        QwPdfSemanticImage *item = &result->images[index];
        item->resource_name =
            t08_pool_copy(result->strings, &used, item->resource_name);
        item->scope_name = t08_pool_copy(result->strings, &used, item->scope_name);
        item->blend_mode = t08_pool_copy(result->strings, &used, item->blend_mode);
    }
    result->image_count = count;
    return 1;
}

static int t08_copy_diagnostics(QwPdfSemanticResult *result, QwReport *report,
                                size_t start) {
    size_t total = qw_report_warning_count(report);
    size_t count = total > start ? total - start : 0u;
    size_t pool_size = 0u;
    size_t used = 0u;
    size_t index;

    result->diagnostic_count = count;
    if (count == 0u) {
        return 1;
    }
    for (index = 0u; index < count; ++index) {
        const QwWarning *warning = qw_report_warning(report, start + index);
        if (warning == NULL) {
            continue;
        }
        pool_size += t08_text_bytes(warning->code);
        pool_size += t08_text_bytes(warning->message);
        pool_size += t08_text_bytes(warning->location);
    }
    result->diagnostics = (QwWarning *)calloc(count, sizeof(QwWarning));
    result->diagnostic_strings = pool_size > 0u ? (char *)malloc(pool_size) : NULL;
    if (result->diagnostics == NULL ||
        (pool_size > 0u && result->diagnostic_strings == NULL)) {
        return 0;
    }
    for (index = 0u; index < count; ++index) {
        const QwWarning *warning = qw_report_warning(report, start + index);
        QwWarning *target = &result->diagnostics[index];
        if (warning == NULL) {
            continue;
        }
        target->code =
            t08_pool_copy(result->diagnostic_strings, &used, warning->code);
        target->message =
            t08_pool_copy(result->diagnostic_strings, &used, warning->message);
        target->location =
            t08_pool_copy(result->diagnostic_strings, &used, warning->location);
    }
    return 1;
}

static void t08_count_layout(QwPdfSemanticResult *result) {
    const QwPdfLayoutSnapshot *layout = result->layout;
    QwPdfLayoutInfo info;
    uint32_t index;

    if (layout == NULL) {
        return;
    }
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    if (qw_pdf_layout_snapshot_info(layout, &info) != QW_STATUS_OK) {
        return;
    }
    result->info.page_index = info.page.page_index;
    result->info.page_count = info.page.page_count;
    result->info.glyph_count = info.glyph_count;
    result->info.source_count = info.source_count;
    result->info.cluster_count = info.cluster_count;
    for (index = 0u; index < info.cluster_count; ++index) {
        const QwPdfLayoutCluster *cluster = qw_pdf_layout_cluster(layout, index);
        const QwPdfLayoutGlyph *glyph;
        const QwPdfLayoutSourceChar *source;
        const QwPdfLayoutFont *font;
        uint32_t font_id = QW_PDF_LAYOUT_NO_FONT;

        if (cluster == NULL) {
            continue;
        }
        result->info.unicode_count += cluster->unicode_count;
        if (cluster->glyph_count == 0u) {
            result->info.glyphless_cluster_count++;
        }
        switch (cluster->visibility) {
        case QW_PDF_LAYOUT_VISIBILITY_BLANK:
            result->info.blank_cluster_count++;
            break;
        case QW_PDF_LAYOUT_VISIBILITY_INVISIBLE:
            result->info.invisible_cluster_count++;
            break;
        case QW_PDF_LAYOUT_VISIBILITY_UNKNOWN:
            result->info.unknown_visibility_count++;
            break;
        default:
            break;
        }
        if (cluster->unicode_count == 0u ||
            cluster->mapping_source == QW_PDF_LAYOUT_MAP_NONE ||
            (cluster->flags & QW_PDF_LAYOUT_CLUSTER_FLAG_UNMAPPED) != 0u) {
            result->info.unmapped_cluster_count++;
        }
        if (cluster->glyph_count > 0u) {
            glyph = qw_pdf_layout_glyph(layout, cluster->glyph_first);
            if (glyph != NULL) {
                font_id = glyph->font;
            }
        } else if (cluster->source_count > 0u) {
            source = qw_pdf_layout_source(layout, cluster->source_first);
            if (source != NULL) {
                font_id = source->font;
            }
        }
        font = qw_pdf_layout_font(layout, font_id);
        if (font != NULL && font->kind == QW_PDF_LAYOUT_FONT_TYPE3) {
            result->info.type3_cluster_count++;
        }
    }
}

static void t08_count_images(QwPdfSemanticResult *result) {
    size_t index;

    result->info.image_count = (uint32_t)result->image_count;
    for (index = 0u; index < result->image_count; ++index) {
        const QwPdfSemanticImage *item = &result->images[index];
        if (item->kind == QW_PDF_SEMANTIC_IMAGE_INLINE) {
            result->info.inline_image_count++;
        } else {
            result->info.xobject_image_count++;
        }
        if (item->scope_depth > 0u ||
            (item->flags & QW_PDF_SEMANTIC_IMAGE_FLAG_FORM_SCOPE) != 0u) {
            result->info.form_image_count++;
        }
        if (item->has_smask) {
            result->info.smask_image_count++;
        }
    }
}

int qw_pdf_extract_semantic(QwPdfDocument *document, const QwPdfPage *page,
                            QwArena *arena, unsigned flags, QwReport *report,
                            QwPdfSemanticResult **out_result, QwError *error) {
    QwReport *own_report = NULL;
    QwReport *active_report;
    QwPdfLayoutSnapshot *layout = NULL;
    QwPdfLayoutBuildOptions options;
    QwPdfSemanticImage *images = NULL;
    size_t image_count = 0u;
    size_t warning_start;
    size_t page_index = 0u;
    size_t page_count = 0u;
    size_t scan;
    int found_page = 0;
    QwError local_error;
    QwStatus status;
    QwPdfSemanticResult *result;

    if (out_result == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_result = NULL;
    if (document == NULL || page == NULL || arena == NULL) {
        if (error != NULL) {
            qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_SEMANTIC_ERROR_INVALID_ARGUMENT,
                         "semantic extraction requires document, page and arena");
        }
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if ((flags & ~(unsigned)(QW_PDF_TEXT_SKIP_GLYPH_IMAGES |
                             QW_PDF_SEMANTIC_FLAG_COMPLEX_TEXT)) != 0u) {
        if (error != NULL) {
            qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_SEMANTIC_ERROR_INVALID_ARGUMENT,
                         "unknown semantic extraction flag");
        }
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    page_count = qw_pdf_page_count(document);
    for (scan = 0u; scan < page_count; ++scan) {
        if (qw_pdf_page(document, scan) == page) {
            page_index = scan;
            found_page = 1;
            break;
        }
    }
    if (!found_page) {
        if (error != NULL) {
            qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_SEMANTIC_ERROR_INVALID_ARGUMENT,
                         "page does not belong to the document");
        }
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (report == NULL) {
        own_report = qw_report_create();
        if (own_report == NULL) {
            if (error != NULL) {
                qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                             QW_PDF_SEMANTIC_ERROR_OUT_OF_MEMORY,
                             "cannot allocate the semantic report");
            }
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
    }
    active_report = report != NULL ? report : own_report;
    warning_start = qw_report_warning_count(active_report);

    memset(&options, 0, sizeof(options));
    qw_pdf_layout_build_options_init(&options);
    qw_error_clear(&local_error);
    status = qw_pdf_layout_build_page(document, page, arena, &options,
                                      active_report, &layout, &local_error);
    if (status == QW_STATUS_ERR_EMPTY) {
        layout = NULL;
    } else if (status != QW_STATUS_OK) {
        if (error != NULL) {
            *error = local_error;
        }
        qw_report_destroy(own_report);
        return status;
    }
    if (status == QW_STATUS_OK && layout != NULL &&
        (flags & QW_PDF_SEMANTIC_FLAG_COMPLEX_TEXT) != 0u) {
        QwPdfComplexOptions complex_options;
        QwPdfLayoutSnapshot *complex_layout = NULL;
        QwPdfLayoutInfo layout_info;
        uint32_t cluster_index;
        int has_vertical = 0;
        memset(&layout_info, 0, sizeof(layout_info));
        layout_info.struct_size = sizeof(layout_info);
        if (qw_pdf_layout_snapshot_info(layout, &layout_info) ==
            QW_STATUS_OK) {
            for (cluster_index = 0u; cluster_index < layout_info.cluster_count;
                 ++cluster_index) {
                const QwPdfLayoutCluster *cluster =
                    qw_pdf_layout_cluster(layout, cluster_index);
                if (cluster != NULL &&
                    (cluster->writing_mode !=
                         QW_PDF_LAYOUT_WRITING_HORIZONTAL ||
                     cluster->direction == QW_PDF_LAYOUT_DIRECTION_TTB ||
                     cluster->direction == QW_PDF_LAYOUT_DIRECTION_BTT)) {
                    has_vertical = 1;
                    break;
                }
            }
        }
        if (has_vertical) {
            /* The complex-text refinement is horizontal-only; report it as
             * unsupported before entering it so vertical pages keep their
             * vertical cell geometry instead of being re-emitted as
             * horizontal. */
            qw_pdf_layout_snapshot_release(layout);
            qw_report_destroy(own_report);
            if (error != NULL) {
                qw_error_set(error, QW_STATUS_ERR_UNSUPPORTED,
                             "pdf/semantic/complex_unsupported",
                             "complex-text refinement is horizontal-only; "
                             "the page contains vertical text");
            }
            return QW_STATUS_ERR_UNSUPPORTED;
        }
        qw_pdf_complex_options_init(&complex_options);
        qw_error_clear(&local_error);
        status = (QwStatus)qw_pdf_complex_layout_refine(
            layout, document, page, arena, &complex_options, active_report,
            &complex_layout, &local_error);
        if (status != QW_STATUS_OK) {
            qw_pdf_layout_snapshot_release(layout);
            if (error != NULL) {
                *error = local_error;
            }
            qw_report_destroy(own_report);
            return status;
        }
        qw_pdf_layout_snapshot_release(layout);
        layout = complex_layout;
    }

    qw_error_clear(&local_error);
    status = qw_pdf_semantic_scan_images(document, page, arena, &images,
                                         &image_count, &local_error);
    if (status != QW_STATUS_OK) {
        if (layout != NULL) {
            qw_pdf_layout_snapshot_release(layout);
        }
        if (error != NULL) {
            *error = local_error;
        }
        qw_report_destroy(own_report);
        return status;
    }

    result = (QwPdfSemanticResult *)calloc(1u, sizeof(*result));
    if (result == NULL) {
        if (layout != NULL) {
            qw_pdf_layout_snapshot_release(layout);
        }
        qw_report_destroy(own_report);
        if (error != NULL) {
            qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                         QW_PDF_SEMANTIC_ERROR_OUT_OF_MEMORY,
                         "cannot allocate the semantic result");
        }
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    result->layout = layout;
    result->info.struct_size = sizeof(result->info);
    result->info.model_version_major = QW_PDF_SEMANTIC_MODEL_VERSION_MAJOR;
    result->info.model_version_minor = QW_PDF_SEMANTIC_MODEL_VERSION_MINOR;
    result->info.model_version_patch = QW_PDF_SEMANTIC_MODEL_VERSION_PATCH;
    result->info.abi_version = QW_PDF_SEMANTIC_ABI_VERSION;
    result->info.page_index = (uint32_t)page_index;
    result->info.page_count = (uint32_t)page_count;
    result->info.synthetic_glyph_image_count = 0u;
    t08_count_layout(result);
    if (!t08_copy_images(result, images, image_count) ||
        !t08_copy_diagnostics(result, active_report, warning_start)) {
        t08_result_free(result);
        qw_report_destroy(own_report);
        if (error != NULL) {
            qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                         QW_PDF_SEMANTIC_ERROR_OUT_OF_MEMORY,
                         "cannot copy the semantic result records");
        }
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    t08_count_images(result);
    if (result->info.cluster_count > 0u) {
        result->info.flags |= QW_PDF_SEMANTIC_RESULT_FLAG_HAS_TEXT;
    }
    result->info.diagnostic_count = (uint32_t)result->diagnostic_count;
    if (result->info.image_count > 0u) {
        result->info.flags |= QW_PDF_SEMANTIC_RESULT_FLAG_HAS_IMAGES;
    }
    if (result->info.type3_cluster_count > 0u) {
        result->info.flags |= QW_PDF_SEMANTIC_RESULT_FLAG_HAS_TYPE3;
    }
    if (result->info.invisible_cluster_count > 0u) {
        result->info.flags |= QW_PDF_SEMANTIC_RESULT_FLAG_HAS_INVISIBLE_TEXT;
    }
    if (result->info.unmapped_cluster_count > 0u) {
        result->info.flags |= QW_PDF_SEMANTIC_RESULT_FLAG_HAS_UNMAPPED_TEXT;
    }
    if (result->info.glyphless_cluster_count > 0u) {
        result->info.flags |= QW_PDF_SEMANTIC_RESULT_FLAG_HAS_GLYPHLESS_TEXT;
    }
    qw_report_destroy(own_report);
    *out_result = result;
    return QW_STATUS_OK;
}

void qw_pdf_semantic_result_destroy(QwPdfSemanticResult *result) {
    t08_result_free(result);
}

QwStatus qw_pdf_semantic_result_info(const QwPdfSemanticResult *result,
                                     QwPdfSemanticInfo *out_info) {
    if (out_info != NULL) {
        memset(out_info, 0, sizeof(*out_info));
        out_info->struct_size = sizeof(*out_info);
    }
    if (result == NULL || out_info == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_info = result->info;
    out_info->struct_size = sizeof(*out_info);
    return QW_STATUS_OK;
}

const QwPdfLayoutSnapshot *qw_pdf_semantic_layout(
    const QwPdfSemanticResult *result) {
    return result != NULL ? result->layout : NULL;
}

size_t qw_pdf_semantic_image_count(const QwPdfSemanticResult *result) {
    return result != NULL ? result->image_count : 0u;
}

const QwPdfSemanticImage *qw_pdf_semantic_image(
    const QwPdfSemanticResult *result, size_t index) {
    if (result == NULL || index >= result->image_count) {
        return NULL;
    }
    return &result->images[index];
}

size_t qw_pdf_semantic_diagnostic_count(
    const QwPdfSemanticResult *result) {
    return result != NULL ? result->diagnostic_count : 0u;
}

const QwWarning *qw_pdf_semantic_diagnostic(
    const QwPdfSemanticResult *result, size_t index) {
    if (result == NULL || index >= result->diagnostic_count) {
        return NULL;
    }
    return &result->diagnostics[index];
}
