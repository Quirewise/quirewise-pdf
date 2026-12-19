#ifndef QUIREWISE_PDF_PDF_LAYOUT_EXTRACT_H
#define QUIREWISE_PDF_PDF_LAYOUT_EXTRACT_H

/*
 * Quirewise::Pdf - page to unified layout extraction (text-layout bridge).
 *
 * This is an additive public bridge added for the display-list text layout
 * work. It runs the horizontal/vertical layout producer and refines the
 * snapshot with the complex-text layer (clusters, logical order, ActualText,
 * SEMANTIC_ONLY) when the base layout is inside the supported complex-layout
 * subset. Vertical writing, multi-source and other non one-to-one horizontal
 * base layouts are returned from the horizontal/vertical layout producer
 * unchanged (no partial complex-layout result is exposed).
 * The semantic extraction API is left untouched; callers that only need
 * horizontal-layout semantics can keep using it.
 *
 * Ownership follows layout: `arena` is scratch for mapping handles, decoded
 * strings and Form content copies and may be destroyed after the call
 * returns; the returned snapshot is self-contained, has refcount 1 and is
 * released with qw_pdf_layout_snapshot_release() or
 * qw_pdf_layout_snapshot_destroy().
 *
 * Fallback: if complex-layout refinement is not applicable (the base snapshot
 * has vertical glyphs, a multi-glyph source or a non one-to-one source/glyph
 * mapping) or qw_pdf_complex_layout_refine() reports
 * QW_STATUS_ERR_UNSUPPORTED, the call succeeds with the horizontal/vertical
 * layout base snapshot (refcount 1, no partial refinement) and appends the stable
 * warning QW_PDF_LAYOUT_EXTRACT_WARNING_COMPLEX_FALLBACK to `report`.
 * `error` is left clear on a successful fallback.
 *
 * Return values: QW_STATUS_OK with *out_snapshot set (refined or base);
 * QW_STATUS_ERR_EMPTY with *out_snapshot == NULL for a page without text
 * (error token pdf/layout/empty); otherwise the first stable error token
 * with *out_snapshot == NULL.
 *
 * Versioning: this API is additive and does not change the layout model
 * (1.0.0/ABI 1), the PDF model (2.0.0/ABI 2) or the semantic extraction contract.
 * The declarations below are part of the product PDF public surface; the
 * public-header freeze must keep them.
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf_layout.h"
#include "quirewise/pdf/pdf_model.h"

#ifdef __cplusplus
extern "C" {
#endif

#define QW_PDF_LAYOUT_EXTRACT_ABI_VERSION 1u
#define QW_PDF_LAYOUT_EXTRACT_ERROR_INVALID_ARGUMENT \
    "pdf/layout_extract/invalid_argument"
#define QW_PDF_LAYOUT_EXTRACT_ERROR_OUT_OF_MEMORY \
    "pdf/layout_extract/out_of_memory"
#define QW_PDF_LAYOUT_EXTRACT_ERROR_INTERNAL "pdf/layout_extract/internal"
/* Stable warning code added to `report` when complex-layout refinement is
 * skipped or rejected and the base horizontal/vertical layout is returned
 * instead. `error` stays clear and the snapshot is the unrefined base. */
#define QW_PDF_LAYOUT_EXTRACT_WARNING_COMPLEX_FALLBACK \
    "pdf/layout_extract/complex_fallback"

/*
 * Extracts the unified layout of `page`: horizontal/vertical layout records
 * refined by the complex-layout pass when supported, otherwise the
 * horizontal/vertical layout base snapshot plus the stable
 * QW_PDF_LAYOUT_EXTRACT_WARNING_COMPLEX_FALLBACK warning. `report` is
 * optional and receives layout/font warnings (after existing warnings).
 * `error` is optional. `page` must belong to `document`.
 */
QW_API int qw_pdf_layout_extract_page(QwPdfDocument *document,
                                      const QwPdfPage *page, QwArena *arena,
                                      QwReport *report,
                                      QwPdfLayoutSnapshot **out_snapshot,
                                      QwError *error);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_PDF_LAYOUT_EXTRACT_H */
