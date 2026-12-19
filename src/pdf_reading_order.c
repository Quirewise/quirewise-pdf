/*
 * Reading order: public entry points, lifecycle, option validation and
 * build orchestration. Output records, text streams and diagnostics live in
 * pdf_reading_order_output.c; see pdf_reading_order.h for the contract.
 */

#include "pdf_reading_order_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>


/* --------------------------------------------------- cluster compatibility --- */

static int ro_point_close(const QwPdfLayoutPoint *a,
                          const QwPdfLayoutPoint *b) {
    const double tolerance = 0.01;
    return fabs(a->x - b->x) <= tolerance &&
           fabs(a->y - b->y) <= tolerance;
}

static int ro_clusters_match(const QwPdfLayoutSnapshot *base,
                             const QwPdfLayoutSnapshot *layout,
                             uint32_t count) {
    uint32_t index;
    for (index = 0u; index < count; ++index) {
        const QwPdfLayoutCluster *a = qw_pdf_layout_cluster(base, index);
        const QwPdfLayoutCluster *b = qw_pdf_layout_cluster(layout, index);
        const uint32_t *ua;
        const uint32_t *ub;
        uint32_t scalar;
        if (a == NULL || b == NULL) return 0;
        if (a->paint_index != b->paint_index) return 0;
        if (a->source_count != b->source_count ||
            a->glyph_count != b->glyph_count ||
            a->source_first != b->source_first ||
            a->glyph_first != b->glyph_first) {
            return 0;
        }
        if (a->unicode_count != b->unicode_count) return 0;
        for (scalar = 0u; scalar < 4u; ++scalar) {
            if (!ro_point_close(&a->selection_quad.corner[scalar],
                                &b->selection_quad.corner[scalar])) {
                return 0;
            }
        }
        ua = qw_pdf_layout_unicode(base, a->unicode_offset,
                                   a->unicode_count);
        ub = qw_pdf_layout_unicode(layout, b->unicode_offset,
                                   b->unicode_count);
        for (scalar = 0u; scalar < a->unicode_count; ++scalar) {
            if (ua == NULL || ub == NULL || ua[scalar] != ub[scalar]) {
                return 0;
            }
        }
    }
    return 1;
}

static int ro_layout_matches(const QwPdfLayoutSnapshot *layout,
                             const QwPdfPageAnalysis *analysis) {
    const QwPdfLayoutSnapshot *base;
    QwPdfLayoutInfo base_info;
    QwPdfLayoutInfo layout_info;
    if (analysis == NULL) return 0;
    base = qw_pdf_page_analysis_layout(analysis);
    if (base == NULL) return layout == NULL;
    if (layout == NULL) return 0;
    if (layout == base) return 1;
    memset(&base_info, 0, sizeof(base_info));
    memset(&layout_info, 0, sizeof(layout_info));
    if (qw_pdf_layout_snapshot_info(base, &base_info) != QW_STATUS_OK ||
        qw_pdf_layout_snapshot_info(layout, &layout_info) != QW_STATUS_OK) {
        return 0;
    }
    if (base_info.cluster_count != layout_info.cluster_count) return 0;
    return ro_clusters_match(base, layout, base_info.cluster_count);
}

/* ------------------------------------------------------------ hints setup --- */

static int ro_setup_hints(RoBuild *build) {
    size_t index;
    if (build->analysis != NULL) {
        build->structure_element_count =
            qw_pdf_page_analysis_struct_element_count(build->analysis);
        build->image_hint_count =
            qw_pdf_page_analysis_image_count(build->analysis);
        if (build->image_hint_count > 0u) {
            build->images = (RoImage *)calloc(build->image_hint_count,
                                              sizeof(RoImage));
            if (build->images == NULL) {
                return ro_set_error(
                    build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                    QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                    "cannot allocate image hints");
            }
            if (build->layout_matches_analysis) {
                for (index = 0u; index < build->image_hint_count; ++index) {
                    const QwPdfSemanticImage *image =
                        qw_pdf_page_analysis_image(build->analysis, index);
                    if (image == NULL) continue;
                    build->images[build->image_count].bbox = image->bbox;
                    build->images[build->image_count].paint_index =
                        image->paint_index;
                    build->image_count++;
                }
            }
        }
        if (build->layout_matches_analysis) {
            build->actual_text_count =
                qw_pdf_page_analysis_actual_text_count(build->analysis);
            if (build->actual_text_count > 0u) {
                build->span_owner = (uint32_t *)malloc(
                    build->actual_text_count * sizeof(uint32_t));
                if (build->span_owner == NULL) {
                    return ro_set_error(
                        build->error, QW_STATUS_ERR_OUT_OF_MEMORY,
                        QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
                        "cannot allocate ActualText span owners");
                }
                for (index = 0u; index < build->actual_text_count; ++index) {
                    build->span_owner[index] =
                        (uint32_t)QW_PDF_READING_ORDER_NO_INDEX;
                }
                for (index = 0u; index < build->cluster_count; ++index) {
                    const QwPdfClusterAnalysis *hint =
                        qw_pdf_page_analysis_cluster(build->analysis, index);
                    uint32_t span;
                    if (hint == NULL || hint->actual_text_span == 0u) {
                        continue;
                    }
                    span = hint->actual_text_span;
                    if (span > build->actual_text_count) continue;
                    if (build->span_owner[span - 1u] ==
                        (uint32_t)QW_PDF_READING_ORDER_NO_INDEX) {
                        build->span_owner[span - 1u] = (uint32_t)index;
                    }
                }
            }
        }
    }
    return QW_STATUS_OK;
}

