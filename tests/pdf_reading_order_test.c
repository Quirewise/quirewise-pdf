/*
 * PDF reading-order tests.
 *
 * Covers untagged multi-column/spanning-figure/vertical/RTL pages, tagged
 * structure order and MCID conflicts, tables, inline/display formulas
 * (unmapped geometry-only vs /ActualText), hyphenation, superscripts and
 * subscripts, headers/footers/footnotes, cross-page continuation, ambiguous
 * gutters, cluster permutation/original order preservation, and the public
 * API contract.
 *
 * Fixtures are the self-made minimal PDFs in tests/fixtures/reading. Manual
 * expectations are kept outside the product tree; this test asserts the
 * public contract and the expected order for each fixture.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/pdf_reading_order.h"
#include "quirewise/pdf/pdf_semantic.h"

#ifndef QW_PDF_READING_FIXTURE_DIR
#define QW_PDF_READING_FIXTURE_DIR "tests/fixtures/reading"
#endif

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
    snprintf(out, capacity, "%s/%s", QW_PDF_READING_FIXTURE_DIR, name);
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

static void expect_copy(const QwPdfReadingOrder *order, unsigned flags,
                        const char *expected, const char *label) {
    const char *text = NULL;
    size_t bytes = 0u;
    CHECK(qw_pdf_reading_order_text(order, flags, &text, &bytes) ==
              QW_STATUS_OK,
          label);
    CHECK(text != NULL && strcmp(text, expected) == 0, label);
    CHECK(bytes == strlen(expected), label);
}

static void expect_copy_same(const QwPdfReadingOrder *order,
                             unsigned flags_a, unsigned flags_b,
                             const char *label) {
    const char *text_a = NULL;
    const char *text_b = NULL;
    size_t bytes_a = 0u;
    size_t bytes_b = 0u;
    int ok = qw_pdf_reading_order_text(order, flags_a, &text_a, &bytes_a) ==
                 QW_STATUS_OK &&
             qw_pdf_reading_order_text(order, flags_b, &text_b, &bytes_b) ==
                 QW_STATUS_OK;
    CHECK(ok, label);
    CHECK(text_a != NULL && text_b != NULL && bytes_a == bytes_b &&
              memcmp(text_a, text_b, bytes_a) == 0,
          label);
}

static int joined_lines_equal(const QwPdfReadingOrder *order,
                              size_t line_first, size_t line_count,
                              const char *text) {
    size_t i;
    size_t used = 0u;
    size_t total = strlen(text);
    if (line_count == 0u) return total == 0u;
    for (i = 0u; i < line_count; ++i) {
        const QwPdfReadingLine *line =
            qw_pdf_reading_order_line(order, line_first + i);
        if (line == NULL) return 0;
        if (i > 0u) {
            if (used >= total || text[used] != '\n') return 0;
            used++;
        }
        if (used + line->text_bytes > total ||
            memcmp(text + used, line->text, line->text_bytes) != 0) {
            return 0;
        }
        used += line->text_bytes;
    }
    return used == total;
}

static const char *kind_name(QwPdfReadingBlockKind kind);

static void expect_blocks(const QwPdfReadingOrder *order,
                          const char *const *kinds,
                          const unsigned *flags,
                          const int *copyable, const unsigned *columns,
                          const unsigned *cluster_first,
                          const unsigned *cluster_count, size_t count,
                          const char *label) {
    size_t i;
    CHECK(qw_pdf_reading_order_block_count(order) == count, label);
    for (i = 0u; i < count; ++i) {
        const QwPdfReadingBlock *block =
            qw_pdf_reading_order_block(order, i);
        CHECK(block != NULL, label);
        if (block == NULL) continue;
        CHECK(strcmp(kind_name(block->kind), kinds[i]) == 0, label);
        CHECK(joined_lines_equal(order, block->line_first, block->line_count,
                                 block->text),
              label);
        CHECK(block->flags == flags[i], label);
        CHECK(block->copyable == copyable[i], label);
        CHECK(block->column == columns[i], label);
        CHECK(block->block_index == i, label);
        CHECK(block->cluster_first == cluster_first[i], label);
        CHECK(block->cluster_count == cluster_count[i], label);
    }
}

static void expect_paragraphs(const QwPdfReadingOrder *order,
                              const char *const *kinds,
                              const unsigned *flags,
                              const unsigned *cluster_first,
                              const unsigned *cluster_count, size_t count,
                              const char *label) {
    size_t i;
    CHECK(qw_pdf_reading_order_paragraph_count(order) == count, label);
    for (i = 0u; i < count; ++i) {
        const QwPdfReadingParagraph *para =
            qw_pdf_reading_order_paragraph(order, i);
        CHECK(para != NULL, label);
        if (para == NULL) continue;
        CHECK(strcmp(kind_name(para->kind), kinds[i]) == 0, label);
        CHECK(joined_lines_equal(order, para->line_first, para->line_count,
                                 para->text),
              label);
        CHECK(para->flags == flags[i], label);
        CHECK(para->paragraph_index == i, label);
        CHECK(para->cluster_first == cluster_first[i], label);
        CHECK(para->cluster_count == cluster_count[i], label);
    }
}

static void expect_lines(const QwPdfReadingOrder *order,
                         const char *const *texts, const unsigned *flags,
                         const unsigned *cluster_first,
                         const unsigned *cluster_count, size_t count,
                         const char *label) {
    size_t i;
    CHECK(qw_pdf_reading_order_line_count(order) == count, label);
    for (i = 0u; i < count; ++i) {
        const QwPdfReadingLine *line = qw_pdf_reading_order_line(order, i);
        CHECK(line != NULL, label);
        if (line == NULL) continue;
        CHECK(strcmp(line->text, texts[i]) == 0, label);
        CHECK(line->flags == flags[i], label);
        CHECK(line->cluster_first == cluster_first[i], label);
        CHECK(line->cluster_count == cluster_count[i], label);
        CHECK(line->line_index == i, label);
    }
}

static void expect_formulas(const QwPdfReadingOrder *order,
                            const unsigned *flags, const int *copyable,
                            const int *lines, const char *const *texts,
                            size_t count, const char *label) {
    size_t i;
    CHECK(qw_pdf_reading_order_formula_span_count(order) == count, label);
    for (i = 0u; i < count; ++i) {
        const QwPdfReadingFormulaSpan *span =
            qw_pdf_reading_order_formula_span(order, i);
        CHECK(span != NULL, label);
        if (span == NULL) continue;
        CHECK(span->flags == flags[i], label);
        CHECK(span->copyable == (uint32_t)copyable[i], label);
        CHECK(span->formula_index == i, label);
        CHECK(strcmp(span->text, texts[i]) == 0, label);
        CHECK((span->line == QW_PDF_READING_ORDER_NO_INDEX) ==
                  (lines[i] < 0),
              label);
        if (lines[i] >= 0) {
            CHECK(span->line == (size_t)lines[i], label);
        }
    }
}

static void expect_cluster_order(const QwPdfReadingOrder *order,
                                 const unsigned *expected, size_t count,
                                 const char *label) {
    size_t i;
    CHECK(qw_pdf_reading_order_cluster_count(order) == count, label);
    for (i = 0u; i < count; ++i) {
        CHECK(qw_pdf_reading_order_cluster(order, i) == expected[i], label);
    }
}

static void expect_line_clusters(const QwPdfReadingOrder *order, size_t line,
                                 const unsigned *expected, size_t count,
                                 const char *label) {
    size_t i;
    const QwPdfReadingLine *record = qw_pdf_reading_order_line(order, line);
    CHECK(record != NULL && record->cluster_count == count, label);
    if (record == NULL) return;
    for (i = 0u; i < count; ++i) {
        CHECK(qw_pdf_reading_order_cluster(order,
                                           record->cluster_first + i) ==
                  expected[i],
              label);
    }
}

static void expect_original_index(const QwPdfReadingOrder *order,
                                  const unsigned *expected, size_t count,
                                  const char *label) {
    size_t i;
    for (i = 0u; i < count; ++i) {
        CHECK(qw_pdf_reading_order_original_index(order, (uint32_t)i) ==
                  expected[i],
              label);
    }
}

static void expect_original_index_identity(const QwPdfReadingOrder *order,
                                           size_t count,
                                           const char *label) {
    size_t i;
    for (i = 0u; i < count; ++i) {
        CHECK(qw_pdf_reading_order_original_index(order, (uint32_t)i) == i,
              label);
    }
}

/*
 * Generic invariants:
 *  - cluster_order and original_index are permutations of 0..n-1;
 *  - every cluster appears in exactly one line and the line ranges tile the
 *    reading-order cluster array in line order;
 *  - clusters inside a line are in ascending K1 logical order (original_index);
 *  - block/paragraph cluster and line ranges are contiguous slices.
 */
static void check_order_invariants(const QwPdfReadingOrder *order,
                                   const char *label) {
    size_t n = qw_pdf_reading_order_cluster_count(order);
    size_t line_count = qw_pdf_reading_order_line_count(order);
    size_t block_count = qw_pdf_reading_order_block_count(order);
    size_t para_count = qw_pdf_reading_order_paragraph_count(order);
    uint32_t *cluster_order = (uint32_t *)calloc(n + 1u, sizeof(uint32_t));
    uint32_t *original = (uint32_t *)calloc(n + 1u, sizeof(uint32_t));
    uint8_t *seen = (uint8_t *)calloc(n + 1u, sizeof(uint8_t));
    size_t index;
    size_t cursor = 0u;
    int ok = cluster_order != NULL && original != NULL && seen != NULL;

    CHECK(ok, label);
    if (!ok) {
        free(cluster_order);
        free(original);
        free(seen);
        return;
    }
    for (index = 0u; index < n; ++index) {
        uint32_t id = qw_pdf_reading_order_cluster(order, index);
        CHECK(id < n && !seen[id], label);
        if (id < n) seen[id] = 1u;
        cluster_order[index] = id;
        original[id] =
            qw_pdf_reading_order_original_index(order, (uint32_t)id);
    }
    for (index = 0u; index < n; ++index) {
        CHECK(seen[index] == 1u, label);
    }
    for (index = 0u; index < n; ++index) seen[index] = 0u;
    for (index = 0u; index < n; ++index) {
        CHECK(original[index] < n && !seen[original[index]], label);
        if (original[index] < n) seen[original[index]] = 1u;
    }
    for (index = 0u; index < n; ++index) {
        CHECK(seen[index] == 1u, label);
    }
    for (index = 0u; index < line_count; ++index) {
        const QwPdfReadingLine *line =
            qw_pdf_reading_order_line(order, index);
        size_t k;
        uint32_t previous = 0u;
        CHECK(line != NULL && line->cluster_first == cursor, label);
        if (line == NULL) break;
        for (k = 0u; k < line->cluster_count; ++k) {
            uint32_t id = cluster_order[line->cluster_first + k];
            CHECK(id < n, label);
            if (k > 0u) {
                CHECK(original[id] > previous, label);
            }
            previous = original[id];
        }
        cursor += line->cluster_count;
    }
    CHECK(cursor == n, label);
    for (index = 0u; index < block_count; ++index) {
        const QwPdfReadingBlock *block =
            qw_pdf_reading_order_block(order, index);
        size_t k;
        size_t total = 0u;
        size_t expect_first = (size_t)-1;
        size_t first_line = (size_t)-1;
        size_t counted_lines = 0u;
        CHECK(block != NULL, label);
        if (block == NULL) break;
        for (k = 0u; k < line_count; ++k) {
            const QwPdfReadingLine *line =
                qw_pdf_reading_order_line(order, k);
            if (line != NULL && line->block == index) {
                if (first_line == (size_t)-1) first_line = k;
                counted_lines++;
            }
        }
        CHECK(block->line_first == first_line, label);
        CHECK(block->line_count == counted_lines, label);
        for (k = 0u; k < block->line_count; ++k) {
            const QwPdfReadingLine *line =
                qw_pdf_reading_order_line(order, block->line_first + k);
            CHECK(line != NULL && line->block == index, label);
            if (line == NULL) break;
            if (expect_first == (size_t)-1) expect_first = line->cluster_first;
            total += line->cluster_count;
        }
        CHECK(block->cluster_first == expect_first, label);
        CHECK(block->cluster_count == total, label);
    }
    for (index = 0u; index < para_count; ++index) {
        const QwPdfReadingParagraph *para =
            qw_pdf_reading_order_paragraph(order, index);
        size_t k;
        size_t total = 0u;
        size_t expect_first = (size_t)-1;
        size_t first_line = (size_t)-1;
        size_t counted_lines = 0u;
        CHECK(para != NULL, label);
        if (para == NULL) break;
        for (k = 0u; k < line_count; ++k) {
            const QwPdfReadingLine *line =
                qw_pdf_reading_order_line(order, k);
            if (line != NULL && line->paragraph == index) {
                if (first_line == (size_t)-1) first_line = k;
                counted_lines++;
                if (expect_first == (size_t)-1) {
                    expect_first = line->cluster_first;
                }
                total += line->cluster_count;
            }
        }
        CHECK(para->line_first == first_line, label);
        CHECK(para->line_count == counted_lines, label);
        CHECK(para->cluster_first == expect_first, label);
        CHECK(para->cluster_count == total, label);
    }
    free(cluster_order);
    free(original);
    free(seen);
}

