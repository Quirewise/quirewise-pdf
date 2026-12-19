#ifndef QUIREWISE_PDF_COMPLEX_TEXT_H
#define QUIREWISE_PDF_COMPLEX_TEXT_H

/*
 * T10 complex text producer: character clusters, ligatures, combining marks,
 * /ActualText, bidirectional runs and Indic reordering on top of the T07 K1
 * layout snapshot (private).
 *
 * qw_pdf_complex_layout_build_page() runs T07's qw_pdf_layout_build_page()
 * (identical horizontal advance/geometry; the T07 snapshot is the base) and
 * then refines it into a new K1 snapshot:
 *
 *   - clusters: one cluster per base character plus its combining marks, per
 *     /ActualText marked-content run, or per ligature glyph.  The original
 *     PDF positioned glyphs, their paint order, their matrices/origins/
 *     advances and the raw source byte intervals are preserved; only cluster
 *     membership, logical order and semantic mapping are added.  Painted
 *     glyphs keep their 1:1 glyph<->source relation (no glyph is invented or
 *     merged in paint; the only glyphs removed are INVISIBLE glyphs whose
 *     /ActualText supplies the semantic text, which become glyphless
 *     SEMANTIC_ONLY clusters as in the T02 sample).
 *   - cluster Unicode: logical (reading-order) scalars for the cluster:
 *       * /ActualText marked content -> ACTUAL_TEXT/EXACT;
 *       * a single code whose ToUnicode is a Latin or Arabic ligature
 *         sequence -> the same scalars, cluster flag LIGATURE;
 *       * a glyph mapped by name to U+FB00-U+FB06 -> expanded to f/fi/ffi/
 *         fl/ffl/st, mapping HEURISTIC/DERIVED (the exact original scalar
 *         stays on the source record; the expansion is not reversible, so it
 *         is never reported as EXACT);
 *       * base + combining mark codes -> concatenated cluster scalars;
 *       * unmapped codes stay empty (NONE/UNKNOWN, cluster flag UNMAPPED);
 *         no text is ever fabricated from a code or glyph.
 *   - logical order: clusters of one painted line form a run.  Runs are
 *     ordered in paint order; inside a run RTL runs are reordered with a
 *     UAX #9 subset (base direction from the first strong cluster in paint
 *     order, implicit levels I1/I2, L2 reversal, numbers stay LTR) and
 *     Indic runs move a pre-base vowel sign after its base consonant.  The
 *     paint order of glyphs and clusters never changes.  direction and
 *     CLUSTER_FLAG_RTL come from the resolved bidi level; digits in an RTL
 *     run stay LTR.
 *   - diagnostics: QwReport warnings (see tokens below).
 *
 * Geometry stays in page user space, y up, exactly as T07 produced it.
 * selection_quad stays the geometric parallelogram [origin, origin+advance,
 * origin+advance+up, origin+up] (paint direction); RTL clusters carry
 * direction=RTL + CLUSTER_FLAG_RTL and the logical order so T12 can build
 * logical selection/caret rules.  Cluster advance is the sum of its glyph
 * advances (K1 invariant); for glyphless clusters it is the sum of the
 * original T07 cluster advances.
 *
 * Ownership: `arena` is scratch (scans, temporary arrays) and must outlive
 * the call; the returned snapshot is self-contained.  A failed call returns
 * a stable error token and *out_snapshot == NULL; no partial snapshot.
 * T10 does not change T02 public declarations (include/quirewise/pdf is
 * untouched), T04 mapping semantics or T07 advance semantics; it only emits
 * valid K1 records through the public builder.
 *
 * Scope limits (the measured coverage matrix):
 *   - horizontal text only (T07 skips vertical; T09 owns vertical);
 *   - shaping/presentation forms are not synthesized: the glyphs are the
 *     document's own (Arabic initial/medial/final forms and the lam-alef
 *     ligature come from the document's codes); no font has Arabic/Hebrew/
 *     Devanagari outlines in the built-in set, so visual rendering of those
 *     scripts is deferred to T06/T11 font/fallback coverage;
 *   - /ActualText: inline property dictionaries and /Properties named
 *     property lists for the page scope and Form scopes; text strings are
 *     ASCII or UTF-16BE with a BOM (PDFDocEncoding non-ASCII is rejected as
 *     invalid, never guessed);
 *   - bidi: single paragraph per painted run, no explicit embedding/isolate
 *     controls, no bracket-pair (N0) handling, no mirroring;
 *   - Indic: pre-base vowel sign reorder for a single sign directly before
 *     its base consonant (see pdf_complex_unicode.c); reph, conjuncts,
 *     nukta and two-part vowels are not reordered and are reported as
 *     unresolved when the pattern is not recognised.
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf_layout.h"
#include "quirewise/pdf/pdf_model.h"
#include "pdf_horizontal_layout.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Warning tokens owned by this module. */
#define QW_PDF_COMPLEX_WARN_ACTUAL_TEXT_INVALID \
    "pdf/complex/actual_text_invalid"