/* ------------------------------------------------------------ core build --- */

static QwStatus ro_build_impl(const QwPdfLayoutSnapshot *layout,
                              const QwPdfPageAnalysis *analysis,
                              const QwPdfSemanticResult *semantic_hint,
                              unsigned flags, QwPdfReadingOrder **out_order,
                              QwError *error) {
    RoBuild build;
    QwPdfReadingOrder *order = NULL;
    QwPdfLayoutInfo layout_info;
    QwStatus status;

    if (out_order == NULL) {
        return (QwStatus)ro_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                                      QW_PDF_READING_ORDER_ERROR_INVALID_ARGUMENT,
                                      "reading-order output is required");
    }
    *out_order = NULL;
    if ((flags & ~(unsigned)QW_PDF_READING_ORDER_FLAG_KNOWN) != 0u) {
        return (QwStatus)ro_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                                      QW_PDF_READING_ORDER_ERROR_INVALID_ARGUMENT,
                                      "unknown reading-order flag");
    }
    memset(&build, 0, sizeof(build));
    build.layout = layout;
    build.analysis = analysis;
    build.flags = flags;
    build.ignore_structure =
        (flags & QW_PDF_READING_ORDER_FLAG_IGNORE_STRUCTURE) != 0u;
    build.error = error;
    if (layout == NULL && analysis != NULL) {
        build.layout = qw_pdf_page_analysis_layout(analysis);
        layout = build.layout;
    }
    build.layout_matches_analysis =
        analysis != NULL && ro_layout_matches(layout, analysis);
    if (layout != NULL) {
        memset(&layout_info, 0, sizeof(layout_info));
        if (qw_pdf_layout_snapshot_info(layout, &layout_info) !=
            QW_STATUS_OK) {
            return (QwStatus)ro_set_error(
                error, QW_STATUS_ERR_INTERNAL,
                QW_PDF_READING_ORDER_ERROR_INTERNAL,
                "cannot read the layout snapshot summary");
        }
        build.page_index = layout_info.page.page_index;
        build.page_count = layout_info.page.page_count;
        build.page_info = layout_info.page;
        build.cluster_count = layout_info.cluster_count;
        build.page_width = layout_info.page.crop_box.x1 -
                           layout_info.page.crop_box.x0;
        build.page_height = layout_info.page.crop_box.y1 -
                            layout_info.page.crop_box.y0;
    } else if (analysis != NULL) {
        QwPdfPageAnalysisInfo analysis_info;
        memset(&analysis_info, 0, sizeof(analysis_info));
        analysis_info.struct_size = sizeof(analysis_info);
        if (qw_pdf_page_analysis_info(analysis, &analysis_info) ==
            QW_STATUS_OK) {
            build.page_index = analysis_info.page_index;
            build.page_count = analysis_info.page_count;
        }
    }
    status = ro_setup_hints(&build);
    if (status != QW_STATUS_OK) goto fail;

    if (build.cluster_count > 0u && build.layout != NULL) {
        double median_size = 0.0;
        status = (QwStatus)ro_build_cluster_info(&build);
        if (status != QW_STATUS_OK) goto fail;
        status = (QwStatus)ro_build_lines(&build);
        if (status != QW_STATUS_OK) goto fail;
        status = (QwStatus)ro_split_lines(&build);
        if (status != QW_STATUS_OK) goto fail;
        status = (QwStatus)ro_classify_roles(&build, &median_size);
        if (status != QW_STATUS_OK) goto fail;
        status = (QwStatus)ro_detect_tables(&build);
        if (status != QW_STATUS_OK) goto fail;
        status = (QwStatus)ro_order_and_segment(&build);
        if (status != QW_STATUS_OK) goto fail;
    } else {
        /* No text clusters: zero lines/blocks/paragraphs, still report page
         * context and the untouched flags. */
        build.order_source = QW_PDF_READING_ORDER_SOURCE_GEOMETRY;
        build.confidence = QW_PDF_READING_CONFIDENCE_HIGH;
        if (build.analysis != NULL) {
            QwPdfPageAnalysisInfo analysis_info;
            memset(&analysis_info, 0, sizeof(analysis_info));
            analysis_info.struct_size = sizeof(analysis_info);
            if (qw_pdf_page_analysis_info(build.analysis, &analysis_info) ==
                QW_STATUS_OK) {
                if ((analysis_info.flags & QW_PDF_PAGE_FLAG_UNTAGGED) != 0u ||
                    (analysis_info.flags & QW_PDF_PAGE_FLAG_PAGE_TAGGED) ==
                        0u) {
                    build.page_flags |= QW_PDF_READING_ORDER_FLAG_UNTAGGED;
                }
                if ((analysis_info.flags &
                     QW_PDF_PAGE_FLAG_STRUCTURE_CONFLICT) != 0u) {
                    build.page_flags |=
                        QW_PDF_READING_ORDER_FLAG_STRUCTURE_CONFLICT;
                }
                build.structure_element_count =
                    analysis_info.struct_element_count;
            }
        }
        build.order_line_count = 0u;
        build.block_count = 0u;
        build.para_count = 0u;
        build.line_count = 0u;
    }
    order = (QwPdfReadingOrder *)calloc(1u, sizeof(*order));
    if (order == NULL) {
        status = (QwStatus)ro_set_error(
            error, QW_STATUS_ERR_OUT_OF_MEMORY,
            QW_PDF_READING_ORDER_ERROR_OUT_OF_MEMORY,
            "cannot allocate the reading order");
        goto fail;
    }
    order->analysis = analysis;
    order->layout = build.layout;
    status = (QwStatus)ro_build_output(&build, order, error);
    if (status != QW_STATUS_OK) goto fail;
    /* Merge semantic diagnostics (refined extraction) when available. */
    if (semantic_hint != NULL) {
        size_t semantic_count = qw_pdf_semantic_diagnostic_count(semantic_hint);
        size_t warning_index;
        for (warning_index = 0u; warning_index < semantic_count;
             ++warning_index) {
            const QwWarning *warning =
                qw_pdf_semantic_diagnostic(semantic_hint, warning_index);
            ro_copy_warnings(order, warning);
        }
        order->info.diagnostic_count = (uint32_t)order->diagnostic_count;
    }
    ro_build_teardown(&build);
    *out_order = order;
    return QW_STATUS_OK;

