/*
 * Adapter: PDF T10 run ordering through standalone Quirewise::Shaping.
 * Built only when QUIREWISE_PDF_USE_SHAPING is ON (default OFF keeps the
 * inherited implementation in pdf_complex_order.c). Warning codes, messages
 * and locations match the inherited producer contract.
 */
#include "pdf_complex_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/shaping/shaping.h"

typedef struct QwPdfShapingWarnCtx {
    QwReport *report;
} QwPdfShapingWarnCtx;

static void qw_pdf_shaping_warning(void *user_data,
                                   const QwsWarning *warning) {
    QwPdfShapingWarnCtx *ctx = (QwPdfShapingWarnCtx *)user_data;
    char detail[160];
    if (ctx == NULL || ctx->report == NULL || warning == NULL) {
        return;
    }
    if (warning->code == QWS_WARNING_MIXED_REORDER) {
        snprintf(detail, sizeof(detail), "run at cluster %u",
                 (unsigned)warning->cluster_index);
        (void)qw_report_add_warning(
            ctx->report, "pdf/complex/mixed_reorder_unsupported",
            "run mixes RTL and Indic clusters; only the bidi reorder is "
            "applied and Indic signs keep the painted order",
            detail);
    } else if (warning->code == QWS_WARNING_REORDER_UNRESOLVED) {
        snprintf(detail, sizeof(detail),
                 "cluster %u U+%04X: pre-base sign is not directly "
                 "before a base consonant in the run",
                 (unsigned)warning->cluster_index,
                 (unsigned)warning->scalar);
        (void)qw_report_add_warning(
            ctx->report, "pdf/complex/reorder_unresolved",
            "Indic pre-base vowel sign could not be reordered; the "
            "painted order is kept",
            detail);
    }
}

int qw_pdf_complex_order_runs(QwArena *arena, QwReport *report,
                              const QwComplexOrderCluster *clusters,
                              size_t count, uint32_t *out_logical,
                              QwPdfLayoutDirection *out_direction,
                              uint8_t *out_rtl_flag, QwError *error) {
    QwsCluster *input;
    QwsDirection *direction;
    uint8_t *scratch;
    uint8_t *block;
    size_t i;
    QwsOptions options = QWS_OPTIONS_INIT;
    QwPdfShapingWarnCtx warn_ctx;
    QwsStatus status;
    (void)arena;
    (void)error;
    if (count == 0u) {
        return 1;
    }
    if (count > (size_t)UINT32_MAX ||
        count > ((size_t)-1 - 10u * count - 8u) /
                    (sizeof(QwsCluster) + sizeof(QwsDirection))) {
        return 0;
    }
    block = (uint8_t *)malloc(count * (sizeof(QwsCluster) + sizeof(QwsDirection)) +
                              10u * count + 8u);
    if (block == NULL) {
        return 0;
    }
    input = (QwsCluster *)(void *)block;
    direction = (QwsDirection *)(void *)(block + count * sizeof(QwsCluster));
    scratch = block + count * (sizeof(QwsCluster) + sizeof(QwsDirection));
    for (i = 0u; i < count; ++i) {
        const QwComplexOrderCluster *src = &clusters[i];
        QwsCluster *dst = &input[i];
        memset(dst, 0, sizeof(*dst));
        dst->scalars = src->scalars;
        dst->scalar_count = src->scalar_count;
        dst->origin.x = src->origin.x;
        dst->origin.y = src->origin.y;
        dst->baseline.dx = src->baseline.dx;
        dst->baseline.dy = src->baseline.dy;
        dst->advance.dx = src->advance.dx;
        dst->advance.dy = src->advance.dy;
        dst->up.dx = src->up.dx;
        dst->up.dy = src->up.dy;
        dst->is_whitespace = src->is_whitespace;
    }
    warn_ctx.report = report;
    options.warning_fn = qw_pdf_shaping_warning;
    options.user_data = &warn_ctx;
    status = qws_order_clusters_brackets(input, count, &options, out_logical,
                                         direction, out_rtl_flag, scratch,
                                         10u * count + 8u);
    if (status != QWS_OK) {
        free(block);
        return 0;
    }
    for (i = 0u; i < count; ++i) {
        out_direction[i] = direction[i] == QWS_DIRECTION_RTL
                               ? QW_PDF_LAYOUT_DIRECTION_RTL
                               : QW_PDF_LAYOUT_DIRECTION_LTR;
    }
    free(block);
    return 1;
}
