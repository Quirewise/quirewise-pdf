/*
 * T13 hidden text, scan/mixed page analysis tests (PDF side).
 *
 * Covers page classification, hidden OCR searchability, duplicate/overlay
 * detection (content + geometry), stroke/fill and visible overlaps, alpha,
 * closed optional-content layers, background/covered/geometry/tiny hiding,
 * unknown vs hidden, marked content / structure tree / ActualText, Form text,
 * and the opt-in property (T08 semantic results are unchanged).
 *
 * Fixtures are self-made minimal PDFs in tests/fixtures/analysis.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/pdf_page_analysis.h"
#include "quirewise/pdf/pdf_semantic.h"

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

static int near(double a, double b, double tolerance) {
    return fabs(a - b) <= tolerance;
}

static void fixture_path(char *out, size_t capacity, const char *name) {
    snprintf(out, capacity, "%s/%s", QW_T13_ANALYSIS_DIR, name);
}

static int open_path(const char *path, QwPdfDocument **out_doc,
                     QwArena **out_arena) {
    QwSource source;
    QwLimits limits;
    QwError error;
    QwArena *arena;
    QwPdfDocument *doc = NULL;

    *out_doc = NULL;
    *out_arena = NULL;
    arena = qw_arena_create(64u * 1024u);
    if (arena == NULL) return 0;
    qw_error_clear(&error);
    if (qw_source_file(path, &source, &error) != QW_STATUS_OK) {
        qw_arena_destroy(arena);
        return 0;
    }
    qw_limits_init(&limits);
    qw_limits_apply_defaults(&limits);
    if (qw_pdf_open_ex(&source, &limits, 0, NULL, 1, arena, &doc, NULL) !=
        QW_STATUS_OK) {
        qw_source_close(&source);
        qw_arena_destroy(arena);
        return 0;
    }
    qw_source_close(&source);
    *out_doc = doc;
    *out_arena = arena;
    return 1;
}

static void close_doc(QwPdfDocument *doc, QwArena *arena) {
    if (doc != NULL) qw_pdf_close(doc);
    if (arena != NULL) qw_arena_destroy(arena);
}

static int analyze_fixture(const char *name, QwPdfDocument **out_doc,
                           QwArena **out_arena,
                           QwPdfPageAnalysis **out_analysis) {
    char path[1024];
    QwError error;
    const QwPdfPage *page;

    *out_analysis = NULL;
    fixture_path(path, sizeof(path), name);
    if (!open_path(path, out_doc, out_arena)) {
        return 0;
    }
    page = qw_pdf_page(*out_doc, 0u);
    qw_error_clear(&error);
    if (qw_pdf_analyze_page(*out_doc, page, *out_arena, 0u, NULL,
                            out_analysis, &error) != QW_STATUS_OK) {
        close_doc(*out_doc, *out_arena);
        *out_doc = NULL;
        *out_arena = NULL;
        return 0;
    }
    return 1;
}

static int has_flag(const QwPdfPageAnalysisInfo *info, unsigned flag) {
    return (info->flags & flag) != 0u;
}

static int has_flag2(const QwPdfPageAnalysisInfo *info, unsigned flag) {
    return (info->flags2 & flag) != 0u;
}

static void expect_copy(const QwPdfPageAnalysis *analysis, unsigned mask,
                        const char *expected, const char *message) {
    const char *text = NULL;
    size_t bytes = 0u;
    QwStatus status =
        qw_pdf_page_analysis_copy(analysis, mask, &text, &bytes);
    CHECK(status == QW_STATUS_OK, message);
    CHECK(text != NULL && strcmp(text, expected) == 0, message);
    CHECK(bytes == strlen(expected), message);
}

/* ------------------------------------------------------ API / lifecycle --- */

static void test_api_errors_and_report(void) {
    QwPdfDocument *doc = NULL;
    QwArena *arena = NULL;
    QwPdfPageAnalysis *analysis = NULL;
    QwPdfPageAnalysisInfo info;
    QwError error;
    QwReport *report;
    const QwPdfPage *page;
    const char *text = NULL;
    size_t bytes = 0u;

    CHECK(qw_pdf_page_analysis_abi_version() == 1u, "ABI version 1");
    CHECK(strcmp(qw_pdf_page_analysis_model_version_string(), "1.0.0") == 0,
          "model version 1.0.0");

    memset(&info, 0, sizeof(info));
    CHECK(qw_pdf_page_analysis_info(NULL, &info) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "info NULL analysis");
    CHECK(info.struct_size == sizeof(info), "info zeroed with struct_size");
    CHECK(qw_pdf_page_analysis_info(NULL, NULL) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "info NULL both");
    CHECK(qw_pdf_page_analysis_copy(NULL, 0u, &text, &bytes) ==
              QW_STATUS_ERR_INVALID_ARGUMENT &&
              text == NULL && bytes == 0u,
          "copy NULL analysis");
    qw_pdf_page_analysis_destroy(NULL);

    {
        char path[1024];
        fixture_path(path, sizeof(path), "t13_unrecognized.pdf");
        CHECK(open_path(path, &doc, &arena) == 1, "unrecognized opens");
    }
    if (doc == NULL) return;
    page = qw_pdf_page(doc, 0u);

    qw_error_clear(&error);
    CHECK(qw_pdf_analyze_page(doc, page, arena, 0x10u, NULL, &analysis,
                              &error) == QW_STATUS_ERR_INVALID_ARGUMENT,
          "unknown flag rejected");
    CHECK(analysis == NULL, "failed analysis output NULL");
    CHECK(strcmp(error.code, QW_PDF_PAGE_ANALYSIS_ERROR_INVALID_ARGUMENT) == 0,
          "invalid flag error token");

    qw_error_clear(&error);
    CHECK(qw_pdf_analyze_page(NULL, page, arena, 0u, NULL, &analysis,
                              &error) == QW_STATUS_ERR_INVALID_ARGUMENT,
          "NULL document rejected");
    CHECK(qw_pdf_analyze_page(doc, page, NULL, 0u, NULL, &analysis,
                              &error) == QW_STATUS_ERR_INVALID_ARGUMENT,
          "NULL arena rejected");
    CHECK(qw_pdf_analyze_page(doc, page, arena, 0u, NULL, NULL, &error) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "NULL output rejected");

    report = qw_report_create();
    CHECK(report != NULL, "report created");
    if (report != NULL) {
        CHECK(qw_report_add_warning(report, "custom/test", "caller warning",
                                    "here") == QW_STATUS_OK,
              "caller warning added");
        qw_error_clear(&error);
        CHECK(qw_pdf_analyze_page(doc, page, arena, 0u, report, &analysis,
                                  &error) == QW_STATUS_OK,
              "analysis with caller report");
        CHECK(analysis != NULL, "analysis present");
        if (analysis != NULL) {
            size_t diag = qw_pdf_page_analysis_diagnostic_count(analysis);
            CHECK(diag == 2u, "two semantic diagnostics for missing font");
            CHECK(qw_report_warning_count(report) == 1u + diag,
                  "caller report keeps its warning and gains diagnostics");
            CHECK(strcmp(qw_report_warning(report, 0u)->code,
                         "custom/test") == 0,
                  "caller warning order preserved");
            CHECK(strcmp(qw_report_warning(report, 1u)->code,
                         "pdf/text/font_unresolved") == 0,
                  "semantic warning forwarded to report");
            CHECK(qw_pdf_page_analysis_diagnostic(analysis, diag) == NULL,
                  "diagnostic out of range");
            CHECK(qw_pdf_page_analysis_cluster(analysis, 99u) == NULL,
                  "cluster out of range");
            CHECK(qw_pdf_page_analysis_image(analysis, 0u) == NULL,
                  "image out of range");
            CHECK(qw_pdf_page_analysis_actual_text(analysis, 0u) == NULL,
                  "actual out of range");
            CHECK(qw_pdf_page_analysis_struct_element(analysis, 0u) == NULL,
                  "element out of range");
            CHECK(qw_pdf_page_analysis_mcid(analysis, 0u) == NULL,
                  "mcid out of range");
            CHECK(qw_pdf_page_analysis_conflict(analysis, 0u) == NULL,
                  "conflict out of range");
            CHECK(qw_pdf_page_analysis_duplicate_group(analysis, 0u) == NULL,
                  "group out of range");
            qw_pdf_page_analysis_destroy(analysis);
            analysis = NULL;
        }
        qw_report_destroy(report);
    }
    close_doc(doc, arena);

    /* Page from another document is rejected. */
    {
        char path_a[1024];
        char path_b[1024];
        QwPdfDocument *doc_b = NULL;
        QwArena *arena_b = NULL;
        fixture_path(path_a, sizeof(path_a), "t13_empty.pdf");
        fixture_path(path_b, sizeof(path_b), "t13_visible_text.pdf");
        CHECK(open_path(path_a, &doc, &arena) == 1, "empty opens");
        CHECK(open_path(path_b, &doc_b, &arena_b) == 1, "visible opens");
        if (doc != NULL && doc_b != NULL) {
            qw_error_clear(&error);
            CHECK(qw_pdf_analyze_page(doc, qw_pdf_page(doc_b, 0u), arena, 0u,
                                      NULL, &analysis, &error) ==
                      QW_STATUS_ERR_INVALID_ARGUMENT,
                  "foreign page rejected");
            CHECK(analysis == NULL &&
                      strcmp(error.code,
                             QW_PDF_PAGE_ANALYSIS_ERROR_INVALID_ARGUMENT) == 0,
                  "foreign page atomic failure");
        }
        close_doc(doc_b, arena_b);
        close_doc(doc, arena);
    }
}

