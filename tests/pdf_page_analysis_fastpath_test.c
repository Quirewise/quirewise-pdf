/*
 * T13 opt-in proof: qw_pdf_analyze_page() must not fall back to the legacy
 * fidelity extractor (which synthesises glyph images / rasterises Type 3
 * glyphs). This executable links the PDF library with counting stubs for the
 * three symbols the legacy extractor unit exports, so any call is observed.
 * The explicit call at the end proves the probe is wired.
 *
 * The PDF library itself links no raster/display target; the page analysis also
 * succeeds on an undecodable DCTDecode image fixture (see
 * pdf_page_analysis_test.c), so it neither rasterises nor decodes image pixels.
 */

#include <stdio.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/pdf_page_analysis.h"

static int g_extract_calls = 0;

int qw_pdf_extract_text(QwPdfDocument *document, const QwPdfPage *page,
                        QwArena *arena, QwPdfPageText *text, QwReport *report) {
    (void)document;
    (void)page;
    (void)arena;
    (void)report;
    g_extract_calls++;
    if (text != NULL) {
        text->runs = NULL;
        text->run_count = 0u;
    }
    return QW_STATUS_OK;
}

int qw_pdf_extract_text_ex(QwPdfDocument *document, const QwPdfPage *page,
                           QwArena *arena, QwPdfPageText *text,
                           unsigned flags, QwReport *report) {
    (void)flags;
    return qw_pdf_extract_text(document, page, arena, text, report);
}

void qw_pdf_clear_font_cache(QwPdfDocument *document) {
    (void)document;
}

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond, message)                                               \
    do {                                                                   \
        g_checks++;                                                        \
        if (!(cond)) {                                                     \
            g_failures++;                                                  \
            fprintf(stderr, "FAIL(%s:%d): %s\n", __FILE__, __LINE__,       \
                    (message));                                            \
        }                                                                  \
    } while (0)

int main(void) {
    char path[1024];
    QwSource source;
    QwLimits limits;
    QwError error;
    QwArena *arena;
    QwPdfDocument *doc = NULL;
    QwPdfPageAnalysis *analysis = NULL;
    QwPdfPageAnalysisInfo info;
    QwPdfPageText text;

    snprintf(path, sizeof(path), "%s/%s", QW_T13_ANALYSIS_DIR,
             "t13_hidden_ocr.pdf");
    arena = qw_arena_create(64u * 1024u);
    CHECK(arena != NULL, "arena");
    if (arena == NULL) return 2;
    qw_error_clear(&error);
    CHECK(qw_source_file(path, &source, &error) == QW_STATUS_OK, "source");
    qw_limits_init(&limits);
    qw_limits_apply_defaults(&limits);
    CHECK(qw_pdf_open_ex(&source, &limits, 0, NULL, 1, arena, &doc, NULL) ==
              QW_STATUS_OK,
          "open");
    qw_source_close(&source);
    if (doc == NULL) {
        qw_arena_destroy(arena);
        return 2;
    }
    qw_error_clear(&error);
    CHECK(qw_pdf_analyze_page(doc, qw_pdf_page(doc, 0u), arena, 0u, NULL,
                              &analysis, &error) == QW_STATUS_OK,
          "analyze hidden OCR page");
    CHECK(analysis != NULL, "analysis present");
    CHECK(g_extract_calls == 0,
          "page analysis must not call the legacy extractor");
    if (analysis != NULL) {
        CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK &&
                  info.page_class == QW_PDF_PAGE_CLASS_HIDDEN_TEXT_AND_IMAGE &&
                  info.hidden_cluster_count == 9u,
              "analysis class without legacy extraction");
        qw_pdf_page_analysis_destroy(analysis);
    }
    /* Prove the probe is wired: an explicit legacy extraction is observed. */
    memset(&text, 0, sizeof(text));
    CHECK(qw_pdf_extract_text_ex(doc, qw_pdf_page(doc, 0u), arena, &text, 0u,
                                 NULL) == QW_STATUS_OK,
          "legacy extractor stub callable");
    CHECK(g_extract_calls == 1, "legacy extractor counted once");
    qw_pdf_close(doc);
    qw_arena_destroy(arena);
    printf("pdf_page_analysis_fastpath_test: %d checks, %d failure(s), "
           "extract_calls=%d\n",
           g_checks, g_failures, g_extract_calls);
    return g_failures == 0 ? 0 : 1;
}