fail:
    ro_build_teardown(&build);
    if (order != NULL) {
        /* Public destroy handles partially filled records safely. */
        qw_pdf_reading_order_destroy(order);
    }
    return status;
}

/* ------------------------------------------------------------- lifecycle --- */

void qw_pdf_reading_order_destroy(QwPdfReadingOrder *order) {
    size_t index;
    if (order == NULL) {
        return;
    }
    if (order->lines != NULL) {
        for (index = 0u; index < order->info.line_count; ++index) {
            free((void *)order->lines[index].text);
        }
        free(order->lines);
    }
    if (order->blocks != NULL) {
        for (index = 0u; index < order->info.block_count; ++index) {
            free((void *)order->blocks[index].text);
        }
        free(order->blocks);
    }
    if (order->paragraphs != NULL) {
        for (index = 0u; index < order->info.paragraph_count; ++index) {
            free((void *)order->paragraphs[index].text);
        }
        free(order->paragraphs);
    }
    if (order->formulas != NULL) {
        for (index = 0u; index < order->formula_count; ++index) {
            free((void *)order->formulas[index].text);
        }
        free(order->formulas);
    }
    free(order->cluster_order);
    free(order->original_index);
    for (index = 0u; index < 4u; ++index) {
        free(order->text_variants[index]);
    }
    free(order->diagnostics);
    for (index = 0u; index < order->diag_string_count; ++index) {
        free(order->diag_strings[index]);
    }
    free(order->diag_strings);
    qw_pdf_page_analysis_destroy(order->owned_analysis);
    qw_pdf_semantic_result_destroy(order->owned_semantic);
    free(order);
}