/* ----------------------------------------------------- empty/vector/scan --- */

static void test_empty_vector_scan(void) {
    QwPdfDocument *doc = NULL;
    QwArena *arena = NULL;
    QwPdfPageAnalysis *analysis = NULL;
    QwPdfPageAnalysisInfo info;

    CHECK(analyze_fixture("t13_empty.pdf", &doc, &arena, &analysis),
          "empty analyzes");
    if (analysis != NULL) {
        CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK,
              "empty info");
        CHECK(info.page_class == QW_PDF_PAGE_CLASS_EMPTY, "empty class");
        CHECK(info.confidence == QW_PDF_PAGE_CONFIDENCE_HIGH,
              "empty confidence");
        CHECK(info.cluster_count == 0u && info.image_count == 0u,
              "empty no content");
        CHECK(has_flag(&info, QW_PDF_PAGE_FLAG_UNTAGGED), "empty untagged");
        CHECK(!has_flag(&info, QW_PDF_PAGE_FLAG_HAS_TEXT_LAYER),
              "empty no text layer");
        expect_copy(analysis, QW_PDF_COPY_MASK_ALL, "", "empty copy");
        CHECK(qw_pdf_page_analysis_layout(analysis) == NULL,
              "empty layout NULL");
        CHECK(qw_pdf_page_analysis_semantic(analysis) != NULL,
              "empty semantic present");
        qw_pdf_page_analysis_destroy(analysis);
        analysis = NULL;
    }
    close_doc(doc, arena);

    CHECK(analyze_fixture("t13_vector.pdf", &doc, &arena, &analysis),
          "vector analyzes");
    if (analysis != NULL) {
        CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK,
              "vector info");
        CHECK(info.page_class == QW_PDF_PAGE_CLASS_VECTOR_ONLY,
              "vector class");
        CHECK(has_flag(&info, QW_PDF_PAGE_FLAG_HAS_VECTOR_PAINT) &&
                  info.cluster_count == 0u && info.image_count == 0u,
              "vector evidence");
        CHECK(!has_flag(&info, QW_PDF_PAGE_FLAG_HAS_TEXT_LAYER) &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_HAS_REAL_IMAGES),
              "vector no text/images");
        qw_pdf_page_analysis_destroy(analysis);
        analysis = NULL;
    }
    close_doc(doc, arena);

    CHECK(analyze_fixture("t13_scan_only.pdf", &doc, &arena, &analysis),
          "scan_only analyzes");
    if (analysis != NULL) {
        CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK,
              "scan info");
        CHECK(info.page_class == QW_PDF_PAGE_CLASS_IMAGE_ONLY,
              "scan image-only class");
        CHECK(info.confidence == QW_PDF_PAGE_CONFIDENCE_HIGH,
              "scan confidence");
        CHECK(info.image_count == 1u && info.page_covering_image_count == 1u,
              "scan one covering image");
        CHECK(near(info.page_image_coverage, 1.0, 1e-9),
              "scan coverage 1.0");
        CHECK(has_flag(&info, QW_PDF_PAGE_FLAG_SCAN_CANDIDATE) &&
                  has_flag(&info, QW_PDF_PAGE_FLAG_HAS_PAGE_COVERING_IMAGE),
              "scan candidate flags");
        CHECK(!has_flag(&info, QW_PDF_PAGE_FLAG_HIDDEN_OCR_LAYER),
              "scan only has no OCR layer");
        CHECK(qw_pdf_page_analysis_image_count(analysis) == 1u,
              "scan image accessor");
        CHECK(qw_pdf_page_analysis_image(analysis, 0u) != NULL &&
                  strcmp(qw_pdf_page_analysis_image(analysis, 0u)
                             ->resource_name,
                         "Im0") == 0,
              "scan image identity");
        expect_copy(analysis, QW_PDF_COPY_MASK_ALL, "", "scan copy");
        qw_pdf_page_analysis_destroy(analysis);
        analysis = NULL;
    }
    close_doc(doc, arena);
}