static const char *kind_name(QwPdfReadingBlockKind kind) {
    switch (kind) {
    case QW_PDF_READING_BLOCK_PARAGRAPH: return "PARAGRAPH";
    case QW_PDF_READING_BLOCK_HEADING: return "HEADING";
    case QW_PDF_READING_BLOCK_TITLE: return "TITLE";
    case QW_PDF_READING_BLOCK_AUTHOR: return "AUTHOR";
    case QW_PDF_READING_BLOCK_ABSTRACT: return "ABSTRACT";
    case QW_PDF_READING_BLOCK_LIST_ITEM: return "LIST_ITEM";
    case QW_PDF_READING_BLOCK_CAPTION: return "CAPTION";
    case QW_PDF_READING_BLOCK_TABLE: return "TABLE";
    case QW_PDF_READING_BLOCK_FORMULA: return "FORMULA";
    case QW_PDF_READING_BLOCK_FOOTNOTE: return "FOOTNOTE";
    case QW_PDF_READING_BLOCK_REFERENCE: return "REFERENCE";
    case QW_PDF_READING_BLOCK_HEADER: return "HEADER";
    case QW_PDF_READING_BLOCK_FOOTER: return "FOOTER";
    case QW_PDF_READING_BLOCK_ARTIFACT: return "ARTIFACT";
    default: return "UNKNOWN";
    }
}

static void test_api_contract(void) {
    QwPdfReadingOrder *order = (QwPdfReadingOrder *)(uintptr_t)1;
    QwError error;
    QwPdfReadingOrderInfo info;
    const char *text = NULL;
    size_t bytes = 1u;

    CHECK(qw_pdf_reading_order_model_version_string() != NULL &&
              strcmp(qw_pdf_reading_order_model_version_string(), "1.0.0") ==
                  0,
          "model version string");
    CHECK(qw_pdf_reading_order_abi_version() == 1u, "abi version");
    CHECK(qw_pdf_reading_order_layout(NULL) == NULL, "layout NULL");
    CHECK(qw_pdf_reading_order_analysis(NULL) == NULL, "analysis NULL");
    CHECK(qw_pdf_reading_order_line(NULL, 0u) == NULL, "line NULL");
    CHECK(qw_pdf_reading_order_block(NULL, 0u) == NULL, "block NULL");
    CHECK(qw_pdf_reading_order_paragraph(NULL, 0u) == NULL, "para NULL");
    CHECK(qw_pdf_reading_order_formula_span(NULL, 0u) == NULL,
          "formula NULL");
    CHECK(qw_pdf_reading_order_cluster_count(NULL) == 0u, "cluster NULL");
    CHECK(qw_pdf_reading_order_original_index(NULL, 0u) ==
              QW_PDF_LAYOUT_NO_INDEX,
          "original_index NULL");
    CHECK(qw_pdf_reading_order_diagnostic_count(NULL) == 0u, "diag NULL");
    CHECK(qw_pdf_reading_order_abi_version() == 1u, "abi version again");
    qw_pdf_reading_order_destroy(NULL);

    qw_error_clear(&error);
    order = (QwPdfReadingOrder *)(uintptr_t)1;
    CHECK(qw_pdf_build_reading_order(NULL, NULL, NULL, 0u, NULL, &order,
                                     &error) ==
              QW_STATUS_ERR_INVALID_ARGUMENT &&
              order == NULL,
          "self-contained entry requires doc/page/arena");
    qw_error_clear(&error);
    CHECK(qw_pdf_reading_order_build(NULL, NULL, 1u << 20, &order, &error) ==
              QW_STATUS_ERR_INVALID_ARGUMENT &&
              order == NULL,
          "unknown build flag rejected");
    qw_error_clear(&error);
    CHECK(qw_pdf_reading_order_build(NULL, NULL, 0u, &order, &error) ==
                  QW_STATUS_OK &&
              order != NULL,
          "empty layout-only order succeeds");
    memset(&info, 0, sizeof(info));
    info.struct_size = sizeof(info);
    CHECK(qw_pdf_reading_order_info(order, &info) == QW_STATUS_OK &&
              info.line_count == 0u && info.block_count == 0u &&
              info.paragraph_count == 0u && info.cluster_count == 0u &&
              info.page_count == 0u && info.abi_version == 1u &&
              info.model_version_major == 1u && info.model_version_minor == 0u,
          "empty order summary");
    CHECK(qw_pdf_reading_order_text(order, 0u, &text, &bytes) ==
                  QW_STATUS_OK &&
              text != NULL && strcmp(text, "") == 0 && bytes == 0u,
          "empty order text");
    qw_error_clear(&error);
    CHECK(qw_pdf_reading_order_text(order, 1u << 20, &text, &bytes) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "unknown text flag rejected");
    qw_pdf_reading_order_destroy(order);
    CHECK(qw_pdf_reading_order_info(NULL, &info) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "info NULL rejected");
    CHECK(qw_pdf_reading_order_info(order, NULL) ==
              QW_STATUS_ERR_INVALID_ARGUMENT,
          "info output required");
}

static void test_layout_only_equivalence(void) {
    char path[1024];
    QwPdfDocument *doc = NULL;
    QwArena *arena = NULL;
    QwPdfSemanticResult *semantic = NULL;
    QwPdfReadingOrder *order = NULL;
    QwError error;
    const char *text = NULL;
    size_t bytes = 0u;
    static const char *const expected =
        "The left column starts the article\n"
        "here. It must be read before the right\n"
        "column even though it was painted\n"
        "later.\n"
        "A second left paragraph follows\n"
        "below the first one.\n"
        "The right column is painted first. It\n"
        "carries the third and fourth paragraphs\n"
        "of the page.\n"
        "The second right paragraph closes\n"
        "the right column.";

    fixture_path(path, sizeof(path), "t14_untagged_wrong_order.pdf");
    CHECK(open_path(path, &doc, &arena), "open layout-only fixture");
    if (doc == NULL) return;
    qw_error_clear(&error);
    CHECK(qw_pdf_extract_semantic(doc, qw_pdf_page(doc, 0u), arena, 0u, NULL,
                                  &semantic, &error) == QW_STATUS_OK &&
              semantic != NULL,
          "extract semantic for layout-only order");
    if (semantic != NULL) {
        const QwPdfLayoutSnapshot *layout = qw_pdf_semantic_layout(semantic);
        qw_error_clear(&error);
        CHECK(qw_pdf_reading_order_build(layout, NULL, 0u, &order, &error) ==
                      QW_STATUS_OK &&
                  order != NULL,
              "layout-only order builds");
        if (order != NULL) {
            QwPdfReadingOrderInfo info;
            memset(&info, 0, sizeof(info));
            info.struct_size = sizeof(info);
            CHECK(qw_pdf_reading_order_info(order, &info) == QW_STATUS_OK,
                  "layout-only info");
            CHECK(qw_pdf_reading_order_layout(order) == layout,
                  "layout-only borrows layout");
            CHECK(qw_pdf_reading_order_analysis(order) == NULL,
                  "layout-only has no analysis");
            CHECK(qw_pdf_reading_order_text(order, 0u, &text, &bytes) ==
                          QW_STATUS_OK &&
                      text != NULL && strcmp(text, expected) == 0 &&
                      bytes == strlen(expected),
                  "layout-only geometry order matches");
            qw_pdf_reading_order_destroy(order);
        }
        qw_pdf_semantic_result_destroy(semantic);
    }
    close_doc(doc, arena);
}