/* ----------------------------------------------------------- public API --- */

QwStatus qw_pdf_reading_order_build(const QwPdfLayoutSnapshot *layout,
                                    const QwPdfPageAnalysis *analysis,
                                    unsigned flags,
                                    QwPdfReadingOrder **out_order,
                                    QwError *error) {
    return ro_build_impl(layout, analysis, NULL, flags, out_order, error);
}

QwStatus qw_pdf_build_reading_order(QwPdfDocument *document,
                                    const QwPdfPage *page, QwArena *arena,
                                    unsigned flags, QwReport *report,
                                    QwPdfReadingOrder **out_order,
                                    QwError *error) {
    QwPdfPageAnalysis *analysis = NULL;
    QwPdfSemanticResult *semantic = NULL;
    QwPdfReadingOrder *order = NULL;
    unsigned analysis_flags = 0u;
    QwStatus status;

    if (out_order == NULL) {
        return (QwStatus)ro_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                                      QW_PDF_READING_ORDER_ERROR_INVALID_ARGUMENT,
                                      "reading-order output is required");
    }
    *out_order = NULL;
    if (document == NULL || page == NULL || arena == NULL) {
        return (QwStatus)ro_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                                      QW_PDF_READING_ORDER_ERROR_INVALID_ARGUMENT,
                                      "reading order requires a document, page and arena");
    }
    if ((flags & ~(unsigned)QW_PDF_READING_ORDER_FLAG_KNOWN) != 0u) {
        return (QwStatus)ro_set_error(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                                      QW_PDF_READING_ORDER_ERROR_INVALID_ARGUMENT,
                                      "unknown reading-order flag");
    }
    if ((flags & QW_PDF_READING_ORDER_FLAG_SKIP_GLYPH_IMAGES) != 0u) {
        analysis_flags |= (unsigned)QW_PDF_TEXT_SKIP_GLYPH_IMAGES;
    }
    status = (QwStatus)qw_pdf_analyze_page(document, page, arena,
                                           analysis_flags, report, &analysis,
                                           error);
    if (status != QW_STATUS_OK || analysis == NULL) {
        qw_pdf_page_analysis_destroy(analysis);
        return status != QW_STATUS_OK ? status : QW_STATUS_ERR_INTERNAL;
    }
    status = qw_pdf_extract_semantic(
        document, page, arena,
        (analysis_flags | (unsigned)QW_PDF_SEMANTIC_FLAG_COMPLEX_TEXT),
        NULL, &semantic, error);
    if (status == QW_STATUS_ERR_UNSUPPORTED) {
        if (error != NULL) qw_error_clear(error);
        status = qw_pdf_extract_semantic(document, page, arena, analysis_flags,
                                         NULL, &semantic, error);
    }
    if (status != QW_STATUS_OK || semantic == NULL) {
        qw_pdf_semantic_result_destroy(semantic);
        qw_pdf_page_analysis_destroy(analysis);
        return status != QW_STATUS_OK ? status : QW_STATUS_ERR_INTERNAL;
    }
    {
        const QwPdfLayoutSnapshot *layout = qw_pdf_semantic_layout(semantic);
        status = ro_build_impl(layout, analysis, semantic, flags, &order,
                               error);
    }
    if (status != QW_STATUS_OK || order == NULL) {
        qw_pdf_semantic_result_destroy(semantic);
        qw_pdf_page_analysis_destroy(analysis);
        return status != QW_STATUS_OK ? status : QW_STATUS_ERR_INTERNAL;
    }
    order->owned_analysis = analysis;
    order->owned_semantic = semantic;
    order->analysis = analysis;
    order->layout = qw_pdf_semantic_layout(semantic);
    *out_order = order;
    return QW_STATUS_OK;
}