/* ---------------------------------------------------------- visible text --- */

static void test_visible_and_mixed(void) {
    QwPdfDocument *doc = NULL;
    QwArena *arena = NULL;
    QwPdfPageAnalysis *analysis = NULL;
    QwPdfPageAnalysisInfo info;
    const QwPdfClusterAnalysis *cluster;
    size_t i;

    CHECK(analyze_fixture("t13_visible_text.pdf", &doc, &arena, &analysis),
          "visible_text analyzes");
    if (analysis != NULL) {
        CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK,
              "visible info");
        CHECK(info.page_class == QW_PDF_PAGE_CLASS_VISIBLE_TEXT_ONLY,
              "visible class");
        CHECK(info.cluster_count == 9u && info.visible_cluster_count == 8u &&
                  info.hidden_cluster_count == 0u &&
                  info.unknown_cluster_count == 0u &&
                  info.blank_cluster_count == 1u,
              "visible counts");
        CHECK(info.visible_text_bytes == 9u &&
                  info.searchable_text_bytes == 9u &&
                  info.all_text_bytes == 9u && info.hidden_text_bytes == 0u,
              "visible bytes");
        CHECK(has_flag(&info, QW_PDF_PAGE_FLAG_HAS_VISIBLE_TEXT) &&
                  has_flag(&info, QW_PDF_PAGE_FLAG_HAS_BLANK_TEXT) &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_HAS_HIDDEN_TEXT) &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_HAS_REAL_IMAGES) &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_HAS_ACTUAL_TEXT),
              "visible flags");
        CHECK(!has_flag2(&info, QW_PDF_PAGE_FLAG2_COLOR_UNKNOWN_PRESENT) &&
                  !has_flag2(&info, QW_PDF_PAGE_FLAG2_CLASS_HEURISTIC),
              "visible no unknown/heuristic");
        cluster = qw_pdf_page_analysis_cluster(analysis, 0u);
        CHECK(cluster != NULL &&
                  cluster->visibility == QW_PDF_ANALYSIS_VISIBILITY_VISIBLE &&
                  cluster->copy_class == QW_PDF_COPY_CLASS_VISIBLE &&
                  cluster->visibility_reasons == 0u &&
                  cluster->hidden_certainty == QW_PDF_ANALYSIS_CERTAINTY_NONE &&
                  cluster->render_mode == 0u,
              "visible first cluster");
        cluster = qw_pdf_page_analysis_cluster(analysis, 5u);
        CHECK(cluster != NULL &&
                  cluster->visibility == QW_PDF_ANALYSIS_VISIBILITY_BLANK &&
                  cluster->copy_class == QW_PDF_COPY_CLASS_BLANK &&
                  (cluster->cluster_flags & QW_PDF_CLUSTER_FLAG_BLANK) != 0u,
              "visible space cluster BLANK");
        for (i = 0u; i < 9u; ++i) {
            cluster = qw_pdf_page_analysis_cluster(analysis, i);
            CHECK(cluster != NULL, "visible cluster accessor");
            if (cluster != NULL) {
                CHECK(cluster->cluster_flags & QW_PDF_CLUSTER_FLAG_BLANK ||
                          cluster->cluster_flags == 0u,
                      "visible clusters carry no hidden flags");
            }
        }
        expect_copy(analysis, QW_PDF_COPY_MASK_VISIBLE, "Hello T13",
                    "visible copy");
        expect_copy(analysis, QW_PDF_COPY_MASK_HIDDEN, "", "visible hidden copy");
        expect_copy(analysis, QW_PDF_COPY_MASK_SEARCHABLE, "Hello T13",
                    "visible searchable");
        expect_copy(analysis, QW_PDF_COPY_MASK_ALL, "Hello T13", "visible all");
        expect_copy(analysis, 0x100u, "", "unknown mask bits ignored");
        CHECK(qw_pdf_page_analysis_layout(analysis) != NULL,
              "visible layout present");
        qw_pdf_page_analysis_destroy(analysis);
        analysis = NULL;
    }
    close_doc(doc, arena);

    CHECK(analyze_fixture("t13_mixed_visible.pdf", &doc, &arena, &analysis),
          "mixed analyzes");
    if (analysis != NULL) {
        CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK,
              "mixed info");
        CHECK(info.page_class == QW_PDF_PAGE_CLASS_VISIBLE_TEXT_AND_IMAGE,
              "mixed class");
        CHECK(info.visible_cluster_count == 8u && info.blank_cluster_count == 1u &&
                  info.image_count == 1u && info.page_covering_image_count == 0u,
              "mixed counts");
        CHECK(near(info.page_image_coverage, 400.0 / 6000.0, 1e-9),
              "mixed image coverage");
        CHECK(!has_flag(&info, QW_PDF_PAGE_FLAG_SCAN_CANDIDATE) &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_HIDDEN_OCR_LAYER),
              "mixed not scan candidate");
        expect_copy(analysis, QW_PDF_COPY_MASK_VISIBLE, "Visible 7",
                    "mixed copy");
        expect_copy(analysis, QW_PDF_COPY_MASK_ALL, "Visible 7", "mixed all");
        qw_pdf_page_analysis_destroy(analysis);
        analysis = NULL;
    }
    close_doc(doc, arena);
}

/* --------------------------------------------------------------- OCR/scan --- */

