/* Page -> unified K1 layout bridge (T07/T09 producer + T10 refinement).
 *
 * The T07/T09 base snapshot is always built first. T10 refinement is then
 * attempted only for the horizontal one-to-one glyph subset it supports:
 * vertical writing, multi-glyph sources and non one-to-one source/glyph
 * mappings must keep their T07/T09 geometry (writing mode, direction,
 * selection quad, advances), so they are returned as the base snapshot with
 * the stable QW_PDF_LAYOUT_EXTRACT_WARNING_COMPLEX_FALLBACK warning.
 *
 * The bridge does not depend on T10's preflight returning a negative status
 * correctly: it validates the base shape itself, and also treats an
 * QW_STATUS_ERR_UNSUPPORTED result from qw_pdf_complex_layout_refine() (or a
 * refined result for a vertical base) as the same fallback. This keeps
 * vertical layout correct both before and after the T10 preflight fix, and
 * never exposes a partial refinement to the caller.
 */

#include "quirewise/pdf/pdf_layout_extract.h"

#include <string.h>

#include "pdf_complex_text.h"
#include "pdf_horizontal_layout.h"

typedef enum QwExtractShape {
    QW_EXTRACT_SHAPE_REFINABLE = 0,
    QW_EXTRACT_SHAPE_VERTICAL,
    QW_EXTRACT_SHAPE_UNSUPPORTED
} QwExtractShape;

/* Mirrors the T10 refinement subset (one glyph <-> one source, horizontal,
 * sources bound to a scope and cluster) so an unsupported base is never fed
 * to T10 and a vertical base is recognised on its own terms. */
static QwExtractShape qw_pdf_layout_extract_shape(
    const QwPdfLayoutSnapshot *snapshot) {
    QwPdfLayoutInfo info;
    uint32_t index;
    int vertical = 0;

    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    if (qw_pdf_layout_snapshot_info(snapshot, &info) != QW_STATUS_OK)
        return QW_EXTRACT_SHAPE_UNSUPPORTED;
    for (index = 0u; index < info.glyph_count; ++index) {
        const QwPdfLayoutGlyph *glyph =
            qw_pdf_layout_glyph(snapshot, index);
        if (glyph == NULL || glyph->source_count != 1u)
            return QW_EXTRACT_SHAPE_UNSUPPORTED;
        if (glyph->writing_mode == QW_PDF_LAYOUT_WRITING_VERTICAL) {
            vertical = 1;
        } else if (glyph->writing_mode != QW_PDF_LAYOUT_WRITING_HORIZONTAL) {
            return QW_EXTRACT_SHAPE_UNSUPPORTED;
        }
    }
    for (index = 0u; index < info.source_count; ++index) {
        const QwPdfLayoutSourceChar *source =
            qw_pdf_layout_source(snapshot, index);
        if (source == NULL || source->scope >= info.scope_count ||
            source->cluster == QW_PDF_LAYOUT_NO_CLUSTER ||
            source->cluster >= info.cluster_count)
            return QW_EXTRACT_SHAPE_UNSUPPORTED;
        if (source->glyph_count > 1u)
            return QW_EXTRACT_SHAPE_UNSUPPORTED;
        if (source->glyph_count == 1u) {
            const QwPdfLayoutGlyph *glyph;
            if (source->glyph_first >= info.glyph_count)
                return QW_EXTRACT_SHAPE_UNSUPPORTED;
            glyph = qw_pdf_layout_glyph(snapshot, source->glyph_first);
            if (glyph == NULL || glyph->source_first != index)
                return QW_EXTRACT_SHAPE_UNSUPPORTED;
        }
    }
    return vertical ? QW_EXTRACT_SHAPE_VERTICAL : QW_EXTRACT_SHAPE_REFINABLE;
}

static void qw_pdf_layout_extract_warn_fallback(QwReport *report,
                                                const char *message) {
    if (report != NULL) {
        (void)qw_report_add_warning(
            report, QW_PDF_LAYOUT_EXTRACT_WARNING_COMPLEX_FALLBACK, message,
            NULL);
    }
}

