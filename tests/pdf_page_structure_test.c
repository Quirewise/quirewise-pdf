/*
 * T13 structure, ActualText, Form-scope and unknown-text page analysis
 * tests (PDF side).
 *
 * Covers unknown/unmapped/artifact text, marked content / structure tree /
 * ParentTree / ActualText (valid and conflicting), hidden tagged content,
 * untagged content and Form-scope text matching.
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

/* ------------------------------------------------- unknown / unmapped etc --- */

static void test_unknown_unmapped_artifacts(void) {
    QwPdfDocument *doc = NULL;
    QwArena *arena = NULL;
    QwPdfPageAnalysis *analysis = NULL;
    QwPdfPageAnalysisInfo info;
    const QwPdfClusterAnalysis *cluster;
    size_t i;

    CHECK(analyze_fixture("t13_unrecognized.pdf", &doc, &arena, &analysis),
          "unrecognized analyzes");
    if (analysis != NULL) {
        CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK,
              "unrecognized info");
        CHECK(info.page_class == QW_PDF_PAGE_CLASS_UNRECOGNIZED &&
                  info.confidence == QW_PDF_PAGE_CONFIDENCE_LOW &&
                  info.cluster_count == 2u &&
                  info.unknown_cluster_count == 2u &&
                  info.visible_cluster_count == 0u &&
                  info.hidden_cluster_count == 0u,
              "unrecognized unknown-only counts");
        CHECK(has_flag(&info, QW_PDF_PAGE_FLAG_HAS_UNKNOWN_TEXT) &&
                  has_flag(&info, QW_PDF_PAGE_FLAG_HAS_UNMAPPED_TEXT) &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_HAS_HIDDEN_TEXT) &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_HAS_VISIBLE_TEXT) &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_HIDDEN_OCR_LAYER),
              "unrecognized flags: unknown is not hidden");
        for (i = 0u; i < 2u; ++i) {
            cluster = qw_pdf_page_analysis_cluster(analysis, i);
            CHECK(cluster != NULL &&
                      cluster->visibility ==
                          QW_PDF_ANALYSIS_VISIBILITY_UNKNOWN &&
                      cluster->copy_class == QW_PDF_COPY_CLASS_UNKNOWN &&
                      (cluster->visibility_reasons &
                       QW_PDF_HIDDEN_REASON_FONT_UNRESOLVED) != 0u &&
                      cluster->hidden_certainty ==
                          QW_PDF_ANALYSIS_CERTAINTY_NONE,
                  "unresolved font stays UNKNOWN");
        }
        CHECK(qw_pdf_page_analysis_diagnostic_count(analysis) == 2u,
              "unrecognized diagnostics");
        expect_copy(analysis, QW_PDF_COPY_MASK_ALL, "",
                    "unrecognized no fabricated text");
        qw_pdf_page_analysis_destroy(analysis);
        analysis = NULL;
    }
    close_doc(doc, arena);

    CHECK(analyze_fixture("t13_unmapped.pdf", &doc, &arena, &analysis),
          "unmapped analyzes");
    if (analysis != NULL) {
        CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK,
              "unmapped info");
        CHECK(info.page_class == QW_PDF_PAGE_CLASS_VISIBLE_TEXT_ONLY &&
                  info.visible_cluster_count == 2u &&
                  info.unmapped_cluster_count == 2u,
              "unmapped visible counts");
        CHECK(has_flag(&info, QW_PDF_PAGE_FLAG_HAS_UNMAPPED_TEXT) &&
                  has_flag(&info, QW_PDF_PAGE_FLAG_HAS_VISIBLE_TEXT) &&
                  info.visible_text_bytes == 0u && info.all_text_bytes == 0u,
              "unmapped no fabricated bytes");
        expect_copy(analysis, QW_PDF_COPY_MASK_VISIBLE, "",
                    "unmapped copy empty");
        expect_copy(analysis, QW_PDF_COPY_MASK_ALL, "", "unmapped all empty");
        qw_pdf_page_analysis_destroy(analysis);
        analysis = NULL;
    }
    close_doc(doc, arena);

    CHECK(analyze_fixture("t13_artifacts.pdf", &doc, &arena, &analysis),
          "artifacts analyzes");
    if (analysis != NULL) {
        CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK,
              "artifacts info");
        CHECK(info.visible_cluster_count == 5u && info.blank_cluster_count == 1u &&
                  info.marked_content_count == 1u,
              "artifacts counts");
        CHECK(has_flag(&info, QW_PDF_PAGE_FLAG_HAS_ARTIFACTS) &&
                  has_flag(&info, QW_PDF_PAGE_FLAG_HAS_MARKED_CONTENT),
              "artifacts flags");
        for (i = 0u; i < 6u; ++i) {
            cluster = qw_pdf_page_analysis_cluster(analysis, i);
            CHECK(cluster != NULL &&
                      (cluster->cluster_flags &
                       QW_PDF_CLUSTER_FLAG_ARTIFACT) != 0u,
                  "artifact flag on text");
        }
        expect_copy(analysis, QW_PDF_COPY_MASK_VISIBLE, "PAGE 1",
                    "artifacts copy");
        qw_pdf_page_analysis_destroy(analysis);
        analysis = NULL;
    }
    close_doc(doc, arena);
}