static void test_hidden_ocr_and_bad_image(void) {
    QwPdfDocument *doc = NULL;
    QwArena *arena = NULL;
    QwPdfPageAnalysis *analysis = NULL;
    QwPdfPageAnalysisInfo info;
    const QwPdfSemanticImage *image;
    const QwPdfClusterAnalysis *cluster;
    QwPdfSemanticResult *before = NULL;
    QwPdfSemanticResult *after = NULL;
    QwPdfSemanticInfo before_info;
    QwPdfSemanticInfo after_info;
    const QwPdfPage *page;
    size_t i;

    CHECK(analyze_fixture("t13_hidden_ocr.pdf", &doc, &arena, &analysis),
          "hidden_ocr analyzes");
    if (analysis != NULL) {
        CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK,
              "hidden_ocr info");
        CHECK(info.page_class == QW_PDF_PAGE_CLASS_HIDDEN_TEXT_AND_IMAGE,
              "hidden_ocr class");
        CHECK(info.confidence == QW_PDF_PAGE_CONFIDENCE_HIGH,
              "hidden_ocr deterministic confidence");
        CHECK(info.cluster_count == 10u && info.visible_cluster_count == 0u &&
                  info.hidden_cluster_count == 9u &&
                  info.blank_cluster_count == 1u,
              "hidden_ocr counts");
        CHECK(has_flag(&info, QW_PDF_PAGE_FLAG_HIDDEN_OCR_LAYER) &&
                  has_flag(&info, QW_PDF_PAGE_FLAG_SCAN_CANDIDATE) &&
                  has_flag(&info, QW_PDF_PAGE_FLAG_HAS_HIDDEN_TEXT) &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_HAS_VISIBLE_TEXT),
              "hidden_ocr flags");
        CHECK(info.tr_hidden_cluster_count == 9u &&
                  info.color_hidden_cluster_count == 0u &&
                  info.layer_hidden_cluster_count == 0u,
              "hidden_ocr reason counts");
        CHECK(info.ocr_text_bytes == 10u && info.visible_text_bytes == 0u &&
                  info.hidden_text_bytes == 0u &&
                  info.searchable_text_bytes == 10u &&
                  info.all_text_bytes == 10u,
              "hidden_ocr bytes");
        image = qw_pdf_page_analysis_image(analysis, 0u);
        CHECK(image != NULL && image->kind == QW_PDF_SEMANTIC_IMAGE_XOBJECT &&
                  image->object_number == 5 && image->resource_name != NULL &&
                  strcmp(image->resource_name, "Im0") == 0 &&
                  image->pixel_width == 4u && image->pixel_height == 4u &&
                  near(image->bbox.x0, 0.0, 1e-9) &&
                  near(image->bbox.y1, 60.0, 1e-9),
              "hidden_ocr real image kept");
        for (i = 0u; i < 10u; ++i) {
            cluster = qw_pdf_page_analysis_cluster(analysis, i);
            CHECK(cluster != NULL, "hidden_ocr cluster");
            if (cluster == NULL) continue;
            if (i == 7u) {
                CHECK(cluster->visibility ==
                              QW_PDF_ANALYSIS_VISIBILITY_BLANK &&
                          cluster->copy_class == QW_PDF_COPY_CLASS_BLANK,
                      "hidden_ocr space remains blank");
            } else {
                CHECK(cluster->visibility ==
                              QW_PDF_ANALYSIS_VISIBILITY_HIDDEN &&
                          cluster->copy_class == QW_PDF_COPY_CLASS_OCR &&
                          (cluster->visibility_reasons &
                           QW_PDF_HIDDEN_REASON_RENDER_MODE) != 0u &&
                          cluster->hidden_certainty ==
                              QW_PDF_ANALYSIS_CERTAINTY_CERTAIN,
                      "hidden_ocr cluster Tr3 hidden / OCR copy class");
            }
        }
        expect_copy(analysis, QW_PDF_COPY_MASK_SEARCHABLE, "SCANNED 42",
                    "hidden_ocr searchable copy");
        expect_copy(analysis, QW_PDF_COPY_MASK_OCR, "SCANNED 42",
                    "hidden_ocr OCR copy");
        expect_copy(analysis, QW_PDF_COPY_MASK_VISIBLE, "",
                    "hidden_ocr visible copy empty");
        expect_copy(analysis, QW_PDF_COPY_MASK_HIDDEN, "",
                    "hidden_ocr non-OCR hidden copy empty");
        expect_copy(analysis, QW_PDF_COPY_MASK_ALL, "SCANNED 42",
                    "hidden_ocr all copy");
        qw_pdf_page_analysis_destroy(analysis);
        analysis = NULL;
    }
    close_doc(doc, arena);

    /* T08 semantic semantics are unchanged by the opt-in analysis. */
    {
        char path[1024];
        fixture_path(path, sizeof(path), "t13_hidden_ocr.pdf");
        if (open_path(path, &doc, &arena)) {
            page = qw_pdf_page(doc, 0u);
            CHECK(qw_pdf_extract_semantic(doc, page, arena, 0u, NULL, &before,
                                          NULL) == QW_STATUS_OK,
                  "semantic before");
            memset(&before_info, 0, sizeof(before_info));
            if (before != NULL) {
                (void)qw_pdf_semantic_result_info(before, &before_info);
            }
            CHECK(qw_pdf_analyze_page(doc, page, arena, 0u, NULL, &analysis,
                                      NULL) == QW_STATUS_OK,
                  "analysis between semantic calls");
            CHECK(qw_pdf_extract_semantic(doc, page, arena, 0u, NULL, &after,
                                          NULL) == QW_STATUS_OK,
                  "semantic after");
            memset(&after_info, 0, sizeof(after_info));
            if (after != NULL) {
                (void)qw_pdf_semantic_result_info(after, &after_info);
            }
            CHECK(before_info.cluster_count == 10u &&
                      before_info.invisible_cluster_count == 9u &&
                      before_info.blank_cluster_count == 1u &&
                      before_info.image_count == 1u &&
                      before_info.synthetic_glyph_image_count == 0u,
                  "T08 semantic hidden_ocr baseline unchanged");
            CHECK(after_info.cluster_count == before_info.cluster_count &&
                      after_info.invisible_cluster_count ==
                          before_info.invisible_cluster_count &&
                      after_info.blank_cluster_count ==
                          before_info.blank_cluster_count &&
                      after_info.image_count == before_info.image_count &&
                      after_info.synthetic_glyph_image_count == 0u,
                  "T08 semantic unchanged after analysis");
            qw_pdf_page_analysis_destroy(analysis);
            analysis = NULL;
            qw_pdf_semantic_result_destroy(before);
            qw_pdf_semantic_result_destroy(after);
            close_doc(doc, arena);
        }
    }

    /* An invalid DCTDecode payload must not be decoded (no raster/decoder). */
    CHECK(analyze_fixture("t13_bad_image.pdf", &doc, &arena, &analysis),
          "bad_image analyzes without decoding pixels");
    if (analysis != NULL) {
        CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK,
              "bad_image info");
        CHECK(info.page_class == QW_PDF_PAGE_CLASS_HIDDEN_TEXT_AND_IMAGE &&
                  info.hidden_cluster_count == 5u &&
                  info.blank_cluster_count == 1u &&
                  info.image_count == 1u && info.page_covering_image_count == 1u,
              "bad_image classification");
        CHECK(near(info.page_image_coverage, 1.0, 1e-9),
              "bad_image coverage");
        expect_copy(analysis, QW_PDF_COPY_MASK_SEARCHABLE, "JPEG 1",
                    "bad_image hidden OCR searchable");
        expect_copy(analysis, QW_PDF_COPY_MASK_VISIBLE, "",
                    "bad_image visible empty");
        qw_pdf_page_analysis_destroy(analysis);
        analysis = NULL;
    }
    close_doc(doc, arena);
}

/* ------------------------------------------------- duplicates/overlays --- */