int qw_pdf_layout_extract_page(QwPdfDocument *document, const QwPdfPage *page,
                               QwArena *arena, QwReport *report,
                               QwPdfLayoutSnapshot **out_snapshot,
                               QwError *error) {
    QwPdfLayoutBuildOptions base;
    QwPdfComplexOptions complex;
    QwPdfLayoutSnapshot *base_snapshot = NULL;
    QwPdfLayoutSnapshot *refined = NULL;
    QwError refine_error;
    QwExtractShape shape;
    int status;

    if (out_snapshot != NULL)
        *out_snapshot = NULL;
    if (out_snapshot == NULL || document == NULL || page == NULL ||
        arena == NULL) {
        if (error != NULL) {
            qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                         QW_PDF_LAYOUT_EXTRACT_ERROR_INVALID_ARGUMENT,
                         "layout extraction requires a document, page, arena "
                         "and output slot");
        }
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    memset(&base, 0, sizeof(base));
    qw_pdf_layout_build_options_init(&base);
    memset(&complex, 0, sizeof(complex));
    qw_pdf_complex_options_init(&complex);

    /* 1. Always build the T07/T09 base first. Empty pages keep the
     * QW_STATUS_ERR_EMPTY / no-snapshot contract. */
    status = qw_pdf_layout_build_page(document, page, arena, &base, report,
                                      &base_snapshot, error);
    if (status != QW_STATUS_OK)
        return status;
    if (base_snapshot == NULL) {
        if (error != NULL) {
            qw_error_set(error, QW_STATUS_ERR_INTERNAL,
                         QW_PDF_LAYOUT_EXTRACT_ERROR_INTERNAL,
                         "layout builder returned no snapshot");
        }
        return QW_STATUS_ERR_INTERNAL;
    }

    shape = qw_pdf_layout_extract_shape(base_snapshot);
    if (shape == QW_EXTRACT_SHAPE_UNSUPPORTED) {
        qw_pdf_layout_extract_warn_fallback(
            report, "complex refinement skipped: base layout is outside the "
                    "horizontal one-to-one glyph subset; base layout returned");
        *out_snapshot = base_snapshot;
        return QW_STATUS_OK;
    }

    /* 2. Vertical bases still go through refine: after T10's preflight fix it
     * returns QW_STATUS_ERR_UNSUPPORTED, which is handled below. A refined
     * vertical result (possible while T10's preflight is still broken) is
     * never accepted. */
    qw_error_clear(&refine_error);
    refined = NULL;
    status = qw_pdf_complex_layout_refine(base_snapshot, document, page,
                                          arena, &complex, report, &refined,
                                          &refine_error);
    if (status == QW_STATUS_OK) {
        if (refined == NULL) {
            qw_pdf_layout_snapshot_destroy(&base_snapshot);
            if (error != NULL) {
                qw_error_set(error, QW_STATUS_ERR_INTERNAL,
                             QW_PDF_LAYOUT_EXTRACT_ERROR_INTERNAL,
                             "complex refinement returned no snapshot");
            }
            return QW_STATUS_ERR_INTERNAL;
        }
        if (shape == QW_EXTRACT_SHAPE_VERTICAL) {
            qw_pdf_layout_snapshot_destroy(&refined);
            qw_pdf_layout_extract_warn_fallback(
                report, "complex refinement result rejected: base layout is "
                        "vertical; base layout returned");
            *out_snapshot = base_snapshot;
            return QW_STATUS_OK;
        }
        qw_pdf_layout_snapshot_destroy(&base_snapshot);
        *out_snapshot = refined;
        return QW_STATUS_OK;
    }
    if (status == QW_STATUS_ERR_UNSUPPORTED) {
        if (refined != NULL)
            qw_pdf_layout_snapshot_destroy(&refined);
        qw_pdf_layout_extract_warn_fallback(
            report, "complex refinement unsupported for this layout; base "
                    "layout returned");
        *out_snapshot = base_snapshot;
        return QW_STATUS_OK;
    }

    /* Other failures propagate the refinement error; no partial snapshot. */
    if (refined != NULL)
        qw_pdf_layout_snapshot_destroy(&refined);
    qw_pdf_layout_snapshot_destroy(&base_snapshot);
    if (error != NULL)
        *error = refine_error;
    return status;
}