static void test_t14_ambiguous_columns(void) {
    {
        char path[1024];
        QwPdfReadingOrder *order = NULL;
        QwPdfReadingOrderInfo info;
        QwPdfDocument *doc = NULL;
        QwArena *arena = NULL;
        QwError error;
        fixture_path(path, sizeof(path), "t14_ambiguous_columns.pdf");
        CHECK(open_path(path, &doc, &arena), "open t14_ambiguous_columns.pdf");
        qw_error_clear(&error);
        CHECK(doc != NULL && qw_pdf_build_reading_order(doc, qw_pdf_page(doc, 0u), arena, 0u, NULL, &order, &error) == QW_STATUS_OK && order != NULL,
              "build t14_ambiguous_columns.pdf page 0");
        if (order == NULL) { close_doc(doc, arena); return; }
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qw_pdf_reading_order_info(order, &info) == QW_STATUS_OK, "info t14_ambiguous_columns.pdf");
        CHECK(info.page_index == 0u && info.page_count == 1u, "page context t14_ambiguous_columns.pdf");
        CHECK(info.flags == 0x2402u, "page flags t14_ambiguous_columns.pdf p0: 0x2402");
        CHECK(info.order_source == 4u && info.confidence == 2u && info.column_count == 1u, "summary t14_ambiguous_columns.pdf p0");
        CHECK(info.line_count == 9u && info.block_count == 9u && info.paragraph_count == 9u && info.cluster_count == 271u && info.formula_span_count == 0u && info.structure_element_count == 0u, "counts t14_ambiguous_columns.pdf p0");
        static const char *const full = "The right column is painted first in this\nambiguous page.\nA second right line sits below the first right\nline.\nThe left column begins here with\ntwo normal lines.\nA second normal left line sits under\nthe first left line.\nLong left narrow line crosses the central gutter right here";
        static const char *const full_para = "The right column is painted first in this\n\nambiguous page.\n\nA second right line sits below the first right\n\nline.\n\nThe left column begins here with\n\ntwo normal lines.\n\nA second normal left line sits under\n\nthe first left line.\n\nLong left narrow line crosses the central gutter right here";
        expect_copy(order, 0u, full, "copy full t14_ambiguous_columns.pdf p0");
        expect_copy(order, QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, full_para, "copy full_para t14_ambiguous_columns.pdf p0");
        expect_copy_same(order, QW_PDF_READING_ORDER_TEXT_BODY_ONLY, 0u, "copy body==full t14_ambiguous_columns.pdf p0");
        expect_copy_same(order, QW_PDF_READING_ORDER_TEXT_BODY_ONLY | QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, "copy body_para==full_para t14_ambiguous_columns.pdf p0");
        {
            static const char *const kinds[] = {"PARAGRAPH", "PARAGRAPH", "PARAGRAPH", "PARAGRAPH", "PARAGRAPH", "PARAGRAPH", "PARAGRAPH", "PARAGRAPH", "PARAGRAPH"};
            static const unsigned flags[] = {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
            static const int copyable[] = {1, 1, 1, 1, 1, 1, 1, 1, 1};
            static const unsigned columns[] = {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
            static const unsigned cluster_first[] = {0u, 41u, 56u, 102u, 107u, 139u, 156u, 192u, 212u};
            static const unsigned cluster_count[] = {41u, 15u, 46u, 5u, 32u, 17u, 36u, 20u, 59u};
            expect_blocks(order, kinds, flags, copyable, columns, cluster_first, cluster_count, 9u, "blocks t14_ambiguous_columns.pdf p0");
        }
        {
            static const char *const kinds[] = {"PARAGRAPH", "PARAGRAPH", "PARAGRAPH", "PARAGRAPH", "PARAGRAPH", "PARAGRAPH", "PARAGRAPH", "PARAGRAPH", "PARAGRAPH"};
            static const unsigned flags[] = {8u, 8u, 8u, 8u, 8u, 0u, 8u, 0u, 0u};
            static const unsigned cluster_first[] = {0u, 41u, 56u, 102u, 107u, 139u, 156u, 192u, 212u};
            static const unsigned cluster_count[] = {41u, 15u, 46u, 5u, 32u, 17u, 36u, 20u, 59u};
            expect_paragraphs(order, kinds, flags, cluster_first, cluster_count, 9u, "paragraphs t14_ambiguous_columns.pdf p0");
        }
        {
            static const char *const texts[] = {
                "The right column is painted first in this", "ambiguous page.",
                "A second right line sits below the first right", "line.",
                "The left column begins here with", "two normal lines.",
                "A second normal left line sits under", "the first left line.",
                "Long left narrow line crosses the central gutter right here"
            };
            static const unsigned flags[] = {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
            static const unsigned cluster_first[] = {0u, 41u, 56u, 102u, 107u, 139u, 156u, 192u, 212u};
            static const unsigned cluster_count[] = {41u, 15u, 46u, 5u, 32u, 17u, 36u, 20u, 59u};
            expect_lines(order, texts, flags, cluster_first, cluster_count, 9u, "lines t14_ambiguous_columns.pdf p0");
        }
        expect_original_index_identity(order, 271u, "original index identity t14_ambiguous_columns.pdf p0");
        check_order_invariants(order, "invariants t14_ambiguous_columns.pdf p0");
        qw_pdf_reading_order_destroy(order);
        close_doc(doc, arena);
    }
}

static void test_t14_formula_table(void) {
    {
        char path[1024];
        QwPdfReadingOrder *order = NULL;
        QwPdfReadingOrderInfo info;
        QwPdfDocument *doc = NULL;
        QwArena *arena = NULL;
        QwError error;
        fixture_path(path, sizeof(path), "t14_formula_table.pdf");
        CHECK(open_path(path, &doc, &arena), "open t14_formula_table.pdf");
        qw_error_clear(&error);
        CHECK(doc != NULL && qw_pdf_build_reading_order(doc, qw_pdf_page(doc, 0u), arena, 0u, NULL, &order, &error) == QW_STATUS_OK && order != NULL,
              "build t14_formula_table.pdf page 0");
        if (order == NULL) { close_doc(doc, arena); return; }
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qw_pdf_reading_order_info(order, &info) == QW_STATUS_OK, "info t14_formula_table.pdf");
        CHECK(info.page_index == 0u && info.page_count == 1u, "page context t14_formula_table.pdf");
        CHECK(info.flags == 0x4c0u, "page flags t14_formula_table.pdf p0: 0x4c0");
        CHECK(info.order_source == 2u && info.confidence == 3u && info.column_count == 1u, "summary t14_formula_table.pdf p0");
        CHECK(info.line_count == 12u && info.block_count == 7u && info.paragraph_count == 9u && info.cluster_count == 148u && info.formula_span_count == 3u && info.structure_element_count == 0u, "counts t14_formula_table.pdf p0");
        static const char *const full = "3 Formulas and Tables\nThe inline relation  appears in the text.\nE = mc^2\nTable 1: Example values.\nName\nValue\nAlpha\n10\nBeta\n20\nTable 1 lists the values above.";
        static const char *const full_para = "3 Formulas and Tables\n\nThe inline relation  appears in the text.\n\nE = mc^2\n\nTable 1: Example values.\n\nName\nValue\n\nAlpha\n10\n\nBeta\n20\n\nTable 1 lists the values above.";
        expect_copy(order, 0u, full, "copy full t14_formula_table.pdf p0");
        expect_copy(order, QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, full_para, "copy full_para t14_formula_table.pdf p0");
        expect_copy_same(order, QW_PDF_READING_ORDER_TEXT_BODY_ONLY, 0u, "copy body==full t14_formula_table.pdf p0");
        expect_copy_same(order, QW_PDF_READING_ORDER_TEXT_BODY_ONLY | QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, "copy body_para==full_para t14_formula_table.pdf p0");
        {
            static const char *const kinds[] = {"HEADING", "PARAGRAPH", "FORMULA", "FORMULA", "CAPTION", "TABLE", "PARAGRAPH"};
            static const unsigned flags[] = {0u, 0u, 320u, 128u, 0u, 0u, 0u};
            static const int copyable[] = {1, 1, 0, 1, 1, 1, 1};
            static const unsigned columns[] = {0u, 0u, 0u, 0u, 0u, 4294967295u, 0u};
            static const unsigned cluster_first[] = {0u, 21u, 65u, 70u, 71u, 95u, 117u};
            static const unsigned cluster_count[] = {21u, 44u, 5u, 1u, 24u, 22u, 31u};
            expect_blocks(order, kinds, flags, copyable, columns, cluster_first, cluster_count, 7u, "blocks t14_formula_table.pdf p0");
        }
        {
            static const char *const kinds[] = {"HEADING", "PARAGRAPH", "FORMULA", "FORMULA", "CAPTION", "TABLE", "TABLE", "TABLE", "PARAGRAPH"};
            static const unsigned flags[] = {0u, 16u, 0u, 0u, 0u, 0u, 0u, 0u, 16u};
            static const unsigned cluster_first[] = {0u, 21u, 65u, 70u, 71u, 95u, 104u, 111u, 117u};
            static const unsigned cluster_count[] = {21u, 44u, 5u, 1u, 24u, 9u, 7u, 6u, 31u};
            expect_paragraphs(order, kinds, flags, cluster_first, cluster_count, 9u, "paragraphs t14_formula_table.pdf p0");
        }
        {
            static const char *const texts[] = {
                "3 Formulas and Tables", "The inline relation  appears in the text.", "",
                "E = mc^2", "Table 1: Example values.", "Name", "Value", "Alpha", "10", "Beta",
                "20", "Table 1 lists the values above."
            };
            static const unsigned flags[] = {0u, 8u, 16u, 16u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
            static const unsigned cluster_first[] = {0u, 21u, 65u, 70u, 71u, 95u, 99u, 104u, 109u, 111u, 115u, 117u};
            static const unsigned cluster_count[] = {21u, 44u, 5u, 1u, 24u, 4u, 5u, 5u, 2u, 4u, 2u, 31u};
            expect_lines(order, texts, flags, cluster_first, cluster_count, 12u, "lines t14_formula_table.pdf p0");
        }
        {
            static const unsigned flags[] = {21u, 22u, 10u};
            static const int copyable[] = {0, 0, 1};
            static const int lines[] = {1, -1, -1};
            static const char *const texts[] = {"", "", "E = mc^2"};
            expect_formulas(order, flags, copyable, lines, texts, 3u, "formulas t14_formula_table.pdf p0");
        }
        expect_cluster_order(order, (const unsigned[]){0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u, 16u, 17u, 18u, 19u, 20u, 21u, 22u, 23u, 24u, 25u, 26u, 27u, 28u, 29u, 30u, 31u, 32u, 33u, 34u, 35u, 36u, 37u, 38u, 39u, 40u, 41u, 42u, 43u, 44u, 45u, 46u, 47u, 48u, 49u, 50u, 51u, 52u, 53u, 54u, 55u, 56u, 57u, 58u, 59u, 60u, 61u, 62u, 63u, 64u, 65u, 66u, 67u, 68u, 69u, 70u, 71u, 72u, 73u, 74u, 75u, 76u, 77u, 78u, 79u, 80u, 81u, 82u, 83u, 84u, 85u, 86u, 87u, 88u, 89u, 90u, 91u, 92u, 93u, 94u, 95u, 96u, 97u, 98u, 99u, 100u, 101u, 102u, 103u, 104u, 105u, 106u, 107u, 108u, 109u, 110u, 111u, 112u, 113u, 114u, 115u, 116u, 117u, 118u, 119u, 120u, 121u, 122u, 123u, 124u, 125u, 126u, 127u, 128u, 129u, 130u, 131u, 132u, 133u, 134u, 135u, 136u, 137u, 138u, 139u, 140u, 141u, 142u, 143u, 144u, 145u, 146u, 147u}, 148u, "cluster order t14_formula_table.pdf p0");
        expect_line_clusters(order, 0u, (const unsigned[]){0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u, 16u, 17u, 18u, 19u, 20u}, 21u, "line 0 clusters t14_formula_table.pdf p0");
        expect_line_clusters(order, 1u, (const unsigned[]){21u, 22u, 23u, 24u, 25u, 26u, 27u, 28u, 29u, 30u, 31u, 32u, 33u, 34u, 35u, 36u, 37u, 38u, 39u, 40u, 41u, 42u, 43u, 44u, 45u, 46u, 47u, 48u, 49u, 50u, 51u, 52u, 53u, 54u, 55u, 56u, 57u, 58u, 59u, 60u, 61u, 62u, 63u, 64u}, 44u, "line 1 clusters t14_formula_table.pdf p0");
        expect_line_clusters(order, 2u, (const unsigned[]){65u, 66u, 67u, 68u, 69u}, 5u, "line 2 clusters t14_formula_table.pdf p0");
        expect_line_clusters(order, 3u, (const unsigned[]){70u}, 1u, "line 3 clusters t14_formula_table.pdf p0");
        expect_line_clusters(order, 4u, (const unsigned[]){71u, 72u, 73u, 74u, 75u, 76u, 77u, 78u, 79u, 80u, 81u, 82u, 83u, 84u, 85u, 86u, 87u, 88u, 89u, 90u, 91u, 92u, 93u, 94u}, 24u, "line 4 clusters t14_formula_table.pdf p0");
        expect_line_clusters(order, 5u, (const unsigned[]){95u, 96u, 97u, 98u}, 4u, "line 5 clusters t14_formula_table.pdf p0");
        expect_line_clusters(order, 6u, (const unsigned[]){99u, 100u, 101u, 102u, 103u}, 5u, "line 6 clusters t14_formula_table.pdf p0");
        expect_line_clusters(order, 7u, (const unsigned[]){104u, 105u, 106u, 107u, 108u}, 5u, "line 7 clusters t14_formula_table.pdf p0");
        expect_line_clusters(order, 8u, (const unsigned[]){109u, 110u}, 2u, "line 8 clusters t14_formula_table.pdf p0");
        expect_line_clusters(order, 9u, (const unsigned[]){111u, 112u, 113u, 114u}, 4u, "line 9 clusters t14_formula_table.pdf p0");
        expect_line_clusters(order, 10u, (const unsigned[]){115u, 116u}, 2u, "line 10 clusters t14_formula_table.pdf p0");
        expect_line_clusters(order, 11u, (const unsigned[]){117u, 118u, 119u, 120u, 121u, 122u, 123u, 124u, 125u, 126u, 127u, 128u, 129u, 130u, 131u, 132u, 133u, 134u, 135u, 136u, 137u, 138u, 139u, 140u, 141u, 142u, 143u, 144u, 145u, 146u, 147u}, 31u, "line 11 clusters t14_formula_table.pdf p0");
        expect_original_index_identity(order, 148u, "original index identity t14_formula_table.pdf p0");
        check_order_invariants(order, "invariants t14_formula_table.pdf p0");
        qw_pdf_reading_order_destroy(order);
        close_doc(doc, arena);
    }
}

static void test_t14_multipage(void) {
    {
        char path[1024];
        QwPdfReadingOrder *order = NULL;
        QwPdfReadingOrderInfo info;
        QwPdfDocument *doc = NULL;
        QwArena *arena = NULL;
        QwError error;
        fixture_path(path, sizeof(path), "t14_multipage.pdf");
        CHECK(open_path(path, &doc, &arena), "open t14_multipage.pdf");
        qw_error_clear(&error);
        CHECK(doc != NULL && qw_pdf_build_reading_order(doc, qw_pdf_page(doc, 0u), arena, 0u, NULL, &order, &error) == QW_STATUS_OK && order != NULL,
              "build t14_multipage.pdf page 0");
        if (order == NULL) { close_doc(doc, arena); return; }
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qw_pdf_reading_order_info(order, &info) == QW_STATUS_OK, "info t14_multipage.pdf");
        CHECK(info.page_index == 0u && info.page_count == 2u, "page context t14_multipage.pdf");
        CHECK(info.flags == 0x20400u, "page flags t14_multipage.pdf p0: 0x20400");
        CHECK(info.order_source == 2u && info.confidence == 3u && info.column_count == 1u, "summary t14_multipage.pdf p0");
        CHECK(info.line_count == 4u && info.block_count == 3u && info.paragraph_count == 3u && info.cluster_count == 139u && info.formula_span_count == 0u && info.structure_element_count == 0u, "counts t14_multipage.pdf p0");
        static const char *const full = "1 Introduction\nCross-page paragraphs are common in papers.\nThis paragraph starts on the first page and contin-\nues onto the next page where it";
        static const char *const full_para = "1 Introduction\n\nCross-page paragraphs are common in papers.\n\nThis paragraph starts on the first page and contin-\nues onto the next page where it";
        expect_copy(order, 0u, full, "copy full t14_multipage.pdf p0");
        expect_copy(order, QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, full_para, "copy full_para t14_multipage.pdf p0");
        expect_copy_same(order, QW_PDF_READING_ORDER_TEXT_BODY_ONLY, 0u, "copy body==full t14_multipage.pdf p0");
        expect_copy_same(order, QW_PDF_READING_ORDER_TEXT_BODY_ONLY | QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, "copy body_para==full_para t14_multipage.pdf p0");
        {
            static const char *const kinds[] = {"HEADING", "PARAGRAPH", "PARAGRAPH"};
            static const unsigned flags[] = {0u, 0u, 1024u};
            static const int copyable[] = {1, 1, 1};
            static const unsigned columns[] = {0u, 0u, 0u};
            static const unsigned cluster_first[] = {0u, 14u, 57u};
            static const unsigned cluster_count[] = {14u, 43u, 82u};
            expect_blocks(order, kinds, flags, copyable, columns, cluster_first, cluster_count, 3u, "blocks t14_multipage.pdf p0");
        }
        {
            static const char *const kinds[] = {"HEADING", "PARAGRAPH", "PARAGRAPH"};
            static const unsigned flags[] = {0u, 16u, 30u};
            static const unsigned cluster_first[] = {0u, 14u, 57u};
            static const unsigned cluster_count[] = {14u, 43u, 82u};
            expect_paragraphs(order, kinds, flags, cluster_first, cluster_count, 3u, "paragraphs t14_multipage.pdf p0");
        }
        {
            static const char *const texts[] = {
                "1 Introduction", "Cross-page paragraphs are common in papers.",
                "This paragraph starts on the first page and contin-",
                "ues onto the next page where it"
            };
            static const unsigned flags[] = {0u, 0u, 64u, 0u};
            static const unsigned cluster_first[] = {0u, 14u, 57u, 108u};
            static const unsigned cluster_count[] = {14u, 43u, 51u, 31u};
            expect_lines(order, texts, flags, cluster_first, cluster_count, 4u, "lines t14_multipage.pdf p0");
        }
        expect_cluster_order(order, (const unsigned[]){0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u, 16u, 17u, 18u, 19u, 20u, 21u, 22u, 23u, 24u, 25u, 26u, 27u, 28u, 29u, 30u, 31u, 32u, 33u, 34u, 35u, 36u, 37u, 38u, 39u, 40u, 41u, 42u, 43u, 44u, 45u, 46u, 47u, 48u, 49u, 50u, 51u, 52u, 53u, 54u, 55u, 56u, 57u, 58u, 59u, 60u, 61u, 62u, 63u, 64u, 65u, 66u, 67u, 68u, 69u, 70u, 71u, 72u, 73u, 74u, 75u, 76u, 77u, 78u, 79u, 80u, 81u, 82u, 83u, 84u, 85u, 86u, 87u, 88u, 89u, 90u, 91u, 92u, 93u, 94u, 95u, 96u, 97u, 98u, 99u, 100u, 101u, 102u, 103u, 104u, 105u, 106u, 107u, 108u, 109u, 110u, 111u, 112u, 113u, 114u, 115u, 116u, 117u, 118u, 119u, 120u, 121u, 122u, 123u, 124u, 125u, 126u, 127u, 128u, 129u, 130u, 131u, 132u, 133u, 134u, 135u, 136u, 137u, 138u}, 139u, "cluster order t14_multipage.pdf p0");
        expect_line_clusters(order, 0u, (const unsigned[]){0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u}, 14u, "line 0 clusters t14_multipage.pdf p0");
        expect_line_clusters(order, 1u, (const unsigned[]){14u, 15u, 16u, 17u, 18u, 19u, 20u, 21u, 22u, 23u, 24u, 25u, 26u, 27u, 28u, 29u, 30u, 31u, 32u, 33u, 34u, 35u, 36u, 37u, 38u, 39u, 40u, 41u, 42u, 43u, 44u, 45u, 46u, 47u, 48u, 49u, 50u, 51u, 52u, 53u, 54u, 55u, 56u}, 43u, "line 1 clusters t14_multipage.pdf p0");
        expect_line_clusters(order, 2u, (const unsigned[]){57u, 58u, 59u, 60u, 61u, 62u, 63u, 64u, 65u, 66u, 67u, 68u, 69u, 70u, 71u, 72u, 73u, 74u, 75u, 76u, 77u, 78u, 79u, 80u, 81u, 82u, 83u, 84u, 85u, 86u, 87u, 88u, 89u, 90u, 91u, 92u, 93u, 94u, 95u, 96u, 97u, 98u, 99u, 100u, 101u, 102u, 103u, 104u, 105u, 106u, 107u}, 51u, "line 2 clusters t14_multipage.pdf p0");
        expect_line_clusters(order, 3u, (const unsigned[]){108u, 109u, 110u, 111u, 112u, 113u, 114u, 115u, 116u, 117u, 118u, 119u, 120u, 121u, 122u, 123u, 124u, 125u, 126u, 127u, 128u, 129u, 130u, 131u, 132u, 133u, 134u, 135u, 136u, 137u, 138u}, 31u, "line 3 clusters t14_multipage.pdf p0");
        expect_original_index_identity(order, 139u, "original index identity t14_multipage.pdf p0");
        check_order_invariants(order, "invariants t14_multipage.pdf p0");
        qw_pdf_reading_order_destroy(order);
        close_doc(doc, arena);
    }
    {
        char path[1024];
        QwPdfReadingOrder *order = NULL;
        QwPdfReadingOrderInfo info;
        QwPdfDocument *doc = NULL;
        QwArena *arena = NULL;
        QwError error;
        fixture_path(path, sizeof(path), "t14_multipage.pdf");
        CHECK(open_path(path, &doc, &arena), "open t14_multipage.pdf");
        qw_error_clear(&error);
        CHECK(doc != NULL && qw_pdf_build_reading_order(doc, qw_pdf_page(doc, 1u), arena, 0u, NULL, &order, &error) == QW_STATUS_OK && order != NULL,
              "build t14_multipage.pdf page 1");
        if (order == NULL) { close_doc(doc, arena); return; }
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qw_pdf_reading_order_info(order, &info) == QW_STATUS_OK, "info t14_multipage.pdf");
        CHECK(info.page_index == 1u && info.page_count == 2u, "page context t14_multipage.pdf");
        CHECK(info.flags == 0x20400u, "page flags t14_multipage.pdf p1: 0x20400");
        CHECK(info.order_source == 2u && info.confidence == 3u && info.column_count == 1u, "summary t14_multipage.pdf p1");
        CHECK(info.line_count == 2u && info.block_count == 2u && info.paragraph_count == 2u && info.cluster_count == 75u && info.formula_span_count == 0u && info.structure_element_count == 0u, "counts t14_multipage.pdf p1");
        static const char *const full = "finishes on the second page.\nAnother paragraph follows with a normal ending.";
        static const char *const full_para = "finishes on the second page.\n\nAnother paragraph follows with a normal ending.";
        expect_copy(order, 0u, full, "copy full t14_multipage.pdf p1");
        expect_copy(order, QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, full_para, "copy full_para t14_multipage.pdf p1");
        expect_copy_same(order, QW_PDF_READING_ORDER_TEXT_BODY_ONLY, 0u, "copy body==full t14_multipage.pdf p1");
        expect_copy_same(order, QW_PDF_READING_ORDER_TEXT_BODY_ONLY | QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, "copy body_para==full_para t14_multipage.pdf p1");
        {
            static const char *const kinds[] = {"PARAGRAPH", "PARAGRAPH"};
            static const unsigned flags[] = {512u, 0u};
            static const int copyable[] = {1, 1};
            static const unsigned columns[] = {0u, 0u};
            static const unsigned cluster_first[] = {0u, 28u};
            static const unsigned cluster_count[] = {28u, 47u};
            expect_blocks(order, kinds, flags, copyable, columns, cluster_first, cluster_count, 2u, "blocks t14_multipage.pdf p1");
        }
        {
            static const char *const kinds[] = {"PARAGRAPH", "PARAGRAPH"};
            static const unsigned flags[] = {1u, 16u};
            static const unsigned cluster_first[] = {0u, 28u};
            static const unsigned cluster_count[] = {28u, 47u};
            expect_paragraphs(order, kinds, flags, cluster_first, cluster_count, 2u, "paragraphs t14_multipage.pdf p1");
        }
        {
            static const char *const texts[] = {
                "finishes on the second page.",
                "Another paragraph follows with a normal ending."
            };
            static const unsigned flags[] = {0u, 0u};
            static const unsigned cluster_first[] = {0u, 28u};
            static const unsigned cluster_count[] = {28u, 47u};
            expect_lines(order, texts, flags, cluster_first, cluster_count, 2u, "lines t14_multipage.pdf p1");
        }
        expect_cluster_order(order, (const unsigned[]){0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u, 16u, 17u, 18u, 19u, 20u, 21u, 22u, 23u, 24u, 25u, 26u, 27u, 28u, 29u, 30u, 31u, 32u, 33u, 34u, 35u, 36u, 37u, 38u, 39u, 40u, 41u, 42u, 43u, 44u, 45u, 46u, 47u, 48u, 49u, 50u, 51u, 52u, 53u, 54u, 55u, 56u, 57u, 58u, 59u, 60u, 61u, 62u, 63u, 64u, 65u, 66u, 67u, 68u, 69u, 70u, 71u, 72u, 73u, 74u}, 75u, "cluster order t14_multipage.pdf p1");
        expect_line_clusters(order, 0u, (const unsigned[]){0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u, 16u, 17u, 18u, 19u, 20u, 21u, 22u, 23u, 24u, 25u, 26u, 27u}, 28u, "line 0 clusters t14_multipage.pdf p1");
        expect_line_clusters(order, 1u, (const unsigned[]){28u, 29u, 30u, 31u, 32u, 33u, 34u, 35u, 36u, 37u, 38u, 39u, 40u, 41u, 42u, 43u, 44u, 45u, 46u, 47u, 48u, 49u, 50u, 51u, 52u, 53u, 54u, 55u, 56u, 57u, 58u, 59u, 60u, 61u, 62u, 63u, 64u, 65u, 66u, 67u, 68u, 69u, 70u, 71u, 72u, 73u, 74u}, 47u, "line 1 clusters t14_multipage.pdf p1");
        expect_original_index_identity(order, 75u, "original index identity t14_multipage.pdf p1");
        check_order_invariants(order, "invariants t14_multipage.pdf p1");
        qw_pdf_reading_order_destroy(order);
        close_doc(doc, arena);
    }
}