static void test_duplicates_and_overlaps(void) {
    QwPdfDocument *doc = NULL;
    QwArena *arena = NULL;
    QwPdfPageAnalysis *analysis = NULL;
    QwPdfPageAnalysisInfo info;
    const QwPdfDuplicateGroup *group;
    const QwPdfClusterAnalysis *cluster;
    static const char *letters = "COPY";
    size_t i;

    CHECK(analyze_fixture("t13_double_layer.pdf", &doc, &arena, &analysis),
          "double_layer analyzes");
    if (analysis != NULL) {
        CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK,
              "double_layer info");
        CHECK(info.page_class == QW_PDF_PAGE_CLASS_VISIBLE_TEXT_ONLY &&
                  info.visible_cluster_count == 4u &&
                  info.hidden_cluster_count == 4u &&
                  info.duplicate_group_count == 4u,
              "double_layer counts");
        CHECK(has_flag(&info, QW_PDF_PAGE_FLAG_DOUBLE_TEXT_LAYER) &&
                  has_flag(&info, QW_PDF_PAGE_FLAG_HAS_HIDDEN_DUPLICATE_GROUP) &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_HAS_VISIBLE_OVERLAP) &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_HIDDEN_OCR_LAYER),
              "double_layer flags");
        CHECK(info.hidden_duplicate_cluster_count == 8u &&
                  info.visible_overlap_cluster_count == 0u,
              "double_layer duplicate counts");
        for (i = 0u; i < 4u; ++i) {
            group = qw_pdf_page_analysis_duplicate_group(analysis, i);
            CHECK(group != NULL && group->kind == QW_PDF_DUPLICATE_HIDDEN_PAIR &&
                      group->member_count == 2u && group->visible_count == 1u &&
                      group->hidden_count == 1u && group->text != NULL &&
                      group->text[0] == letters[i] &&
                      group->text[1] == '\0',
                  "double_layer hidden-pair group");
            cluster = qw_pdf_page_analysis_cluster(analysis, i);
            CHECK(cluster != NULL &&
                      cluster->visibility ==
                          QW_PDF_ANALYSIS_VISIBILITY_VISIBLE &&
                      cluster->duplicate_group == i + 1u &&
                      cluster->duplicate_kind == QW_PDF_DUPLICATE_HIDDEN_PAIR &&
                      (cluster->cluster_flags &
                       QW_PDF_CLUSTER_FLAG_DUPLICATE_MEMBER) != 0u,
                  "double_layer visible member");
            cluster = qw_pdf_page_analysis_cluster(analysis, i + 4u);
            CHECK(cluster != NULL &&
                      cluster->visibility ==
                          QW_PDF_ANALYSIS_VISIBILITY_HIDDEN &&
                      cluster->copy_class == QW_PDF_COPY_CLASS_HIDDEN &&
                      (cluster->visibility_reasons &
                       QW_PDF_HIDDEN_REASON_RENDER_MODE) != 0u &&
                      cluster->duplicate_group == i + 1u &&
                      cluster->duplicate_kind == QW_PDF_DUPLICATE_HIDDEN_PAIR,
                  "double_layer hidden member");
        }
        expect_copy(analysis, QW_PDF_COPY_MASK_VISIBLE, "COPY",
                    "double_layer visible copy");
        expect_copy(analysis, QW_PDF_COPY_MASK_HIDDEN, "COPY",
                    "double_layer hidden copy");
        expect_copy(analysis, QW_PDF_COPY_MASK_SEARCHABLE, "COPY",
                    "double_layer searchable excludes hidden non-OCR");
        expect_copy(analysis, QW_PDF_COPY_MASK_ALL, "COPYCOPY",
                    "double_layer all keeps both layers");
        qw_pdf_page_analysis_destroy(analysis);
        analysis = NULL;
    }
    close_doc(doc, arena);

    CHECK(analyze_fixture("t13_visible_overlap.pdf", &doc, &arena, &analysis),
          "visible_overlap analyzes");
    if (analysis != NULL) {
        CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK,
              "visible_overlap info");
        CHECK(info.page_class == QW_PDF_PAGE_CLASS_VISIBLE_TEXT_ONLY &&
                  info.visible_cluster_count == 8u &&
                  info.hidden_cluster_count == 0u &&
                  info.duplicate_group_count == 4u,
              "visible_overlap counts");
        CHECK(has_flag(&info, QW_PDF_PAGE_FLAG_HAS_VISIBLE_OVERLAP) &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_DOUBLE_TEXT_LAYER) &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_HAS_HIDDEN_DUPLICATE_GROUP) &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_HAS_HIDDEN_TEXT),
              "visible_overlap flags");
        CHECK(info.visible_overlap_cluster_count == 8u &&
                  info.hidden_duplicate_cluster_count == 0u,
              "visible_overlap counts 8");
        for (i = 0u; i < 4u; ++i) {
            group = qw_pdf_page_analysis_duplicate_group(analysis, i);
            CHECK(group != NULL &&
                      group->kind == QW_PDF_DUPLICATE_VISIBLE_OVERLAP &&
                      group->member_count == 2u && group->visible_count == 2u &&
                      group->hidden_count == 0u,
                  "visible_overlap group kept, not hidden");
            cluster = qw_pdf_page_analysis_cluster(analysis, i);
            CHECK(cluster != NULL &&
                      cluster->visibility ==
                          QW_PDF_ANALYSIS_VISIBILITY_VISIBLE &&
                      cluster->duplicate_kind ==
                          QW_PDF_DUPLICATE_VISIBLE_OVERLAP,
                  "visible_overlap visible member");
        }
        CHECK(info.all_text_bytes == 8u, "visible_overlap all bytes");
        expect_copy(analysis, QW_PDF_COPY_MASK_VISIBLE, "BOLDBOLD",
                    "visible_overlap copy keeps real duplicate");
        expect_copy(analysis, QW_PDF_COPY_MASK_HIDDEN, "",
                    "visible_overlap hidden copy empty");
        qw_pdf_page_analysis_destroy(analysis);
        analysis = NULL;
    }
    close_doc(doc, arena);

    /* Same text at different positions: not a duplicate. */
    CHECK(analyze_fixture("t13_same_text_diff_pos.pdf", &doc, &arena,
                          &analysis),
          "same_text_diff_pos analyzes");
    if (analysis != NULL) {
        CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK,
              "same_text_diff_pos info");
        CHECK(info.visible_cluster_count == 8u &&
                  info.duplicate_group_count == 0u &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_HAS_VISIBLE_OVERLAP) &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_DOUBLE_TEXT_LAYER),
              "same text at different positions is not a duplicate");
        expect_copy(analysis, QW_PDF_COPY_MASK_VISIBLE, "COPYCOPY",
                    "same_text_diff_pos copy");
        qw_pdf_page_analysis_destroy(analysis);
        analysis = NULL;
    }
    close_doc(doc, arena);
}

/* ------------------------------------------- paint state / hidden reasons --- */

