#ifndef QUIREWISE_PDF_SEMANTIC_INTERNAL_H
#define QUIREWISE_PDF_SEMANTIC_INTERNAL_H

/*
 * Semantic extraction internals (package-private, not installed).
 *
 * The real-image walker interprets only the operators that affect source
 * image placement and opacity (q/Q, cm, gs, Do, BI) and recurses into Form
 * XObjects with their /Matrix and /Resources. It creates no layout records
 * and decodes no image payloads; it is independent of the K1 text interpreter
 * so the horizontal advance semantics stay untouched. The K1 snapshot and
 * this inventory are joined in pdf_semantic.c.
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf_layout.h"
#include "quirewise/pdf/pdf_model.h"
#include "quirewise/pdf/pdf_semantic.h"

typedef struct QwPdfSemanticResult QwPdfSemanticResult;

/*
 * Enumerates the real source images of `page` in paint order. Strings in the
 * returned array are allocated in `arena` and are borrowed until the arena is
 * destroyed; pdf_semantic.c copies them into the result's own storage.
 * Returns QW_STATUS_OK (array may be NULL with count 0), OOM, or a stable
 * QW_PDF_SEMANTIC_ERROR_* token. Malformed forms/content are skipped, never
 * fatal.
 */
int qw_pdf_semantic_scan_images(QwPdfDocument *document, const QwPdfPage *page,
                                QwArena *arena,
                                QwPdfSemanticImage **out_images,
                                size_t *out_count, QwError *error);

#endif /* QUIREWISE_PDF_SEMANTIC_INTERNAL_H */