static void test_t14_rtl_mixed(void) {
    {
        char path[1024];
        QwPdfReadingOrder *order = NULL;
        QwPdfReadingOrderInfo info;
        QwPdfDocument *doc = NULL;
        QwArena *arena = NULL;
        QwError error;
        fixture_path(path, sizeof(path), "t14_rtl_mixed.pdf");
        CHECK(open_path(path, &doc, &arena), "open t14_rtl_mixed.pdf");
        qw_error_clear(&error);
        CHECK(doc != NULL && qw_pdf_build_reading_order(doc, qw_pdf_page(doc, 0u), arena, 0u, NULL, &order, &error) == QW_STATUS_OK && order != NULL,
              "build t14_rtl_mixed.pdf page 0");
        if (order == NULL) { close_doc(doc, arena); return; }
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qw_pdf_reading_order_info(order, &info) == QW_STATUS_OK, "info t14_rtl_mixed.pdf");
        CHECK(info.page_index == 0u && info.page_count == 1u, "page context t14_rtl_mixed.pdf");
        CHECK(info.flags == 0xc400u, "page flags t14_rtl_mixed.pdf p0: 0xc400");
        CHECK(info.order_source == 2u && info.confidence == 3u && info.column_count == 1u, "summary t14_rtl_mixed.pdf p0");
        CHECK(info.line_count == 4u && info.block_count == 4u && info.paragraph_count == 4u && info.cluster_count == 41u && info.formula_span_count == 0u && info.structure_element_count == 0u, "counts t14_rtl_mixed.pdf p0");
        static const char *const full = "Mixed Direction Text\nabc שלום\nשלום 123\nسَلام ب";
        static const char *const full_para = "Mixed Direction Text\n\nabc שלום\n\nשלום 123\n\nسَلام ب";
        expect_copy(order, 0u, full, "copy full t14_rtl_mixed.pdf p0");
        expect_copy(order, QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, full_para, "copy full_para t14_rtl_mixed.pdf p0");
        expect_copy_same(order, QW_PDF_READING_ORDER_TEXT_BODY_ONLY, 0u, "copy body==full t14_rtl_mixed.pdf p0");
        expect_copy_same(order, QW_PDF_READING_ORDER_TEXT_BODY_ONLY | QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, "copy body_para==full_para t14_rtl_mixed.pdf p0");
        {
            static const char *const kinds[] = {"HEADING", "PARAGRAPH", "PARAGRAPH", "PARAGRAPH"};
            static const unsigned flags[] = {0u, 0u, 0u, 0u};
            static const int copyable[] = {1, 1, 1, 1};
            static const unsigned columns[] = {0u, 0u, 0u, 0u};
            static const unsigned cluster_first[] = {0u, 20u, 28u, 36u};
            static const unsigned cluster_count[] = {20u, 8u, 8u, 5u};
            expect_blocks(order, kinds, flags, copyable, columns, cluster_first, cluster_count, 4u, "blocks t14_rtl_mixed.pdf p0");
        }
        {
            static const char *const kinds[] = {"HEADING", "PARAGRAPH", "PARAGRAPH", "PARAGRAPH"};
            static const unsigned flags[] = {0u, 16u, 0u, 16u};
            static const unsigned cluster_first[] = {0u, 20u, 28u, 36u};
            static const unsigned cluster_count[] = {20u, 8u, 8u, 5u};
            expect_paragraphs(order, kinds, flags, cluster_first, cluster_count, 4u, "paragraphs t14_rtl_mixed.pdf p0");
        }
        {
            static const char *const texts[] = {
                "Mixed Direction Text", "abc שלום", "שלום 123", "سَلام ب"
            };
            static const unsigned flags[] = {0u, 257u, 257u, 1u};
            static const unsigned cluster_first[] = {0u, 20u, 28u, 36u};
            static const unsigned cluster_count[] = {20u, 8u, 8u, 5u};
            expect_lines(order, texts, flags, cluster_first, cluster_count, 4u, "lines t14_rtl_mixed.pdf p0");
        }
        expect_cluster_order(order, (const unsigned[]){21u, 22u, 23u, 24u, 25u, 26u, 27u, 28u, 29u, 30u, 31u, 32u, 33u, 34u, 35u, 36u, 37u, 38u, 39u, 40u, 13u, 14u, 15u, 16u, 20u, 19u, 18u, 17u, 12u, 11u, 10u, 9u, 8u, 5u, 6u, 7u, 4u, 3u, 2u, 1u, 0u}, 41u, "cluster order t14_rtl_mixed.pdf p0");
        expect_line_clusters(order, 0u, (const unsigned[]){21u, 22u, 23u, 24u, 25u, 26u, 27u, 28u, 29u, 30u, 31u, 32u, 33u, 34u, 35u, 36u, 37u, 38u, 39u, 40u}, 20u, "line 0 clusters t14_rtl_mixed.pdf p0");
        expect_line_clusters(order, 1u, (const unsigned[]){13u, 14u, 15u, 16u, 20u, 19u, 18u, 17u}, 8u, "line 1 clusters t14_rtl_mixed.pdf p0");
        expect_line_clusters(order, 2u, (const unsigned[]){12u, 11u, 10u, 9u, 8u, 5u, 6u, 7u}, 8u, "line 2 clusters t14_rtl_mixed.pdf p0");
        expect_line_clusters(order, 3u, (const unsigned[]){4u, 3u, 2u, 1u, 0u}, 5u, "line 3 clusters t14_rtl_mixed.pdf p0");
        expect_original_index(order, (const unsigned[]){4u, 3u, 2u, 1u, 0u, 10u, 11u, 12u, 9u, 8u, 7u, 6u, 5u, 13u, 14u, 15u, 16u, 20u, 19u, 18u, 17u, 21u, 22u, 23u, 24u, 25u, 26u, 27u, 28u, 29u, 30u, 31u, 32u, 33u, 34u, 35u, 36u, 37u, 38u, 39u, 40u}, 41u, "original index t14_rtl_mixed.pdf p0");
        check_order_invariants(order, "invariants t14_rtl_mixed.pdf p0");
        qw_pdf_reading_order_destroy(order);
        close_doc(doc, arena);
    }
}