static void test_paint_hidden_reasons(void) {
    QwPdfDocument *doc = NULL;
    QwArena *arena = NULL;
    QwPdfPageAnalysis *analysis = NULL;
    QwPdfPageAnalysisInfo info;
    const QwPdfClusterAnalysis *cluster;
    size_t i;

    CHECK(analyze_fixture("t13_stroke_fill.pdf", &doc, &arena, &analysis),
          "stroke_fill analyzes");
    if (analysis != NULL) {
        CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK,
              "stroke_fill info");
        CHECK(info.page_class == QW_PDF_PAGE_CLASS_VISIBLE_TEXT_ONLY &&
                  info.visible_cluster_count == 8u &&
                  info.hidden_cluster_count == 0u,
              "stroke/fill text is visible");
        CHECK(!has_flag(&info, QW_PDF_PAGE_FLAG_HAS_WHITE_OR_BG_TEXT) &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_HAS_HIDDEN_TEXT),
              "stroke/fill not hidden by white fill");
        for (i = 0u; i < 4u; ++i) {
            cluster = qw_pdf_page_analysis_cluster(analysis, i);
            CHECK(cluster != NULL &&
                      cluster->visibility ==
                          QW_PDF_ANALYSIS_VISIBILITY_VISIBLE &&
                      cluster->render_mode == 2u &&
                      cluster->fill_rgb == 0xFFFFFFu &&
                      cluster->stroke_rgb == 0x000000u &&
                      cluster->visibility_reasons == 0u,
                  "Tr 2 white fill + black stroke visible");
        }
        for (i = 4u; i < 8u; ++i) {
            cluster = qw_pdf_page_analysis_cluster(analysis, i);
            CHECK(cluster != NULL &&
                      cluster->visibility ==
                          QW_PDF_ANALYSIS_VISIBILITY_VISIBLE &&
                      cluster->render_mode == 1u &&
                      cluster->stroke_rgb == 0x000000u,
                  "Tr 1 black stroke visible");
        }
        expect_copy(analysis, QW_PDF_COPY_MASK_VISIBLE, "EDGELINE",
                    "stroke_fill copy");
        qw_pdf_page_analysis_destroy(analysis);
        analysis = NULL;
    }
    close_doc(doc, arena);

    CHECK(analyze_fixture("t13_transparent.pdf", &doc, &arena, &analysis),
          "transparent analyzes");
    if (analysis != NULL) {
        CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK,
              "transparent info");
        CHECK(info.visible_cluster_count == 4u &&
                  info.hidden_cluster_count == 4u &&
                  info.alpha_hidden_cluster_count == 4u,
              "transparent counts");
        CHECK(has_flag(&info, QW_PDF_PAGE_FLAG_HAS_TRANSPARENT_TEXT) &&
                  has_flag(&info, QW_PDF_PAGE_FLAG_HAS_HIDDEN_TEXT) &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_HAS_WHITE_OR_BG_TEXT),
              "transparent flags");
        for (i = 0u; i < 4u; ++i) {
            cluster = qw_pdf_page_analysis_cluster(analysis, i);
            CHECK(cluster != NULL &&
                      cluster->visibility ==
                          QW_PDF_ANALYSIS_VISIBILITY_HIDDEN &&
                      (cluster->visibility_reasons &
                       QW_PDF_HIDDEN_REASON_ALPHA_ZERO) != 0u &&
                      cluster->hidden_certainty ==
                          QW_PDF_ANALYSIS_CERTAINTY_CERTAIN &&
                      cluster->copy_class == QW_PDF_COPY_CLASS_HIDDEN &&
                      near(cluster->fill_alpha, 0.0, 1e-9),
                  "alpha 0 text hidden");
        }
        for (i = 4u; i < 8u; ++i) {
            cluster = qw_pdf_page_analysis_cluster(analysis, i);
            CHECK(cluster != NULL &&
                      cluster->visibility ==
                          QW_PDF_ANALYSIS_VISIBILITY_VISIBLE &&
                      cluster->copy_class == QW_PDF_COPY_CLASS_VISIBLE &&
                      near(cluster->fill_alpha, 0.5, 1e-9),
                  "alpha 0.5 text visible and transparent");
        }
        expect_copy(analysis, QW_PDF_COPY_MASK_VISIBLE, "HALF",
                    "transparent visible copy");
        expect_copy(analysis, QW_PDF_COPY_MASK_HIDDEN, "GONE",
                    "transparent hidden copy");
        expect_copy(analysis, QW_PDF_COPY_MASK_ALL, "GONEHALF",
                    "transparent all copy");
        qw_pdf_page_analysis_destroy(analysis);
        analysis = NULL;
    }
    close_doc(doc, arena);

    CHECK(analyze_fixture("t13_layer_off.pdf", &doc, &arena, &analysis),
          "layer_off analyzes");
    if (analysis != NULL) {
        CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK,
              "layer_off info");
        CHECK(info.visible_cluster_count == 5u &&
                  info.hidden_cluster_count == 6u &&
                  info.layer_hidden_cluster_count == 6u,
              "layer_off counts");
        CHECK(has_flag(&info, QW_PDF_PAGE_FLAG_HAS_CLOSED_LAYER_TEXT) &&
                  has_flag(&info, QW_PDF_PAGE_FLAG_HAS_HIDDEN_TEXT) &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_HIDDEN_OCR_LAYER),
              "layer_off flags");
        for (i = 5u; i < 11u; ++i) {
            cluster = qw_pdf_page_analysis_cluster(analysis, i);
            CHECK(cluster != NULL &&
                      cluster->visibility ==
                          QW_PDF_ANALYSIS_VISIBILITY_HIDDEN &&
                      (cluster->visibility_reasons &
                       QW_PDF_HIDDEN_REASON_LAYER_OFF) != 0u &&
                      cluster->hidden_certainty ==
                          QW_PDF_ANALYSIS_CERTAINTY_CERTAIN,
                  "closed layer text hidden");
        }
        expect_copy(analysis, QW_PDF_COPY_MASK_VISIBLE, "SHOWN",
                    "layer_off visible copy");
        expect_copy(analysis, QW_PDF_COPY_MASK_HIDDEN, "HIDDEN",
                    "layer_off hidden copy");
        expect_copy(analysis, QW_PDF_COPY_MASK_SEARCHABLE, "SHOWN",
                    "layer_off searchable");
        expect_copy(analysis, QW_PDF_COPY_MASK_ALL, "SHOWNHIDDEN",
                    "layer_off all copy");
        qw_pdf_page_analysis_destroy(analysis);
        analysis = NULL;
    }
    close_doc(doc, arena);

    CHECK(analyze_fixture("t13_white_text.pdf", &doc, &arena, &analysis),
          "white_text analyzes");
    if (analysis != NULL) {
        CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK,
              "white_text info");
        CHECK(info.page_class == QW_PDF_PAGE_CLASS_HIDDEN_TEXT_ONLY &&
                  info.confidence == QW_PDF_PAGE_CONFIDENCE_MEDIUM &&
                  info.color_hidden_cluster_count == 5u &&
                  info.hidden_cluster_count == 5u,
              "white_text heuristic classification");
        CHECK(has_flag(&info, QW_PDF_PAGE_FLAG_HAS_WHITE_OR_BG_TEXT) &&
                  has_flag2(&info, QW_PDF_PAGE_FLAG2_CLASS_HEURISTIC) &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_HIDDEN_OCR_LAYER),
              "white_text flags");
        for (i = 0u; i < 5u; ++i) {
            cluster = qw_pdf_page_analysis_cluster(analysis, i);
            CHECK(cluster != NULL &&
                      cluster->visibility ==
                          QW_PDF_ANALYSIS_VISIBILITY_HIDDEN &&
                      (cluster->visibility_reasons &
                       QW_PDF_HIDDEN_REASON_PAINT_MATCHES_BACKGROUND) != 0u &&
                      cluster->hidden_certainty ==
                          QW_PDF_ANALYSIS_CERTAINTY_LIKELY,
                  "white text hidden with LIKELY certainty");
        }
        expect_copy(analysis, QW_PDF_COPY_MASK_HIDDEN, "GHOST",
                    "white_text hidden copy");
        expect_copy(analysis, QW_PDF_COPY_MASK_SEARCHABLE, "",
                    "white_text not searchable OCR");
        expect_copy(analysis, QW_PDF_COPY_MASK_ALL, "GHOST",
                    "white_text all copy");
        qw_pdf_page_analysis_destroy(analysis);
        analysis = NULL;
    }
    close_doc(doc, arena);

    /* White text over a real image: colour unknown, conservative visible. */
    CHECK(analyze_fixture("t13_white_on_image.pdf", &doc, &arena, &analysis),
          "white_on_image analyzes");
    if (analysis != NULL) {
        CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK,
              "white_on_image info");
        CHECK(info.page_class == QW_PDF_PAGE_CLASS_VISIBLE_TEXT_AND_IMAGE &&
                  info.confidence == QW_PDF_PAGE_CONFIDENCE_MEDIUM &&
                  info.visible_cluster_count == 6u &&
                  info.hidden_cluster_count == 0u &&
                  info.color_hidden_cluster_count == 0u,
              "white_on_image conservative classification");
        CHECK(has_flag2(&info, QW_PDF_PAGE_FLAG2_COLOR_UNKNOWN_PRESENT) &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_HAS_WHITE_OR_BG_TEXT) &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_HAS_HIDDEN_TEXT),
              "white_on_image unknown colour flags");
        cluster = qw_pdf_page_analysis_cluster(analysis, 0u);
        CHECK(cluster != NULL &&
                  cluster->visibility == QW_PDF_ANALYSIS_VISIBILITY_VISIBLE &&
                  (cluster->visibility_reasons &
                   QW_PDF_HIDDEN_REASON_COLOR_UNKNOWN) != 0u &&
                  (cluster->cluster_flags &
                   QW_PDF_CLUSTER_FLAG_COLOR_UNKNOWN) != 0u,
              "white_on_image colour unknown cluster");
        expect_copy(analysis, QW_PDF_COPY_MASK_VISIBLE, "WHITE 1",
                    "white_on_image copy");
        qw_pdf_page_analysis_destroy(analysis);
        analysis = NULL;
    }
    close_doc(doc, arena);

    CHECK(analyze_fixture("t13_covered.pdf", &doc, &arena, &analysis),
          "covered analyzes");
    if (analysis != NULL) {
        CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK,
              "covered info");
        CHECK(info.page_class == QW_PDF_PAGE_CLASS_VISIBLE_TEXT_ONLY &&
                  info.confidence == QW_PDF_PAGE_CONFIDENCE_MEDIUM &&
                  info.visible_cluster_count == 3u &&
                  info.hidden_cluster_count == 6u &&
                  info.covered_hidden_cluster_count == 6u,
              "covered classification");
        CHECK(has_flag(&info, QW_PDF_PAGE_FLAG_HAS_COVERED_TEXT) &&
                  has_flag(&info, QW_PDF_PAGE_FLAG_HAS_VECTOR_PAINT) &&
                  has_flag2(&info, QW_PDF_PAGE_FLAG2_CLASS_HEURISTIC),
              "covered flags");
        for (i = 0u; i < 6u; ++i) {
            cluster = qw_pdf_page_analysis_cluster(analysis, i);
            CHECK(cluster != NULL &&
                      cluster->visibility ==
                          QW_PDF_ANALYSIS_VISIBILITY_HIDDEN &&
                      (cluster->visibility_reasons &
                       QW_PDF_HIDDEN_REASON_COVERED) != 0u &&
                      cluster->hidden_certainty ==
                          QW_PDF_ANALYSIS_CERTAINTY_LIKELY,
                  "covered text hidden");
        }
        for (i = 6u; i < 9u; ++i) {
            cluster = qw_pdf_page_analysis_cluster(analysis, i);
            CHECK(cluster != NULL &&
                      cluster->visibility ==
                          QW_PDF_ANALYSIS_VISIBILITY_VISIBLE,
                  "text after cover remains visible");
        }
        expect_copy(analysis, QW_PDF_COPY_MASK_VISIBLE, "TOP",
                    "covered visible copy");
        expect_copy(analysis, QW_PDF_COPY_MASK_HIDDEN, "BURIED",
                    "covered hidden copy");
        expect_copy(analysis, QW_PDF_COPY_MASK_ALL, "BURIEDTOP",
                    "covered all copy");
        qw_pdf_page_analysis_destroy(analysis);
        analysis = NULL;
    }
    close_doc(doc, arena);

    CHECK(analyze_fixture("t13_tiny.pdf", &doc, &arena, &analysis),
          "tiny analyzes");
    if (analysis != NULL) {
        CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK,
              "tiny info");
        CHECK(info.page_class == QW_PDF_PAGE_CLASS_HIDDEN_TEXT_ONLY &&
                  info.confidence == QW_PDF_PAGE_CONFIDENCE_MEDIUM &&
                  info.tiny_or_zero_cluster_count == 4u,
              "tiny classification");
        CHECK(has_flag(&info, QW_PDF_PAGE_FLAG_HAS_TINY_OR_ZERO_SIZE_TEXT) &&
                  has_flag2(&info, QW_PDF_PAGE_FLAG2_CLASS_HEURISTIC) &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_HAS_WHITE_OR_BG_TEXT),
              "tiny flags");
        cluster = qw_pdf_page_analysis_cluster(analysis, 0u);
        CHECK(cluster != NULL &&
                  cluster->visibility == QW_PDF_ANALYSIS_VISIBILITY_HIDDEN &&
                  (cluster->visibility_reasons &
                   QW_PDF_HIDDEN_REASON_TINY_SIZE) != 0u &&
                  cluster->hidden_certainty ==
                      QW_PDF_ANALYSIS_CERTAINTY_LIKELY &&
                  near(cluster->effective_em_size, 0.3, 1e-6),
              "tiny em hidden");
        expect_copy(analysis, QW_PDF_COPY_MASK_HIDDEN, "TINY",
                    "tiny hidden copy");
        qw_pdf_page_analysis_destroy(analysis);
        analysis = NULL;
    }
    close_doc(doc, arena);
}