/* --------------------------------------------------- ActualText / tagged --- */

static void test_actualtext_and_structure(void) {
    QwPdfDocument *doc = NULL;
    QwArena *arena = NULL;
    QwPdfPageAnalysis *analysis = NULL;
    QwPdfPageAnalysisInfo info;
    const QwPdfActualTextSpan *span;
    const QwPdfStructElement *element;
    const QwPdfMcidInfo *mcid;
    const QwPdfStructConflict *conflict;
    const QwPdfClusterAnalysis *cluster;
    const uint32_t *mcids;
    uint32_t mcid_count = 0u;
    int saw_duplicate_content = 0;
    int saw_duplicate_struct = 0;
    int saw_missing_in_content = 0;
    int saw_parent_mismatch = 0;
    int saw_tagged_hidden = 0;
    int saw_actualtext_conflict = 0;
    size_t i;

    CHECK(analyze_fixture("t13_marked_actualtext.pdf", &doc, &arena,
                          &analysis),
          "marked_actualtext analyzes");
    if (analysis != NULL) {
        CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK,
              "marked_actualtext info");
        CHECK(info.actual_text_span_count == 1u &&
                  info.marked_content_count == 1u &&
                  has_flag(&info, QW_PDF_PAGE_FLAG_HAS_ACTUAL_TEXT) &&
                  has_flag(&info, QW_PDF_PAGE_FLAG_HAS_MARKED_CONTENT) &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_HAS_STRUCTURE_TREE),
              "marked_actualtext flags");
        span = qw_pdf_page_analysis_actual_text(analysis, 0u);
        CHECK(span != NULL && strcmp(span->text, "fi") == 0 &&
                  span->source_flags ==
                      (QW_PDF_ACTUAL_TEXT_FLAG_MARKED_CONTENT |
                       QW_PDF_ACTUAL_TEXT_FLAG_ASSIGNED) &&
                  span->cluster_count == 2u && span->tag != NULL &&
                  strcmp(span->tag, "Span") == 0 && span->mcid ==
                      QW_PDF_PAGE_ANALYSIS_NO_MCID,
              "marked ActualText span");
        for (i = 0u; i < 2u; ++i) {
            cluster = qw_pdf_page_analysis_cluster(analysis, i);
            CHECK(cluster != NULL && cluster->actual_text_span == 1u &&
                      (cluster->cluster_flags &
                       QW_PDF_CLUSTER_FLAG_HAS_ACTUAL_TEXT) != 0u,
                  "clusters reference the marked ActualText");
        }
        expect_copy(analysis, QW_PDF_COPY_MASK_VISIBLE, "fi",
                    "ActualText replaces covered clusters once");
        expect_copy(analysis, QW_PDF_COPY_MASK_ALL, "fi", "ActualText all");
        qw_pdf_page_analysis_destroy(analysis);
        analysis = NULL;
    }
    close_doc(doc, arena);

    CHECK(analyze_fixture("t13_tagged.pdf", &doc, &arena, &analysis),
          "tagged analyzes");
    if (analysis != NULL) {
        CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK,
              "tagged info");
        CHECK(info.conflict_count == 0u &&
                  info.struct_element_count == 1u && info.mcid_count == 1u,
              "tagged clean structure");
        CHECK(has_flag(&info, QW_PDF_PAGE_FLAG_HAS_STRUCTURE_TREE) &&
                  has_flag(&info, QW_PDF_PAGE_FLAG_PAGE_TAGGED) &&
                  has_flag(&info, QW_PDF_PAGE_FLAG_STRUCTURE_VALID) &&
                  has_flag(&info, QW_PDF_PAGE_FLAG_HAS_MARKED_CONTENT) &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_UNTAGGED) &&
                  !has_flag(&info, QW_PDF_PAGE_FLAG_STRUCTURE_CONFLICT),
              "tagged valid flags");
        element = qw_pdf_page_analysis_struct_element(analysis, 0u);
        CHECK(element != NULL && element->ordinal == 1u &&
                  element->parent == 0u && element->depth == 0u &&
                  element->tag != NULL && strcmp(element->tag, "P") == 0 &&
                  element->actual_text == NULL &&
                  (element->flags &
                   QW_PDF_ELEMENT_FLAG_FROM_PARENT_TREE) != 0u &&
                  element->mcid_count == 1u,
              "tagged element P");
        mcids = qw_pdf_page_analysis_element_mcids(analysis, 0u, &mcid_count);
        CHECK(mcids != NULL && mcid_count == 1u && mcids[0] == 0u,
              "tagged element MCIDs");
        mcid = qw_pdf_page_analysis_mcid(analysis, 0u);
        CHECK(mcid != NULL && mcid->mcid == 0u &&
                  mcid->content_occurrences == 1u &&
                  mcid->cluster_count == 6u && mcid->visible_count == 6u &&
                  mcid->struct_element == 1u &&
                  mcid->struct_element_count == 1u &&
                  (mcid->flags & QW_PDF_MCID_FLAG_IN_CONTENT) != 0u &&
                  (mcid->flags & QW_PDF_MCID_FLAG_IN_STRUCTURE) != 0u,
              "tagged MCID 0 mapped");
        cluster = qw_pdf_page_analysis_cluster(analysis, 0u);
        CHECK(cluster != NULL && cluster->mcid == 0u &&
                  cluster->struct_element == 1u &&
                  (cluster->cluster_flags & QW_PDF_CLUSTER_FLAG_TAGGED) != 0u,
              "tagged cluster linked");
        expect_copy(analysis, QW_PDF_COPY_MASK_VISIBLE, "Tagged",
                    "tagged copy");
        qw_pdf_page_analysis_destroy(analysis);
        analysis = NULL;
    }
    close_doc(doc, arena);

    CHECK(analyze_fixture("t13_tagged_conflict.pdf", &doc, &arena, &analysis),
          "tagged_conflict analyzes");
    if (analysis == NULL) return;
    CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK,
          "tagged_conflict info");
    CHECK(info.page_class == QW_PDF_PAGE_CLASS_VISIBLE_TEXT_ONLY &&
              info.visible_cluster_count == 3u &&
              info.hidden_cluster_count == 1u &&
              info.struct_element_count == 2u &&
              info.mcid_count == 3u && info.conflict_count == 6u &&
              info.actual_text_span_count == 2u &&
              info.marked_content_count == 3u,
          "tagged_conflict counts");
    CHECK(has_flag(&info, QW_PDF_PAGE_FLAG_PAGE_TAGGED) &&
              has_flag(&info, QW_PDF_PAGE_FLAG_STRUCTURE_CONFLICT) &&
              has_flag(&info, QW_PDF_PAGE_FLAG_HAS_STRUCTURE_TREE) &&
              has_flag(&info, QW_PDF_PAGE_FLAG_HAS_ACTUAL_TEXT) &&
              !has_flag(&info, QW_PDF_PAGE_FLAG_STRUCTURE_VALID) &&
              !has_flag(&info, QW_PDF_PAGE_FLAG_UNTAGGED),
          "tagged_conflict flags");
    CHECK(has_flag(&info, QW_PDF_PAGE_FLAG_HAS_HIDDEN_TEXT) &&
              info.tr_hidden_cluster_count == 1u,
          "tagged_conflict hidden cluster");
    for (i = 0u; i < info.conflict_count; ++i) {
        conflict = qw_pdf_page_analysis_conflict(analysis, i);
        CHECK(conflict != NULL && conflict->code != NULL &&
                  conflict->detail != NULL && conflict->page_index == 0u,
              "conflict record");
        if (conflict == NULL) continue;
        if (strcmp(conflict->code,
                   QW_PDF_STRUCT_CONFLICT_CODE_DUPLICATE_CONTENT) == 0) {
            saw_duplicate_content = 1;
            CHECK(conflict->kind ==
                          QW_PDF_STRUCT_CONFLICT_MCID_DUPLICATE_CONTENT &&
                      conflict->mcid == 0u,
                  "duplicate content conflict");
        } else if (strcmp(conflict->code,
                          QW_PDF_STRUCT_CONFLICT_CODE_DUPLICATE_STRUCT) == 0) {
            saw_duplicate_struct = 1;
            CHECK(conflict->mcid == 0u, "duplicate struct MCID 0");
        } else if (strcmp(conflict->code,
                          QW_PDF_STRUCT_CONFLICT_CODE_MISSING_IN_CONTENT) ==
                   0) {
            saw_missing_in_content = 1;
            CHECK(conflict->mcid == 2u, "missing in content MCID 2");
        } else if (strcmp(conflict->code,
                          QW_PDF_STRUCT_CONFLICT_CODE_PARENT_MISMATCH) == 0) {
            saw_parent_mismatch = 1;
            CHECK(conflict->mcid == 2u && conflict->object_number == 8,
                  "parent mismatch on E2/MCID 2");
        } else if (strcmp(conflict->code,
                          QW_PDF_STRUCT_CONFLICT_CODE_TAGGED_HIDDEN_CONTENT) ==
                   0) {
            saw_tagged_hidden = 1;
            CHECK(conflict->mcid == 1u, "tagged hidden content MCID 1");
        } else if (strcmp(conflict->code,
                          QW_PDF_STRUCT_CONFLICT_CODE_ACTUALTEXT_CONFLICT) ==
                   0) {
            saw_actualtext_conflict = 1;
            CHECK(conflict->mcid == 0u, "ActualText conflict MCID 0");
        }
    }
    CHECK(saw_duplicate_content && saw_duplicate_struct &&
              saw_missing_in_content && saw_parent_mismatch &&
              saw_tagged_hidden && saw_actualtext_conflict,
          "all six structure conflicts observed");

    element = qw_pdf_page_analysis_struct_element(analysis, 0u);
    CHECK(element != NULL && element->ordinal == 1u &&
              element->tag != NULL && strcmp(element->tag, "P") == 0 &&
              element->actual_text != NULL &&
              strcmp(element->actual_text, "Zero") == 0 &&
              (element->flags & QW_PDF_ELEMENT_FLAG_FROM_PARENT_TREE) != 0u &&
              (element->flags & QW_PDF_ELEMENT_FLAG_HAS_ACTUAL_TEXT) != 0u &&
              element->mcid_count == 2u,
          "element E1 P with ActualText");
    mcids = qw_pdf_page_analysis_element_mcids(analysis, 0u, &mcid_count);
    CHECK(mcids != NULL && mcid_count == 2u && mcids[0] == 0u &&
              mcids[1] == 2u,
          "E1 MCIDs [0,2]");
    element = qw_pdf_page_analysis_struct_element(analysis, 1u);
    CHECK(element != NULL && element->ordinal == 2u &&
              element->tag != NULL && strcmp(element->tag, "Span") == 0 &&
              element->actual_text == NULL &&
              (element->flags &
               QW_PDF_ELEMENT_FLAG_HIDDEN_CONTENT) != 0u &&
              (element->flags & QW_PDF_ELEMENT_FLAG_TAGGED_HIDDEN) != 0u &&
              element->mcid_count == 2u,
          "element E2 Span tagged hidden");
    mcids = qw_pdf_page_analysis_element_mcids(analysis, 1u, &mcid_count);
    CHECK(mcids != NULL && mcid_count == 2u && mcids[0] == 1u &&
              mcids[1] == 0u,
          "E2 MCIDs [1,0]");

    mcid = qw_pdf_page_analysis_mcid(analysis, 0u);
    CHECK(mcid != NULL && mcid->mcid == 0u &&
              mcid->content_occurrences == 2u && mcid->cluster_count == 2u &&
              mcid->visible_count == 2u &&
              mcid->struct_element_count == 2u &&
              (mcid->flags & QW_PDF_MCID_FLAG_DUPLICATE_CONTENT) != 0u &&
              (mcid->flags & QW_PDF_MCID_FLAG_DUPLICATE_STRUCT) != 0u &&
              (mcid->flags & QW_PDF_MCID_FLAG_ACTUAL_TEXT) != 0u,
          "MCID 0 duplicate both ways");
    mcid = qw_pdf_page_analysis_mcid(analysis, 1u);
    CHECK(mcid != NULL && mcid->mcid == 1u &&
              mcid->content_occurrences == 1u && mcid->cluster_count == 1u &&
              mcid->hidden_count == 1u && mcid->struct_element == 2u &&
              (mcid->flags & QW_PDF_MCID_FLAG_HIDDEN_CONTENT) != 0u,
          "MCID 1 hidden");
    mcid = qw_pdf_page_analysis_mcid(analysis, 2u);
    CHECK(mcid != NULL && mcid->mcid == 2u &&
              mcid->content_occurrences == 0u &&
              mcid->struct_element == 1u &&
              (mcid->flags & QW_PDF_MCID_FLAG_MISSING_IN_CONTENT) != 0u &&
              (mcid->flags & QW_PDF_MCID_FLAG_PARENT_MISMATCH) != 0u,
          "MCID 2 missing + parent mismatch");

    span = qw_pdf_page_analysis_actual_text(analysis, 0u);
    CHECK(span != NULL && strcmp(span->text, "ZERO") == 0 &&
              span->source_flags ==
                  (QW_PDF_ACTUAL_TEXT_FLAG_MARKED_CONTENT |
                   QW_PDF_ACTUAL_TEXT_FLAG_ASSIGNED) &&
              span->mcid == 0u && span->cluster_count == 1u,
          "marked ActualText ZERO");
    span = qw_pdf_page_analysis_actual_text(analysis, 1u);
    CHECK(span != NULL && strcmp(span->text, "Zero") == 0 &&
              span->source_flags ==
                  (QW_PDF_ACTUAL_TEXT_FLAG_STRUCTURE_ELEMENT |
                   QW_PDF_ACTUAL_TEXT_FLAG_ASSIGNED) &&
              span->struct_element == 1u && span->cluster_count == 1u,
          "structure ActualText Zero applies to second MCID 0 cluster");

    cluster = qw_pdf_page_analysis_cluster(analysis, 0u);
    CHECK(cluster != NULL &&
              cluster->visibility == QW_PDF_ANALYSIS_VISIBILITY_VISIBLE &&
              cluster->actual_text_span == 1u && cluster->mcid == 0u &&
              cluster->struct_element == 1u,
          "first A uses marked ActualText");
    cluster = qw_pdf_page_analysis_cluster(analysis, 1u);
    CHECK(cluster != NULL &&
              cluster->visibility == QW_PDF_ANALYSIS_VISIBILITY_VISIBLE &&
              cluster->actual_text_span == 2u && cluster->mcid == 0u &&
              cluster->struct_element == 1u,
          "second A uses structure ActualText");
    cluster = qw_pdf_page_analysis_cluster(analysis, 2u);
    CHECK(cluster != NULL &&
              cluster->visibility == QW_PDF_ANALYSIS_VISIBILITY_HIDDEN &&
              cluster->mcid == 1u && cluster->struct_element == 2u &&
              (cluster->cluster_flags &
               QW_PDF_CLUSTER_FLAG_TAGGED_HIDDEN) != 0u &&
              cluster->copy_class == QW_PDF_COPY_CLASS_HIDDEN,
          "hidden B under MCID 1 tagged hidden");
    cluster = qw_pdf_page_analysis_cluster(analysis, 3u);
    CHECK(cluster != NULL &&
              cluster->visibility == QW_PDF_ANALYSIS_VISIBILITY_VISIBLE &&
              cluster->mcid == QW_PDF_PAGE_ANALYSIS_NO_MCID &&
              (cluster->cluster_flags &
               QW_PDF_CLUSTER_FLAG_UNTAGGED_CONTENT) != 0u,
          "U is untagged content on a tagged page");

    expect_copy(analysis, QW_PDF_COPY_MASK_VISIBLE, "ZEROZeroU",
                "tagged_conflict visible copy");
    expect_copy(analysis, QW_PDF_COPY_MASK_HIDDEN, "B",
                "tagged_conflict hidden copy");
    expect_copy(analysis, QW_PDF_COPY_MASK_SEARCHABLE, "ZEROZeroU",
                "tagged_conflict searchable");
    expect_copy(analysis, QW_PDF_COPY_MASK_ALL, "ZEROZeroBU",
                "tagged_conflict all copy");
    qw_pdf_page_analysis_destroy(analysis);
    close_doc(doc, arena);
}