static void test_t14_single_column(void) {
    {
        char path[1024];
        QwPdfReadingOrder *order = NULL;
        QwPdfReadingOrderInfo info;
        QwPdfDocument *doc = NULL;
        QwArena *arena = NULL;
        QwError error;
        fixture_path(path, sizeof(path), "t14_single_column.pdf");
        CHECK(open_path(path, &doc, &arena), "open t14_single_column.pdf");
        qw_error_clear(&error);
        CHECK(doc != NULL && qw_pdf_build_reading_order(doc, qw_pdf_page(doc, 0u), arena, 0u, NULL, &order, &error) == QW_STATUS_OK && order != NULL,
              "build t14_single_column.pdf page 0");
        if (order == NULL) { close_doc(doc, arena); return; }
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qw_pdf_reading_order_info(order, &info) == QW_STATUS_OK, "info t14_single_column.pdf");
        CHECK(info.page_index == 0u && info.page_count == 1u, "page context t14_single_column.pdf");
        CHECK(info.flags == 0x438u, "page flags t14_single_column.pdf p0: 0x438");
        CHECK(info.order_source == 2u && info.confidence == 3u && info.column_count == 1u, "summary t14_single_column.pdf p0");
        CHECK(info.line_count == 21u && info.block_count == 16u && info.paragraph_count == 16u && info.cluster_count == 920u && info.formula_span_count == 0u && info.structure_element_count == 0u, "counts t14_single_column.pdf p0");
        static const char *const full = "Journal of Reading Order 12\nReading Order in Academic Papers\nAda Lovelace and Alan Turing\nAbstract\nWe study reading order for multi-column documents and the way producers paint\ncontent. Our method preserves geometry, content order and uncertainty for tagged and\nuntagged pages, and it never invents text for a formula.\n1 Introduction\nReading order determines how a reader traverses a page. It is not the same as the\ncontent stream order, which is only the order in which a producer painted the marks on the\npage, and a paper may need a different order for its columns and footnotes.\nWhen a formula has no reliable text mapping at all we must never ever fabri-\ncate LaTeX from glyph shapes; we keep the geometry intact.\nThe relation x2 + yi = 0 shows scripts.\n2 Notes\n• First note about reading order.\n• Second note about spans and gaps.\nReferences\n[1] A. Author. Reading Order. 2020.\n1 This footnote explains the ordering rules.\nPage 1 of 1";
        static const char *const full_para = "Journal of Reading Order 12\n\nReading Order in Academic Papers\n\nAda Lovelace and Alan Turing\n\nAbstract\n\nWe study reading order for multi-column documents and the way producers paint\ncontent. Our method preserves geometry, content order and uncertainty for tagged and\nuntagged pages, and it never invents text for a formula.\n\n1 Introduction\n\nReading order determines how a reader traverses a page. It is not the same as the\ncontent stream order, which is only the order in which a producer painted the marks on the\npage, and a paper may need a different order for its columns and footnotes.\n\nWhen a formula has no reliable text mapping at all we must never ever fabri-\ncate LaTeX from glyph shapes; we keep the geometry intact.\n\nThe relation x2 + yi = 0 shows scripts.\n\n2 Notes\n\n• First note about reading order.\n\n• Second note about spans and gaps.\n\nReferences\n\n[1] A. Author. Reading Order. 2020.\n\n1 This footnote explains the ordering rules.\n\nPage 1 of 1";
        expect_copy(order, 0u, full, "copy full t14_single_column.pdf p0");
        expect_copy(order, QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, full_para, "copy full_para t14_single_column.pdf p0");
        expect_copy(order, QW_PDF_READING_ORDER_TEXT_BODY_ONLY, "Reading Order in Academic Papers\nAda Lovelace and Alan Turing\nAbstract\nWe study reading order for multi-column documents and the way producers paint\ncontent. Our method preserves geometry, content order and uncertainty for tagged and\nuntagged pages, and it never invents text for a formula.\n1 Introduction\nReading order determines how a reader traverses a page. It is not the same as the\ncontent stream order, which is only the order in which a producer painted the marks on the\npage, and a paper may need a different order for its columns and footnotes.\nWhen a formula has no reliable text mapping at all we must never ever fabri-\ncate LaTeX from glyph shapes; we keep the geometry intact.\nThe relation x2 + yi = 0 shows scripts.\n2 Notes\n• First note about reading order.\n• Second note about spans and gaps.\nReferences\n[1] A. Author. Reading Order. 2020.\n1 This footnote explains the ordering rules.", "copy body t14_single_column.pdf p0");
        expect_copy(order, QW_PDF_READING_ORDER_TEXT_BODY_ONLY | QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, "Reading Order in Academic Papers\n\nAda Lovelace and Alan Turing\n\nAbstract\n\nWe study reading order for multi-column documents and the way producers paint\ncontent. Our method preserves geometry, content order and uncertainty for tagged and\nuntagged pages, and it never invents text for a formula.\n\n1 Introduction\n\nReading order determines how a reader traverses a page. It is not the same as the\ncontent stream order, which is only the order in which a producer painted the marks on the\npage, and a paper may need a different order for its columns and footnotes.\n\nWhen a formula has no reliable text mapping at all we must never ever fabri-\ncate LaTeX from glyph shapes; we keep the geometry intact.\n\nThe relation x2 + yi = 0 shows scripts.\n\n2 Notes\n\n• First note about reading order.\n\n• Second note about spans and gaps.\n\nReferences\n\n[1] A. Author. Reading Order. 2020.\n\n1 This footnote explains the ordering rules.", "copy body_para t14_single_column.pdf p0");
        {
            static const char *const kinds[] = {"HEADER", "TITLE", "AUTHOR", "HEADING", "ABSTRACT", "HEADING", "PARAGRAPH", "PARAGRAPH", "PARAGRAPH", "HEADING", "LIST_ITEM", "LIST_ITEM", "HEADING", "REFERENCE", "FOOTNOTE", "FOOTER"};
            static const unsigned flags[] = {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
            static const int copyable[] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
            static const unsigned columns[] = {4294967295u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 4294967295u, 4294967295u};
            static const unsigned cluster_first[] = {0u, 27u, 59u, 87u, 95u, 312u, 326u, 572u, 706u, 745u, 752u, 785u, 820u, 830u, 865u, 909u};
            static const unsigned cluster_count[] = {27u, 32u, 28u, 8u, 217u, 14u, 246u, 134u, 39u, 7u, 33u, 35u, 10u, 35u, 44u, 11u};
            expect_blocks(order, kinds, flags, copyable, columns, cluster_first, cluster_count, 16u, "blocks t14_single_column.pdf p0");
        }
        {
            static const char *const kinds[] = {"HEADER", "TITLE", "AUTHOR", "HEADING", "ABSTRACT", "HEADING", "PARAGRAPH", "PARAGRAPH", "PARAGRAPH", "HEADING", "LIST_ITEM", "LIST_ITEM", "HEADING", "REFERENCE", "FOOTNOTE", "FOOTER"};
            static const unsigned flags[] = {0u, 0u, 0u, 0u, 8u, 0u, 8u, 12u, 8u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
            static const unsigned cluster_first[] = {0u, 27u, 59u, 87u, 95u, 312u, 326u, 572u, 706u, 745u, 752u, 785u, 820u, 830u, 865u, 909u};
            static const unsigned cluster_count[] = {27u, 32u, 28u, 8u, 217u, 14u, 246u, 134u, 39u, 7u, 33u, 35u, 10u, 35u, 44u, 11u};
            expect_paragraphs(order, kinds, flags, cluster_first, cluster_count, 16u, "paragraphs t14_single_column.pdf p0");
        }
        {
            static const char *const texts[] = {
                "Journal of Reading Order 12", "Reading Order in Academic Papers",
                "Ada Lovelace and Alan Turing", "Abstract",
                "We study reading order for multi-column documents and the way producers paint",
                "content. Our method preserves geometry, content order and uncertainty for tagged and",
                "untagged pages, and it never invents text for a formula.", "1 Introduction",
                "Reading order determines how a reader traverses a page. It is not the same as the",
                "content stream order, which is only the order in which a producer painted the marks on the",
                "page, and a paper may need a different order for its columns and footnotes.",
                "When a formula has no reliable text mapping at all we must never ever fabri-",
                "cate LaTeX from glyph shapes; we keep the geometry intact.",
                "The relation x2 + yi = 0 shows scripts.", "2 Notes",
                "• First note about reading order.", "• Second note about spans and gaps.",
                "References", "[1] A. Author. Reading Order. 2020.",
                "1 This footnote explains the ordering rules.", "Page 1 of 1"
            };
            static const unsigned flags[] = {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 64u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
            static const unsigned cluster_first[] = {0u, 27u, 59u, 87u, 95u, 172u, 256u, 312u, 326u, 407u, 497u, 572u, 648u, 706u, 745u, 752u, 785u, 820u, 830u, 865u, 909u};
            static const unsigned cluster_count[] = {27u, 32u, 28u, 8u, 77u, 84u, 56u, 14u, 81u, 90u, 75u, 76u, 58u, 39u, 7u, 33u, 35u, 10u, 35u, 44u, 11u};
            expect_lines(order, texts, flags, cluster_first, cluster_count, 21u, "lines t14_single_column.pdf p0");
        }
        expect_original_index_identity(order, 920u, "original index identity t14_single_column.pdf p0");
        check_order_invariants(order, "invariants t14_single_column.pdf p0");
        qw_pdf_reading_order_destroy(order);
        close_doc(doc, arena);
    }
}

static void test_t14_spanning_figure(void) {
    {
        char path[1024];
        QwPdfReadingOrder *order = NULL;
        QwPdfReadingOrderInfo info;
        QwPdfDocument *doc = NULL;
        QwArena *arena = NULL;
        QwError error;
        fixture_path(path, sizeof(path), "t14_spanning_figure.pdf");
        CHECK(open_path(path, &doc, &arena), "open t14_spanning_figure.pdf");
        qw_error_clear(&error);
        CHECK(doc != NULL && qw_pdf_build_reading_order(doc, qw_pdf_page(doc, 0u), arena, 0u, NULL, &order, &error) == QW_STATUS_OK && order != NULL,
              "build t14_spanning_figure.pdf page 0");
        if (order == NULL) { close_doc(doc, arena); return; }
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qw_pdf_reading_order_info(order, &info) == QW_STATUS_OK, "info t14_spanning_figure.pdf");
        CHECK(info.page_index == 0u && info.page_count == 1u, "page context t14_spanning_figure.pdf");
        CHECK(info.flags == 0x4405u, "page flags t14_spanning_figure.pdf p0: 0x4405");
        CHECK(info.order_source == 2u && info.confidence == 3u && info.column_count == 2u, "summary t14_spanning_figure.pdf p0");
        CHECK(info.line_count == 13u && info.block_count == 9u && info.paragraph_count == 9u && info.cluster_count == 387u && info.formula_span_count == 0u && info.structure_element_count == 0u, "counts t14_spanning_figure.pdf p0");
        static const char *const full = "Reading Order with a Spanning Figure\nAda Lovelace\n1 Setup\nThe left top block belongs to the\nsame band as the right top block.\n2 Data\nThe right top block belongs to the\nband above the figure.\nFigure 1: A wide spanning figure that sits between the two column blocks.\nThe left bottom block follows the\nfigure and its caption in reading order.\nThe right bottom block is read after\nthe left bottom block.";
        static const char *const full_para = "Reading Order with a Spanning Figure\n\nAda Lovelace\n\n1 Setup\n\nThe left top block belongs to the\nsame band as the right top block.\n\n2 Data\n\nThe right top block belongs to the\nband above the figure.\n\nFigure 1: A wide spanning figure that sits between the two column blocks.\n\nThe left bottom block follows the\nfigure and its caption in reading order.\n\nThe right bottom block is read after\nthe left bottom block.";
        expect_copy(order, 0u, full, "copy full t14_spanning_figure.pdf p0");
        expect_copy(order, QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, full_para, "copy full_para t14_spanning_figure.pdf p0");
        expect_copy_same(order, QW_PDF_READING_ORDER_TEXT_BODY_ONLY, 0u, "copy body==full t14_spanning_figure.pdf p0");
        expect_copy_same(order, QW_PDF_READING_ORDER_TEXT_BODY_ONLY | QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, "copy body_para==full_para t14_spanning_figure.pdf p0");
        {
            static const char *const kinds[] = {"TITLE", "AUTHOR", "HEADING", "PARAGRAPH", "HEADING", "PARAGRAPH", "CAPTION", "PARAGRAPH", "PARAGRAPH"};
            static const unsigned flags[] = {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
            static const int copyable[] = {1, 1, 1, 1, 1, 1, 1, 1, 1};
            static const unsigned columns[] = {4294967295u, 4294967295u, 0u, 0u, 1u, 1u, 4294967295u, 0u, 1u};
            static const unsigned cluster_first[] = {0u, 36u, 48u, 55u, 121u, 127u, 183u, 256u, 329u};
            static const unsigned cluster_count[] = {36u, 12u, 7u, 66u, 6u, 56u, 73u, 73u, 58u};
            expect_blocks(order, kinds, flags, copyable, columns, cluster_first, cluster_count, 9u, "blocks t14_spanning_figure.pdf p0");
        }
        {
            static const char *const kinds[] = {"TITLE", "AUTHOR", "HEADING", "PARAGRAPH", "HEADING", "PARAGRAPH", "CAPTION", "PARAGRAPH", "PARAGRAPH"};
            static const unsigned flags[] = {0u, 0u, 0u, 24u, 0u, 24u, 0u, 8u, 8u};
            static const unsigned cluster_first[] = {0u, 36u, 48u, 55u, 121u, 127u, 183u, 256u, 329u};
            static const unsigned cluster_count[] = {36u, 12u, 7u, 66u, 6u, 56u, 73u, 73u, 58u};
            expect_paragraphs(order, kinds, flags, cluster_first, cluster_count, 9u, "paragraphs t14_spanning_figure.pdf p0");
        }
        {
            static const char *const texts[] = {
                "Reading Order with a Spanning Figure", "Ada Lovelace", "1 Setup",
                "The left top block belongs to the", "same band as the right top block.",
                "2 Data", "The right top block belongs to the", "band above the figure.",
                "Figure 1: A wide spanning figure that sits between the two column blocks.",
                "The left bottom block follows the", "figure and its caption in reading order.",
                "The right bottom block is read after", "the left bottom block."
            };
            static const unsigned flags[] = {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
            static const unsigned cluster_first[] = {0u, 36u, 48u, 55u, 88u, 121u, 127u, 161u, 183u, 256u, 289u, 329u, 365u};
            static const unsigned cluster_count[] = {36u, 12u, 7u, 33u, 33u, 6u, 34u, 22u, 73u, 33u, 40u, 36u, 22u};
            expect_lines(order, texts, flags, cluster_first, cluster_count, 13u, "lines t14_spanning_figure.pdf p0");
        }
        expect_original_index_identity(order, 387u, "original index identity t14_spanning_figure.pdf p0");
        check_order_invariants(order, "invariants t14_spanning_figure.pdf p0");
        qw_pdf_reading_order_destroy(order);
        close_doc(doc, arena);
    }
}

static void test_t14_tagged_conflict(void) {
    {
        char path[1024];
        QwPdfReadingOrder *order = NULL;
        QwPdfReadingOrderInfo info;
        QwPdfDocument *doc = NULL;
        QwArena *arena = NULL;
        QwError error;
        fixture_path(path, sizeof(path), "t14_tagged_conflict.pdf");
        CHECK(open_path(path, &doc, &arena), "open t14_tagged_conflict.pdf");
        qw_error_clear(&error);
        CHECK(doc != NULL && qw_pdf_build_reading_order(doc, qw_pdf_page(doc, 0u), arena, 0u, NULL, &order, &error) == QW_STATUS_OK && order != NULL,
              "build t14_tagged_conflict.pdf page 0");
        if (order == NULL) { close_doc(doc, arena); return; }
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qw_pdf_reading_order_info(order, &info) == QW_STATUS_OK, "info t14_tagged_conflict.pdf");
        CHECK(info.page_index == 0u && info.page_count == 1u, "page context t14_tagged_conflict.pdf");
        CHECK(info.flags == 0x3200u, "page flags t14_tagged_conflict.pdf p0: 0x3200");
        CHECK(info.order_source == 2u && info.confidence == 2u && info.column_count == 1u, "summary t14_tagged_conflict.pdf p0");
        CHECK(info.line_count == 2u && info.block_count == 2u && info.paragraph_count == 2u && info.cluster_count == 39u && info.formula_span_count == 0u && info.structure_element_count == 1u, "counts t14_tagged_conflict.pdf p0");
        static const char *const full = "Top geometry line.\nBottom geometry line.";
        static const char *const full_para = "Top geometry line.\n\nBottom geometry line.";
        expect_copy(order, 0u, full, "copy full t14_tagged_conflict.pdf p0");
        expect_copy(order, QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, full_para, "copy full_para t14_tagged_conflict.pdf p0");
        expect_copy_same(order, QW_PDF_READING_ORDER_TEXT_BODY_ONLY, 0u, "copy body==full t14_tagged_conflict.pdf p0");
        expect_copy_same(order, QW_PDF_READING_ORDER_TEXT_BODY_ONLY | QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, "copy body_para==full_para t14_tagged_conflict.pdf p0");
        {
            static const char *const kinds[] = {"PARAGRAPH", "PARAGRAPH"};
            static const unsigned flags[] = {0u, 0u};
            static const int copyable[] = {1, 1};
            static const unsigned columns[] = {0u, 0u};
            static const unsigned cluster_first[] = {0u, 18u};
            static const unsigned cluster_count[] = {18u, 21u};
            expect_blocks(order, kinds, flags, copyable, columns, cluster_first, cluster_count, 2u, "blocks t14_tagged_conflict.pdf p0");
        }
        {
            static const char *const kinds[] = {"PARAGRAPH", "PARAGRAPH"};
            static const unsigned flags[] = {0u, 16u};
            static const unsigned cluster_first[] = {0u, 18u};
            static const unsigned cluster_count[] = {18u, 21u};
            expect_paragraphs(order, kinds, flags, cluster_first, cluster_count, 2u, "paragraphs t14_tagged_conflict.pdf p0");
        }
        {
            static const char *const texts[] = {
                "Top geometry line.", "Bottom geometry line."
            };
            static const unsigned flags[] = {0u, 0u};
            static const unsigned cluster_first[] = {0u, 18u};
            static const unsigned cluster_count[] = {18u, 21u};
            expect_lines(order, texts, flags, cluster_first, cluster_count, 2u, "lines t14_tagged_conflict.pdf p0");
        }
        expect_cluster_order(order, (const unsigned[]){0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u, 16u, 17u, 18u, 19u, 20u, 21u, 22u, 23u, 24u, 25u, 26u, 27u, 28u, 29u, 30u, 31u, 32u, 33u, 34u, 35u, 36u, 37u, 38u}, 39u, "cluster order t14_tagged_conflict.pdf p0");
        expect_line_clusters(order, 0u, (const unsigned[]){0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u, 16u, 17u}, 18u, "line 0 clusters t14_tagged_conflict.pdf p0");
        expect_line_clusters(order, 1u, (const unsigned[]){18u, 19u, 20u, 21u, 22u, 23u, 24u, 25u, 26u, 27u, 28u, 29u, 30u, 31u, 32u, 33u, 34u, 35u, 36u, 37u, 38u}, 21u, "line 1 clusters t14_tagged_conflict.pdf p0");
        expect_original_index_identity(order, 39u, "original index identity t14_tagged_conflict.pdf p0");
        check_order_invariants(order, "invariants t14_tagged_conflict.pdf p0");
        qw_pdf_reading_order_destroy(order);
        close_doc(doc, arena);
    }
}

static void test_t14_tagged_structure(void) {
    {
        char path[1024];
        QwPdfReadingOrder *order = NULL;
        QwPdfReadingOrderInfo info;
        QwPdfDocument *doc = NULL;
        QwArena *arena = NULL;
        QwError error;
        fixture_path(path, sizeof(path), "t14_tagged_structure.pdf");
        CHECK(open_path(path, &doc, &arena), "open t14_tagged_structure.pdf");
        qw_error_clear(&error);
        CHECK(doc != NULL && qw_pdf_build_reading_order(doc, qw_pdf_page(doc, 0u), arena, 0u, NULL, &order, &error) == QW_STATUS_OK && order != NULL,
              "build t14_tagged_structure.pdf page 0");
        if (order == NULL) { close_doc(doc, arena); return; }
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qw_pdf_reading_order_info(order, &info) == QW_STATUS_OK, "info t14_tagged_structure.pdf");
        CHECK(info.page_index == 0u && info.page_count == 1u, "page context t14_tagged_structure.pdf");
        CHECK(info.flags == 0x4100u, "page flags t14_tagged_structure.pdf p0: 0x4100");
        CHECK(info.order_source == 3u && info.confidence == 3u && info.column_count == 1u, "summary t14_tagged_structure.pdf p0");
        CHECK(info.line_count == 3u && info.block_count == 3u && info.paragraph_count == 3u && info.cluster_count == 62u && info.formula_span_count == 0u && info.structure_element_count == 3u, "counts t14_tagged_structure.pdf p0");
        static const char *const full = "A Structure-Aware Heading\nFIRST-IN-STRUCTURE\nSECOND-IN-STRUCTURE";
        static const char *const full_para = "A Structure-Aware Heading\n\nFIRST-IN-STRUCTURE\n\nSECOND-IN-STRUCTURE";
        expect_copy(order, 0u, full, "copy full t14_tagged_structure.pdf p0");
        expect_copy(order, QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, full_para, "copy full_para t14_tagged_structure.pdf p0");
        expect_copy_same(order, QW_PDF_READING_ORDER_TEXT_BODY_ONLY, 0u, "copy body==full t14_tagged_structure.pdf p0");
        expect_copy_same(order, QW_PDF_READING_ORDER_TEXT_BODY_ONLY | QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, "copy body_para==full_para t14_tagged_structure.pdf p0");
        {
            static const char *const kinds[] = {"HEADING", "PARAGRAPH", "PARAGRAPH"};
            static const unsigned flags[] = {7u, 15u, 15u};
            static const int copyable[] = {1, 1, 1};
            static const unsigned columns[] = {0u, 0u, 0u};
            static const unsigned cluster_first[] = {0u, 25u, 43u};
            static const unsigned cluster_count[] = {25u, 18u, 19u};
            expect_blocks(order, kinds, flags, copyable, columns, cluster_first, cluster_count, 3u, "blocks t14_tagged_structure.pdf p0");
        }
        {
            static const char *const kinds[] = {"HEADING", "PARAGRAPH", "PARAGRAPH"};
            static const unsigned flags[] = {0u, 16u, 16u};
            static const unsigned cluster_first[] = {0u, 25u, 43u};
            static const unsigned cluster_count[] = {25u, 18u, 19u};
            expect_paragraphs(order, kinds, flags, cluster_first, cluster_count, 3u, "paragraphs t14_tagged_structure.pdf p0");
        }
        {
            static const char *const texts[] = {
                "A Structure-Aware Heading", "FIRST-IN-STRUCTURE", "SECOND-IN-STRUCTURE"
            };
            static const unsigned flags[] = {0u, 0u, 0u};
            static const unsigned cluster_first[] = {0u, 25u, 43u};
            static const unsigned cluster_count[] = {25u, 18u, 19u};
            expect_lines(order, texts, flags, cluster_first, cluster_count, 3u, "lines t14_tagged_structure.pdf p0");
        }
        expect_cluster_order(order, (const unsigned[]){37u, 38u, 39u, 40u, 41u, 42u, 43u, 44u, 45u, 46u, 47u, 48u, 49u, 50u, 51u, 52u, 53u, 54u, 55u, 56u, 57u, 58u, 59u, 60u, 61u, 19u, 20u, 21u, 22u, 23u, 24u, 25u, 26u, 27u, 28u, 29u, 30u, 31u, 32u, 33u, 34u, 35u, 36u, 0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u, 16u, 17u, 18u}, 62u, "cluster order t14_tagged_structure.pdf p0");
        expect_line_clusters(order, 0u, (const unsigned[]){37u, 38u, 39u, 40u, 41u, 42u, 43u, 44u, 45u, 46u, 47u, 48u, 49u, 50u, 51u, 52u, 53u, 54u, 55u, 56u, 57u, 58u, 59u, 60u, 61u}, 25u, "line 0 clusters t14_tagged_structure.pdf p0");
        expect_line_clusters(order, 1u, (const unsigned[]){19u, 20u, 21u, 22u, 23u, 24u, 25u, 26u, 27u, 28u, 29u, 30u, 31u, 32u, 33u, 34u, 35u, 36u}, 18u, "line 1 clusters t14_tagged_structure.pdf p0");
        expect_line_clusters(order, 2u, (const unsigned[]){0u, 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u, 13u, 14u, 15u, 16u, 17u, 18u}, 19u, "line 2 clusters t14_tagged_structure.pdf p0");
        expect_original_index_identity(order, 62u, "original index identity t14_tagged_structure.pdf p0");
        check_order_invariants(order, "invariants t14_tagged_structure.pdf p0");
        qw_pdf_reading_order_destroy(order);
        close_doc(doc, arena);
    }
}

static void test_t14_two_column(void) {
    {
        char path[1024];
        QwPdfReadingOrder *order = NULL;
        QwPdfReadingOrderInfo info;
        QwPdfDocument *doc = NULL;
        QwArena *arena = NULL;
        QwError error;
        fixture_path(path, sizeof(path), "t14_two_column.pdf");
        CHECK(open_path(path, &doc, &arena), "open t14_two_column.pdf");
        qw_error_clear(&error);
        CHECK(doc != NULL && qw_pdf_build_reading_order(doc, qw_pdf_page(doc, 0u), arena, 0u, NULL, &order, &error) == QW_STATUS_OK && order != NULL,
              "build t14_two_column.pdf page 0");
        if (order == NULL) { close_doc(doc, arena); return; }
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qw_pdf_reading_order_info(order, &info) == QW_STATUS_OK, "info t14_two_column.pdf");
        CHECK(info.page_index == 0u && info.page_count == 1u, "page context t14_two_column.pdf");
        CHECK(info.flags == 0x4040du, "page flags t14_two_column.pdf p0: 0x4040d");
        CHECK(info.order_source == 2u && info.confidence == 3u && info.column_count == 2u, "summary t14_two_column.pdf p0");
        CHECK(info.line_count == 19u && info.block_count == 11u && info.paragraph_count == 11u && info.cluster_count == 595u && info.formula_span_count == 0u && info.structure_element_count == 0u, "counts t14_two_column.pdf p0");
        static const char *const full = "Two Column Journal 7\nColumns and Reading Order\nGrace Hopper and Donald Knuth\nAbstract. We compare geometric and structural reading order on a two-column page\nwith an untagged producer, and we keep the uncertainty visible on the page.\n1 Method\nThe left column is read before the\nright column. Its lines carry the first part\nof the argument and end on a short last\nline.\nA second left paragraph follows with\nindentation and a short end.\n2 Results\nThe right column comes after the\nwhole left column. Its heading and\nparagraphs follow the same rules.\nA second right paragraph closes the\npage with a short last line.\n7";
        static const char *const full_para = "Two Column Journal 7\n\nColumns and Reading Order\n\nGrace Hopper and Donald Knuth\n\nAbstract. We compare geometric and structural reading order on a two-column page\nwith an untagged producer, and we keep the uncertainty visible on the page.\n\n1 Method\n\nThe left column is read before the\nright column. Its lines carry the first part\nof the argument and end on a short last\nline.\n\nA second left paragraph follows with\nindentation and a short end.\n\n2 Results\n\nThe right column comes after the\nwhole left column. Its heading and\nparagraphs follow the same rules.\n\nA second right paragraph closes the\npage with a short last line.\n\n7";
        expect_copy(order, 0u, full, "copy full t14_two_column.pdf p0");
        expect_copy(order, QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, full_para, "copy full_para t14_two_column.pdf p0");
        expect_copy(order, QW_PDF_READING_ORDER_TEXT_BODY_ONLY, "Columns and Reading Order\nGrace Hopper and Donald Knuth\nAbstract. We compare geometric and structural reading order on a two-column page\nwith an untagged producer, and we keep the uncertainty visible on the page.\n1 Method\nThe left column is read before the\nright column. Its lines carry the first part\nof the argument and end on a short last\nline.\nA second left paragraph follows with\nindentation and a short end.\n2 Results\nThe right column comes after the\nwhole left column. Its heading and\nparagraphs follow the same rules.\nA second right paragraph closes the\npage with a short last line.", "copy body t14_two_column.pdf p0");
        expect_copy(order, QW_PDF_READING_ORDER_TEXT_BODY_ONLY | QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, "Columns and Reading Order\n\nGrace Hopper and Donald Knuth\n\nAbstract. We compare geometric and structural reading order on a two-column page\nwith an untagged producer, and we keep the uncertainty visible on the page.\n\n1 Method\n\nThe left column is read before the\nright column. Its lines carry the first part\nof the argument and end on a short last\nline.\n\nA second left paragraph follows with\nindentation and a short end.\n\n2 Results\n\nThe right column comes after the\nwhole left column. Its heading and\nparagraphs follow the same rules.\n\nA second right paragraph closes the\npage with a short last line.", "copy body_para t14_two_column.pdf p0");
        {
            static const char *const kinds[] = {"HEADER", "TITLE", "AUTHOR", "ABSTRACT", "HEADING", "PARAGRAPH", "PARAGRAPH", "HEADING", "PARAGRAPH", "PARAGRAPH", "ARTIFACT"};
            static const unsigned flags[] = {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
            static const int copyable[] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
            static const unsigned columns[] = {4294967295u, 4294967295u, 4294967295u, 4294967295u, 0u, 0u, 0u, 1u, 1u, 1u, 4294967295u};
            static const unsigned cluster_first[] = {0u, 20u, 45u, 74u, 229u, 237u, 359u, 423u, 432u, 531u, 594u};
            static const unsigned cluster_count[] = {20u, 25u, 29u, 155u, 8u, 122u, 64u, 9u, 99u, 63u, 1u};
            expect_blocks(order, kinds, flags, copyable, columns, cluster_first, cluster_count, 11u, "blocks t14_two_column.pdf p0");
        }
        {
            static const char *const kinds[] = {"HEADER", "TITLE", "AUTHOR", "ABSTRACT", "HEADING", "PARAGRAPH", "PARAGRAPH", "HEADING", "PARAGRAPH", "PARAGRAPH", "ARTIFACT"};
            static const unsigned flags[] = {0u, 0u, 0u, 24u, 0u, 24u, 24u, 0u, 24u, 24u, 0u};
            static const unsigned cluster_first[] = {0u, 20u, 45u, 74u, 229u, 237u, 359u, 423u, 432u, 531u, 594u};
            static const unsigned cluster_count[] = {20u, 25u, 29u, 155u, 8u, 122u, 64u, 9u, 99u, 63u, 1u};
            expect_paragraphs(order, kinds, flags, cluster_first, cluster_count, 11u, "paragraphs t14_two_column.pdf p0");
        }
        {
            static const char *const texts[] = {
                "Two Column Journal 7", "Columns and Reading Order",
                "Grace Hopper and Donald Knuth",
                "Abstract. We compare geometric and structural reading order on a two-column page",
                "with an untagged producer, and we keep the uncertainty visible on the page.",
                "1 Method", "The left column is read before the",
                "right column. Its lines carry the first part",
                "of the argument and end on a short last", "line.",
                "A second left paragraph follows with", "indentation and a short end.",
                "2 Results", "The right column comes after the",
                "whole left column. Its heading and", "paragraphs follow the same rules.",
                "A second right paragraph closes the", "page with a short last line.", "7"
            };
            static const unsigned flags[] = {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 4u};
            static const unsigned cluster_first[] = {0u, 20u, 45u, 74u, 154u, 229u, 237u, 271u, 315u, 354u, 359u, 395u, 423u, 432u, 464u, 498u, 531u, 566u, 594u};
            static const unsigned cluster_count[] = {20u, 25u, 29u, 80u, 75u, 8u, 34u, 44u, 39u, 5u, 36u, 28u, 9u, 32u, 34u, 33u, 35u, 28u, 1u};
            expect_lines(order, texts, flags, cluster_first, cluster_count, 19u, "lines t14_two_column.pdf p0");
        }
        expect_original_index_identity(order, 595u, "original index identity t14_two_column.pdf p0");
        check_order_invariants(order, "invariants t14_two_column.pdf p0");
        qw_pdf_reading_order_destroy(order);
        close_doc(doc, arena);
    }
}

static void test_t14_untagged_wrong_order(void) {
    {
        char path[1024];
        QwPdfReadingOrder *order = NULL;
        QwPdfReadingOrderInfo info;
        QwPdfDocument *doc = NULL;
        QwArena *arena = NULL;
        QwError error;
        fixture_path(path, sizeof(path), "t14_untagged_wrong_order.pdf");
        CHECK(open_path(path, &doc, &arena), "open t14_untagged_wrong_order.pdf");
        qw_error_clear(&error);
        CHECK(doc != NULL && qw_pdf_build_reading_order(doc, qw_pdf_page(doc, 0u), arena, 0u, NULL, &order, &error) == QW_STATUS_OK && order != NULL,
              "build t14_untagged_wrong_order.pdf page 0");
        if (order == NULL) { close_doc(doc, arena); return; }
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qw_pdf_reading_order_info(order, &info) == QW_STATUS_OK, "info t14_untagged_wrong_order.pdf");
        CHECK(info.page_index == 0u && info.page_count == 1u, "page context t14_untagged_wrong_order.pdf");
        CHECK(info.flags == 0x4401u, "page flags t14_untagged_wrong_order.pdf p0: 0x4401");
        CHECK(info.order_source == 2u && info.confidence == 3u && info.column_count == 2u, "summary t14_untagged_wrong_order.pdf p0");
        CHECK(info.line_count == 11u && info.block_count == 4u && info.paragraph_count == 4u && info.cluster_count == 300u && info.formula_span_count == 0u && info.structure_element_count == 0u, "counts t14_untagged_wrong_order.pdf p0");
        static const char *const full = "The left column starts the article\nhere. It must be read before the right\ncolumn even though it was painted\nlater.\nA second left paragraph follows\nbelow the first one.\nThe right column is painted first. It\ncarries the third and fourth paragraphs\nof the page.\nThe second right paragraph closes\nthe right column.";
        static const char *const full_para = "The left column starts the article\nhere. It must be read before the right\ncolumn even though it was painted\nlater.\n\nA second left paragraph follows\nbelow the first one.\n\nThe right column is painted first. It\ncarries the third and fourth paragraphs\nof the page.\n\nThe second right paragraph closes\nthe right column.";
        expect_copy(order, 0u, full, "copy full t14_untagged_wrong_order.pdf p0");
        expect_copy(order, QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, full_para, "copy full_para t14_untagged_wrong_order.pdf p0");
        expect_copy_same(order, QW_PDF_READING_ORDER_TEXT_BODY_ONLY, 0u, "copy body==full t14_untagged_wrong_order.pdf p0");
        expect_copy_same(order, QW_PDF_READING_ORDER_TEXT_BODY_ONLY | QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, "copy body_para==full_para t14_untagged_wrong_order.pdf p0");
        {
            static const char *const kinds[] = {"PARAGRAPH", "PARAGRAPH", "PARAGRAPH", "PARAGRAPH"};
            static const unsigned flags[] = {0u, 0u, 0u, 0u};
            static const int copyable[] = {1, 1, 1, 1};
            static const unsigned columns[] = {0u, 0u, 1u, 1u};
            static const unsigned cluster_first[] = {0u, 111u, 162u, 250u};
            static const unsigned cluster_count[] = {111u, 51u, 88u, 50u};
            expect_blocks(order, kinds, flags, copyable, columns, cluster_first, cluster_count, 4u, "blocks t14_untagged_wrong_order.pdf p0");
        }
        {
            static const char *const kinds[] = {"PARAGRAPH", "PARAGRAPH", "PARAGRAPH", "PARAGRAPH"};
            static const unsigned flags[] = {8u, 24u, 8u, 24u};
            static const unsigned cluster_first[] = {0u, 111u, 162u, 250u};
            static const unsigned cluster_count[] = {111u, 51u, 88u, 50u};
            expect_paragraphs(order, kinds, flags, cluster_first, cluster_count, 4u, "paragraphs t14_untagged_wrong_order.pdf p0");
        }
        {
            static const char *const texts[] = {
                "The left column starts the article", "here. It must be read before the right",
                "column even though it was painted", "later.",
                "A second left paragraph follows", "below the first one.",
                "The right column is painted first. It",
                "carries the third and fourth paragraphs", "of the page.",
                "The second right paragraph closes", "the right column."
            };
            static const unsigned flags[] = {0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u};
            static const unsigned cluster_first[] = {0u, 34u, 72u, 105u, 111u, 142u, 162u, 199u, 238u, 250u, 283u};
            static const unsigned cluster_count[] = {34u, 38u, 33u, 6u, 31u, 20u, 37u, 39u, 12u, 33u, 17u};
            expect_lines(order, texts, flags, cluster_first, cluster_count, 11u, "lines t14_untagged_wrong_order.pdf p0");
        }
        expect_original_index_identity(order, 300u, "original index identity t14_untagged_wrong_order.pdf p0");
        check_order_invariants(order, "invariants t14_untagged_wrong_order.pdf p0");
        qw_pdf_reading_order_destroy(order);
        close_doc(doc, arena);
    }
}