/* ------------------------------------------------------------- geometry --- */

static void test_geometry(void) {
    QwPdfDocument *doc = NULL;
    QwArena *arena = NULL;
    QwPdfPageAnalysis *analysis = NULL;
    QwPdfPageAnalysisInfo info;
    const QwPdfClusterAnalysis *cluster;
    size_t i;

    CHECK(analyze_fixture("t13_geometry.pdf", &doc, &arena, &analysis),
          "geometry analyzes");
    if (analysis == NULL) return;
    CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK,
          "geometry info");
    CHECK(info.page_class == QW_PDF_PAGE_CLASS_VISIBLE_TEXT_ONLY &&
              info.confidence == QW_PDF_PAGE_CONFIDENCE_HIGH &&
              info.cluster_count == 13u && info.visible_cluster_count == 2u &&
              info.hidden_cluster_count == 11u &&
              info.geometry_hidden_cluster_count == 11u,
          "geometry counts");
    CHECK(has_flag(&info, QW_PDF_PAGE_FLAG_HAS_OUT_OF_PAGE_TEXT) &&
              has_flag(&info, QW_PDF_PAGE_FLAG_HAS_OUTSIDE_CROP_TEXT) &&
              has_flag(&info, QW_PDF_PAGE_FLAG_HAS_CLIPPED_TEXT) &&
              !has_flag(&info, QW_PDF_PAGE_FLAG_HAS_WHITE_OR_BG_TEXT) &&
              !has_flag2(&info, QW_PDF_PAGE_FLAG2_CLASS_HEURISTIC),
          "geometry flags");
    for (i = 0u; i < 2u; ++i) {
        cluster = qw_pdf_page_analysis_cluster(analysis, i);
        CHECK(cluster != NULL &&
                  cluster->visibility == QW_PDF_ANALYSIS_VISIBILITY_VISIBLE &&
                  near(cluster->view_coverage, 1.0, 1e-9) &&
                  near(cluster->media_coverage, 1.0, 1e-9),
              "inside text visible");
    }
    for (i = 2u; i < 6u; ++i) {
        cluster = qw_pdf_page_analysis_cluster(analysis, i);
        CHECK(cluster != NULL &&
                  cluster->visibility ==
                      QW_PDF_ANALYSIS_VISIBILITY_HIDDEN &&
                  (cluster->visibility_reasons &
                   QW_PDF_HIDDEN_REASON_OUTSIDE_CROP_BOX) != 0u &&
                  cluster->view_coverage <= 1e-9 &&
                  cluster->media_coverage > 0.99,
              "outside CropBox hidden");
    }
    for (i = 6u; i < 9u; ++i) {
        cluster = qw_pdf_page_analysis_cluster(analysis, i);
        CHECK(cluster != NULL &&
                  cluster->visibility ==
                      QW_PDF_ANALYSIS_VISIBILITY_HIDDEN &&
                  (cluster->visibility_reasons &
                   QW_PDF_HIDDEN_REASON_OUT_OF_PAGE) != 0u &&
                  cluster->media_coverage <= 1e-9,
              "outside MediaBox hidden");
    }
    for (i = 9u; i < 13u; ++i) {
        cluster = qw_pdf_page_analysis_cluster(analysis, i);
        CHECK(cluster != NULL &&
                  cluster->visibility ==
                      QW_PDF_ANALYSIS_VISIBILITY_HIDDEN &&
                  (cluster->visibility_reasons &
                   QW_PDF_HIDDEN_REASON_CLIPPED_OUT) != 0u &&
                  cluster->view_coverage <= 1e-9 &&
                  cluster->clip_coverage <= 1e-9,
              "clipped text hidden");
    }
    expect_copy(analysis, QW_PDF_COPY_MASK_VISIBLE, "IN", "geometry visible");
    expect_copy(analysis, QW_PDF_COPY_MASK_HIDDEN, "CROPOUTCLIP",
                "geometry hidden");
    expect_copy(analysis, QW_PDF_COPY_MASK_ALL, "INCROPOUTCLIP",
                "geometry all");
    qw_pdf_page_analysis_destroy(analysis);
    close_doc(doc, arena);
}

