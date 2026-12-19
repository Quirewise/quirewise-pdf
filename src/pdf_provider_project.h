#ifndef QW_PDF_PROVIDER_PROJECT_H
#define QW_PDF_PROVIDER_PROJECT_H

/* Private Flow projection of PDF pages into the core IR.
 *
 * The PDF provider keeps the Fixed view as the fidelity projection
 * (legacy text runs, real images and synthetic glyph images gated by
 * skip_glyph_images/text_only). When the caller asks for the Flow view (CLI
 * read/convert set QwReadOptions.view_hints to FIXED|FLOW), this unit builds a
 * logical Flow view from the page analysis, the logical reading order and
 * the legacy text runs:
 *   - text comes from the searchable text (visible text plus hidden OCR),
 *     ordered by the logical reading order; TeX word glue is recovered from the legacy text runs
 *     when their non-space characters match the K1 line text;
 *   - headings, paragraphs, captions, footnotes and table cells are mapped
 *     from the reading-order block roles; soft continuation headings are folded into
 *     their preceding paragraph; cross-page paragraph continuations are
 *     merged; real source images become figure blocks between the blocks
 *     they visually separate;
 *   - losses the IR cannot express (geometry-only formulas, hidden non-OCR
 *     text, running header/footer/artifact roles, uncertain order, vector
 *     paint, script formatting) are recorded on the report so they reach both
 *     the CLI diagnostics and the IR JSON.
 *
 * This is an executable-package internal translation unit, not installed API. */

#include "quirewise/core/ir.h"
#include "quirewise/core/report.h"
#include "quirewise/pdf/pdf_model.h"

#if defined(__GNUC__) && !defined(_WIN32)
#define QW_PDF_PROVIDER_LOCAL __attribute__((visibility("hidden")))
#else
#define QW_PDF_PROVIDER_LOCAL
#endif

/* Cross-page state owned by the provider read loop. */
typedef struct QwPdfProviderFlow {
    QwSection *section;      /* Flow section receiving the projected blocks */
    QwBlock *tail_block;     /* last emitted block (valid until the next add) */
    int have_page;           /* at least one page was projected */
    int tail_paragraph;      /* the last emitted Flow block is a paragraph */
    int tail_mergeable;      /* that paragraph may absorb a soft heading */
    int tail_continues_next; /* that paragraph continues on the next page */
} QwPdfProviderFlow;

/* Projects one page's Flow blocks into `flow->section`. `legacy` is the page's
 * legacy fidelity extraction (text runs used for TeX-space recovery and real
 * image payloads). `page_index` is the 0-based document page index. `arena` is
 * the builder arena. Returns QW_STATUS_OK or the first error status. */
QW_PDF_PROVIDER_LOCAL int qw_pdf_provider_project_page(
    QwPdfProviderFlow *flow, QwPdfDocument *document, const QwPdfPage *page,
    const QwPdfPageText *legacy, size_t page_index, QwArena *arena,
    QwReport *report);

#endif /* QW_PDF_PROVIDER_PROJECT_H */