/* ----------------------------------------------------------- Form scope --- */

static void test_form_text(void) {
    QwPdfDocument *doc = NULL;
    QwArena *arena = NULL;
    QwPdfPageAnalysis *analysis = NULL;
    QwPdfPageAnalysisInfo info;
    const QwPdfLayoutSnapshot *layout;
    const QwPdfLayoutScope *scope;
    const QwPdfClusterAnalysis *cluster;
    size_t i;

    CHECK(analyze_fixture("t13_form_text.pdf", &doc, &arena, &analysis),
          "form_text analyzes");
    if (analysis == NULL) return;
    CHECK(qw_pdf_page_analysis_info(analysis, &info) == QW_STATUS_OK,
          "form_text info");
    CHECK(info.page_class == QW_PDF_PAGE_CLASS_VISIBLE_TEXT_ONLY &&
              info.cluster_count == 7u && info.visible_cluster_count == 4u &&
              info.hidden_cluster_count == 3u,
          "form_text counts");
    CHECK(has_flag(&info, QW_PDF_PAGE_FLAG_HAS_VISIBLE_TEXT) &&
              has_flag(&info, QW_PDF_PAGE_FLAG_HAS_HIDDEN_TEXT) &&
              !has_flag(&info, QW_PDF_PAGE_FLAG_HAS_REAL_IMAGES) &&
              !has_flag(&info, QW_PDF_PAGE_FLAG_HIDDEN_OCR_LAYER),
          "form_text flags");
    layout = qw_pdf_page_analysis_layout(analysis);
    CHECK(layout != NULL, "form_text layout present");
    scope = layout != NULL ? qw_pdf_layout_scope(layout, 1u) : NULL;
    CHECK(scope != NULL && scope->kind == QW_PDF_LAYOUT_SCOPE_FORM_XOBJECT &&
              scope->depth == 1u,
          "form_text Form scope present");
    for (i = 0u; i < 4u; ++i) {
        cluster = qw_pdf_page_analysis_cluster(analysis, i);
        CHECK(cluster != NULL &&
                  cluster->visibility == QW_PDF_ANALYSIS_VISIBILITY_VISIBLE,
              "form_text visible cluster");
    }
    for (i = 4u; i < 7u; ++i) {
        cluster = qw_pdf_page_analysis_cluster(analysis, i);
        CHECK(cluster != NULL &&
                  cluster->visibility == QW_PDF_ANALYSIS_VISIBILITY_HIDDEN &&
                  (cluster->visibility_reasons &
                   QW_PDF_HIDDEN_REASON_RENDER_MODE) != 0u &&
                  cluster->copy_class == QW_PDF_COPY_CLASS_HIDDEN,
              "form_text hidden cluster matched across the Form scope");
    }
    expect_copy(analysis, QW_PDF_COPY_MASK_VISIBLE, "FORM",
                "form_text visible copy");
    expect_copy(analysis, QW_PDF_COPY_MASK_HIDDEN, "HID",
                "form_text hidden copy");
    expect_copy(analysis, QW_PDF_COPY_MASK_ALL, "FORMHID",
                "form_text all copy");
    qw_pdf_page_analysis_destroy(analysis);
    close_doc(doc, arena);
}

int main(void) {
    test_unknown_unmapped_artifacts();
    test_actualtext_and_structure();
    test_form_text();
    printf("pdf_page_structure_test: %d checks, %d failure(s)\n", g_checks,
           g_failures);
    return g_failures == 0 ? 0 : 1;
}