/* --------------------------------------------------- opt-in flag parity --- */

static void test_flag_parity(void) {
    QwPdfDocument *doc = NULL;
    QwArena *arena = NULL;
    QwPdfPageAnalysis *analysis = NULL;
    QwPdfPageAnalysisInfo info;
    const QwPdfPage *page;
    QwError error;
    char path[1024];

    fixture_path(path, sizeof(path), "t13_visible_text.pdf");
    if (!open_path(path, &doc, &arena)) {
        CHECK(0, "flag parity opens");
        return;
    }
    page = qw_pdf_page(doc, 0u);
    qw_error_clear(&error);
    CHECK(qw_pdf_analyze_page(doc, page, arena,
                              QW_PDF_TEXT_SKIP_GLYPH_IMAGES, NULL, &analysis,
                              &error) == QW_STATUS_OK,
          "analysis accepts SKIP_GLYPH_IMAGES");
    if (analysis != NULL) {
        CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK &&
                  info.page_class == QW_PDF_PAGE_CLASS_VISIBLE_TEXT_ONLY &&
                  info.visible_cluster_count == 8u,
              "skip flag keeps visible classification");
        expect_copy(analysis, QW_PDF_COPY_MASK_VISIBLE, "Hello T13",
                    "skip flag keeps copy");
        qw_pdf_page_analysis_destroy(analysis);
        analysis = NULL;
    }
    close_doc(doc, arena);
}

int main(void) {
    test_api_errors_and_report();
    test_empty_vector_scan();
    test_visible_and_mixed();
    test_hidden_ocr_and_bad_image();
    test_duplicates_and_overlaps();
    test_paint_hidden_reasons();
    test_geometry();
    test_flag_parity();
    printf("pdf_page_analysis_test: %d checks, %d failure(s)\n", g_checks,
           g_failures);
    return g_failures == 0 ? 0 : 1;
}