#define QW_PDF_COMPLEX_WARN_ACTUAL_TEXT_NO_SOURCE \
    "pdf/complex/actual_text_no_source"
#define QW_PDF_COMPLEX_WARN_REORDER_UNRESOLVED "pdf/complex/reorder_unresolved"
#define QW_PDF_COMPLEX_WARN_MIXED_REORDER \
    "pdf/complex/mixed_reorder_unsupported"

/* Error tokens owned by this module. */
#define QW_PDF_COMPLEX_ERROR_INVALID_ARGUMENT "pdf/complex/invalid_argument"
#define QW_PDF_COMPLEX_ERROR_OUT_OF_MEMORY "pdf/complex/out_of_memory"
#define QW_PDF_COMPLEX_ERROR_UNSUPPORTED "pdf/complex/unsupported"

/* Options for the complex refinement.  Reserved for future flags; flags must
 * be 0 and struct_size must be 0 (defaults) or sizeof(QwPdfComplexOptions). */
typedef struct QwPdfComplexOptions {
    size_t struct_size;
    uint32_t flags;
    uint32_t reserved;
} QwPdfComplexOptions;

void qw_pdf_complex_options_init(QwPdfComplexOptions *options);

/*
 * Builds the complex-text K1 snapshot for `page`: runs the T07 producer with
 * `base_options` (may be NULL for defaults; trace/mapping are forwarded) and
 * refines the resulting snapshot.  *out_snapshot must be NULL on entry.
 * Returns QW_STATUS_OK with *out_snapshot (refcount 1), QW_STATUS_ERR_EMPTY
 * (pdf/layout/empty) for a page without text, or a stable error token.
 */
int qw_pdf_complex_layout_build_page(
    QwPdfDocument *document, const QwPdfPage *page, QwArena *arena,
    const QwPdfLayoutBuildOptions *base_options,
    const QwPdfComplexOptions *options, QwReport *report,
    QwPdfLayoutSnapshot **out_snapshot, QwError *error);

/*
 * Refines an existing K1 snapshot (from qw_pdf_layout_build_page() or any
 * valid K1 producer) into a complex-text snapshot.  `base` is not modified
 * and is not retained by the result.  `document`/`page` may be NULL; when
 * given, named /Properties ActualText lists are resolved for the page scope
 * and Form scopes.  *out_snapshot must be NULL on entry.
 */
int qw_pdf_complex_layout_refine(
    const QwPdfLayoutSnapshot *base, QwPdfDocument *document,
    const QwPdfPage *page, QwArena *arena,
    const QwPdfComplexOptions *options, QwReport *report,
    QwPdfLayoutSnapshot **out_snapshot, QwError *error);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_PDF_COMPLEX_TEXT_H */