static void test_t14_vertical(void) {
    {
        char path[1024];
        QwPdfReadingOrder *order = NULL;
        QwPdfReadingOrderInfo info;
        QwPdfDocument *doc = NULL;
        QwArena *arena = NULL;
        QwError error;
        fixture_path(path, sizeof(path), "t14_vertical.pdf");
        CHECK(open_path(path, &doc, &arena), "open t14_vertical.pdf");
        qw_error_clear(&error);
        CHECK(doc != NULL && qw_pdf_build_reading_order(doc, qw_pdf_page(doc, 0u), arena, 0u, NULL, &order, &error) == QW_STATUS_OK && order != NULL,
              "build t14_vertical.pdf page 0");
        if (order == NULL) { close_doc(doc, arena); return; }
        memset(&info, 0, sizeof(info));
        info.struct_size = sizeof(info);
        CHECK(qw_pdf_reading_order_info(order, &info) == QW_STATUS_OK, "info t14_vertical.pdf");
        CHECK(info.page_index == 0u && info.page_count == 1u, "page context t14_vertical.pdf");
        CHECK(info.flags == 0x4400u, "page flags t14_vertical.pdf p0: 0x4400");
        CHECK(info.order_source == 2u && info.confidence == 3u && info.column_count == 0u, "summary t14_vertical.pdf p0");
        CHECK(info.line_count == 3u && info.block_count == 3u && info.paragraph_count == 3u && info.cluster_count == 13u && info.formula_span_count == 0u && info.structure_element_count == 0u, "counts t14_vertical.pdf p0");
        static const char *const full = "第一列文字\n第二列\n第一列三列";
        static const char *const full_para = "第一列文字\n\n第二列\n\n第一列三列";
        expect_copy(order, 0u, full, "copy full t14_vertical.pdf p0");
        expect_copy(order, QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, full_para, "copy full_para t14_vertical.pdf p0");
        expect_copy_same(order, QW_PDF_READING_ORDER_TEXT_BODY_ONLY, 0u, "copy body==full t14_vertical.pdf p0");
        expect_copy_same(order, QW_PDF_READING_ORDER_TEXT_BODY_ONLY | QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, QW_PDF_READING_ORDER_TEXT_PARAGRAPH_BREAKS, "copy body_para==full_para t14_vertical.pdf p0");
        {
            static const char *const kinds[] = {"PARAGRAPH", "PARAGRAPH", "PARAGRAPH"};
            static const unsigned flags[] = {0u, 0u, 0u};
            static const int copyable[] = {1, 1, 1};
            static const unsigned columns[] = {4294967295u, 4294967295u, 4294967295u};
            static const unsigned cluster_first[] = {0u, 5u, 8u};
            static const unsigned cluster_count[] = {5u, 3u, 5u};
            expect_blocks(order, kinds, flags, copyable, columns, cluster_first, cluster_count, 3u, "blocks t14_vertical.pdf p0");
        }
        {
            static const char *const kinds[] = {"PARAGRAPH", "PARAGRAPH", "PARAGRAPH"};
            static const unsigned flags[] = {0u, 0u, 0u};
            static const unsigned cluster_first[] = {0u, 5u, 8u};
            static const unsigned cluster_count[] = {5u, 3u, 5u};
            expect_paragraphs(order, kinds, flags, cluster_first, cluster_count, 3u, "paragraphs t14_vertical.pdf p0");
        }
        {
            static const char *const texts[] = {
                "第一列文字", "第二列", "第一列三列"
            };
            static const unsigned flags[] = {2u, 2u, 2u};
            static const unsigned cluster_first[] = {0u, 5u, 8u};
            static const unsigned cluster_count[] = {5u, 3u, 5u};
            expect_lines(order, texts, flags, cluster_first, cluster_count, 3u, "lines t14_vertical.pdf p0");
        }
        expect_cluster_order(order, (const unsigned[]){8u, 9u, 10u, 11u, 12u, 5u, 6u, 7u, 0u, 1u, 2u, 3u, 4u}, 13u, "cluster order t14_vertical.pdf p0");
        expect_line_clusters(order, 0u, (const unsigned[]){8u, 9u, 10u, 11u, 12u}, 5u, "line 0 clusters t14_vertical.pdf p0");
        expect_line_clusters(order, 1u, (const unsigned[]){5u, 6u, 7u}, 3u, "line 1 clusters t14_vertical.pdf p0");
        expect_line_clusters(order, 2u, (const unsigned[]){0u, 1u, 2u, 3u, 4u}, 5u, "line 2 clusters t14_vertical.pdf p0");
        expect_original_index_identity(order, 13u, "original index identity t14_vertical.pdf p0");
        check_order_invariants(order, "invariants t14_vertical.pdf p0");
        qw_pdf_reading_order_destroy(order);
        close_doc(doc, arena);
    }
}

int main(void) {
    test_api_contract();
    test_layout_only_equivalence();
    test_t14_ambiguous_columns();
    test_t14_formula_table();
    test_t14_multipage();
    test_t14_rtl_mixed();
    test_t14_single_column();
    test_t14_spanning_figure();
    test_t14_tagged_conflict();
    test_t14_tagged_structure();
    test_t14_two_column();
    test_t14_untagged_wrong_order();
    test_t14_vertical();
    printf("pdf_reading_order_test: %d checks, %d failures\n", g_checks,
           g_failures);
    return g_failures == 0 ? 0 : 1;
}