QwStatus qw_pdf_reading_order_info(const QwPdfReadingOrder *order,
                                   QwPdfReadingOrderInfo *out_info) {
    if (out_info != NULL) {
        memset(out_info, 0, sizeof(*out_info));
        out_info->struct_size = sizeof(*out_info);
    }
    if (order == NULL || out_info == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_info = order->info;
    out_info->struct_size = sizeof(*out_info);
    return QW_STATUS_OK;
}

const QwPdfLayoutSnapshot *qw_pdf_reading_order_layout(
    const QwPdfReadingOrder *order) {
    return order != NULL ? order->layout : NULL;
}

const QwPdfPageAnalysis *qw_pdf_reading_order_analysis(
    const QwPdfReadingOrder *order) {
    return order != NULL ? order->analysis : NULL;
}

size_t qw_pdf_reading_order_cluster_count(const QwPdfReadingOrder *order) {
    return order != NULL ? order->info.cluster_count : 0u;
}

uint32_t qw_pdf_reading_order_cluster(const QwPdfReadingOrder *order,
                                      size_t index) {
    if (order == NULL || order->cluster_order == NULL ||
        index >= order->info.cluster_count) {
        return QW_PDF_LAYOUT_NO_INDEX;
    }
    return order->cluster_order[index];
}

uint32_t qw_pdf_reading_order_original_index(const QwPdfReadingOrder *order,
                                             uint32_t cluster) {
    if (order == NULL || order->original_index == NULL ||
        cluster >= order->info.cluster_count) {
        return QW_PDF_LAYOUT_NO_INDEX;
    }
    return order->original_index[cluster];
}

size_t qw_pdf_reading_order_line_count(const QwPdfReadingOrder *order) {
    return order != NULL ? order->info.line_count : 0u;
}

const QwPdfReadingLine *qw_pdf_reading_order_line(
    const QwPdfReadingOrder *order, size_t index) {
    if (order == NULL || order->lines == NULL ||
        index >= order->info.line_count) {
        return NULL;
    }
    return &order->lines[index];
}

size_t qw_pdf_reading_order_block_count(const QwPdfReadingOrder *order) {
    return order != NULL ? order->info.block_count : 0u;
}

const QwPdfReadingBlock *qw_pdf_reading_order_block(
    const QwPdfReadingOrder *order, size_t index) {
    if (order == NULL || order->blocks == NULL ||
        index >= order->info.block_count) {
        return NULL;
    }
    return &order->blocks[index];
}

size_t qw_pdf_reading_order_paragraph_count(const QwPdfReadingOrder *order) {
    return order != NULL ? order->info.paragraph_count : 0u;
}

const QwPdfReadingParagraph *qw_pdf_reading_order_paragraph(
    const QwPdfReadingOrder *order, size_t index) {
    if (order == NULL || order->paragraphs == NULL ||
        index >= order->info.paragraph_count) {
        return NULL;
    }
    return &order->paragraphs[index];
}

size_t qw_pdf_reading_order_formula_span_count(
    const QwPdfReadingOrder *order) {
    return order != NULL ? order->formula_count : 0u;
}

const QwPdfReadingFormulaSpan *qw_pdf_reading_order_formula_span(
    const QwPdfReadingOrder *order, size_t index) {
    if (order == NULL || order->formulas == NULL ||
        index >= order->formula_count) {
        return NULL;
    }
    return &order->formulas[index];
}

QwStatus qw_pdf_reading_order_text(const QwPdfReadingOrder *order,
                                   unsigned text_flags, const char **out_text,
                                   size_t *out_bytes) {
    int variant;
    if (out_text != NULL) *out_text = "";
    if (out_bytes != NULL) *out_bytes = 0u;
    if ((text_flags & ~(unsigned)QW_PDF_READING_ORDER_TEXT_KNOWN) != 0u) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (order == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    variant = 0;
    if ((text_flags & QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS) != 0u) {
        variant |= 1;
    }
    if ((text_flags & QW_PDF_READING_ORDER_TEXT_BODY_ONLY) != 0u) {
        variant |= 2;
    }
    if (out_text != NULL) {
        *out_text = order->text_variants[variant] != NULL
                        ? order->text_variants[variant]
                        : "";
    }
    if (out_bytes != NULL) *out_bytes = order->text_bytes[variant];
    return QW_STATUS_OK;
}

size_t qw_pdf_reading_order_diagnostic_count(
    const QwPdfReadingOrder *order) {
    return order != NULL ? order->diagnostic_count : 0u;
}

const QwWarning *qw_pdf_reading_order_diagnostic(
    const QwPdfReadingOrder *order, size_t index) {
    if (order == NULL || index >= order->diagnostic_count) return NULL;
    return &order->diagnostics[index];
}

uint32_t qw_pdf_reading_order_abi_version(void) {
    return QW_PDF_READING_ORDER_ABI_VERSION;
}

const char *qw_pdf_reading_order_model_version_string(void) {
    return "1.0.0";
}
