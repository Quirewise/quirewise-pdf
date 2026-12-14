/* Merge and split: object-level composition over the PDF fixtures. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/internal/pdf_internal.h"

#ifndef QW_PDF_COMPOSE_MINIMAL
#  define QW_PDF_COMPOSE_MINIMAL "minimal.pdf"
#endif
#ifndef QW_PDF_COMPOSE_XREFSTREAM
#  define QW_PDF_COMPOSE_XREFSTREAM "xrefstream.pdf"
#endif
#ifndef QW_PDF_COMPOSE_COMPRESSED
#  define QW_PDF_COMPOSE_COMPRESSED "compressed.pdf"
#endif
#ifndef QW_PDF_COMPOSE_ENCRYPTED
#  define QW_PDF_COMPOSE_ENCRYPTED "encrypted-rc4.pdf"
#endif

static int failures;

static void check(int condition, const char *message) {
    if (!condition) {
        failures++;
        fprintf(stderr, "pdf_compose_test: %s\n", message);
    }
}

typedef struct QwTestOutput {
    QwBuffer buffer;
    QwSink sink;
} QwTestOutput;

static int test_output_init(QwTestOutput *output) {
    memset(output, 0, sizeof(*output));
    qw_buffer_init(&output->buffer);
    return qw_sink_memory(&output->buffer, &output->sink);
}

static void test_output_free(QwTestOutput *output) {
    qw_sink_close(&output->sink);
    qw_buffer_free(&output->buffer);
}

static QwPdfDocument *test_open_output(QwTestOutput *output, QwArena *arena) {
    QwSource source;
    QwPdfDocument *document = NULL;
    int status;
    if (output->buffer.size == 0u) {
        return NULL;
    }
    status = qw_source_memory(output->buffer.data, output->buffer.size,
                              &source);
    if (status != QW_STATUS_OK) {
        return NULL;
    }
    status = qw_pdf_open(&source, NULL, 0, NULL, arena, &document, NULL);
    qw_source_close(&source);
    if (status != QW_STATUS_OK) {
        return NULL;
    }
    return document;
}

static int contains(const uint8_t *haystack, size_t size, const char *needle) {
    size_t needle_size = strlen(needle);
    size_t i;
    if (needle_size == 0u || size < needle_size) {
        return 0;
    }
    for (i = 0; i + needle_size <= size; i++) {
        if (memcmp(haystack + i, needle, needle_size) == 0) {
            return 1;
        }
    }
    return 0;
}

static int page_contains(const QwPdfDocument *document, size_t index,
                         const char *needle) {
    const QwPdfPage *page = qw_pdf_page(document, index);
    if (page == NULL || page->content.data == NULL) {
        return 0;
    }
    return contains(page->content.data, page->content.size, needle);
}

static void test_merge(QwArena *arena) {
    const char *paths[2] = {QW_PDF_COMPOSE_MINIMAL, QW_PDF_COMPOSE_XREFSTREAM};
    QwTestOutput output;
    QwPdfDocument *document;
    check(test_output_init(&output) == QW_STATUS_OK, "merge sink");
    check(qw_pdf_merge(paths, 2, NULL, &output.sink, NULL) == QW_STATUS_OK,
          "merge two one-page PDFs");
    qw_sink_close(&output.sink);
    memset(&output.sink, 0, sizeof(output.sink));
    check(output.buffer.size > 0u, "merge produced bytes");
    document = test_open_output(&output, arena);
    check(document != NULL, "merged output reopens");
    if (document != NULL) {
        check(qw_pdf_page_count(document) == 2u, "merged page count is 2");
        check(page_contains(document, 0u, "Hello"), "merged page 1 text");
        check(page_contains(document, 1u, "Xref"), "merged page 2 text");
        qw_pdf_close(document);
    }
    test_output_free(&output);
}

static void test_merge_determinism(QwArena *arena) {
    const char *paths[3] = {QW_PDF_COMPOSE_MINIMAL, QW_PDF_COMPOSE_MINIMAL,
                            QW_PDF_COMPOSE_XREFSTREAM};
    QwTestOutput first;
    QwTestOutput second;
    check(test_output_init(&first) == QW_STATUS_OK, "determinism sink 1");
    check(test_output_init(&second) == QW_STATUS_OK, "determinism sink 2");
    check(qw_pdf_merge(paths, 3, NULL, &first.sink, NULL) == QW_STATUS_OK,
          "first merge");
    check(qw_pdf_merge(paths, 3, NULL, &second.sink, NULL) == QW_STATUS_OK,
          "second merge");
    check(first.buffer.size == second.buffer.size, "merge size is stable");
    if (first.buffer.size == second.buffer.size && first.buffer.size > 0u) {
        check(memcmp(first.buffer.data, second.buffer.data, first.buffer.size) ==
                  0,
              "merge output is byte identical across runs");
    }
    {
        QwPdfDocument *document = test_open_output(&first, arena);
        check(document != NULL, "three-way merge reopens");
        if (document != NULL) {
            check(qw_pdf_page_count(document) == 3u,
                  "three-way merge has 3 pages");
            qw_pdf_close(document);
        }
    }
    test_output_free(&first);
    test_output_free(&second);
}

static void test_split(QwArena *arena) {
    QwTestOutput output;
    QwPdfDocument *document;
    check(test_output_init(&output) == QW_STATUS_OK, "split sink");
    check(qw_pdf_split(QW_PDF_COMPOSE_COMPRESSED, 2, 2, NULL, &output.sink,
                       NULL) == QW_STATUS_OK,
          "split page 2 of 2");
    qw_sink_close(&output.sink);
    memset(&output.sink, 0, sizeof(output.sink));
    document = test_open_output(&output, arena);
    check(document != NULL, "split output reopens");
    if (document != NULL) {
        check(qw_pdf_page_count(document) == 1u, "split kept one page");
        check(page_contains(document, 0u, "Page two"), "split kept page two");
        qw_pdf_close(document);
    }
    test_output_free(&output);

    check(test_output_init(&output) == QW_STATUS_OK, "split-first sink");
    check(qw_pdf_split(QW_PDF_COMPOSE_COMPRESSED, 1, 1, NULL, &output.sink,
                       NULL) == QW_STATUS_OK,
          "split page 1 of 2");
    qw_sink_close(&output.sink);
    memset(&output.sink, 0, sizeof(output.sink));
    document = test_open_output(&output, arena);
    check(document != NULL, "first-page split reopens");
    if (document != NULL) {
        check(qw_pdf_page_count(document) == 1u, "first split kept one page");
        check(page_contains(document, 0u, "Page one"),
              "first split kept page one");
        qw_pdf_close(document);
    }
    test_output_free(&output);
}

static void test_split_all(QwArena *arena) {
    QwTestOutput output;
    QwPdfDocument *document;
    check(test_output_init(&output) == QW_STATUS_OK, "split-all sink");
    check(qw_pdf_split(QW_PDF_COMPOSE_COMPRESSED, 0, 0, NULL, &output.sink,
                       NULL) == QW_STATUS_OK,
          "split with 0,0 selects every page");
    qw_sink_close(&output.sink);
    memset(&output.sink, 0, sizeof(output.sink));
    document = test_open_output(&output, arena);
    check(document != NULL, "split-all reopens");
    if (document != NULL) {
        check(qw_pdf_page_count(document) == 2u, "split-all kept both pages");
        qw_pdf_close(document);
    }
    test_output_free(&output);
}

static void test_errors(void) {
    QwTestOutput output;
    QwReport *report = qw_report_create();
    check(test_output_init(&output) == QW_STATUS_OK, "error sink");
    check(qw_pdf_split(QW_PDF_COMPOSE_COMPRESSED, 3, 3, NULL, &output.sink,
                       report) != QW_STATUS_OK,
          "out-of-range split fails");
    check(output.buffer.size == 0u, "failed split writes nothing");
    check(qw_report_error(report) != NULL &&
              strcmp(qw_report_error(report)->code, "pdf/page_range") == 0,
          "out-of-range split reports pdf/page_range");
    test_output_free(&output);
    qw_report_destroy(report);

    {
        const char *paths[1] = {QW_PDF_COMPOSE_ENCRYPTED};
        QwTestOutput encrypted;
        QwReport *encrypted_report = qw_report_create();
        check(test_output_init(&encrypted) == QW_STATUS_OK, "encrypted sink");
        check(qw_pdf_merge(paths, 1, NULL, &encrypted.sink, encrypted_report) ==
                  QW_STATUS_ERR_SECURITY,
              "encrypted merge is rejected");
        check(encrypted.buffer.size == 0u, "encrypted merge writes nothing");
        test_output_free(&encrypted);
        qw_report_destroy(encrypted_report);
    }
}

int main(void) {
    QwArena *arena = qw_arena_create(4096);
    if (arena == NULL) {
        fprintf(stderr, "pdf_compose_test: arena allocation failed\n");
        return 1;
    }
    test_merge(arena);
    test_merge_determinism(arena);
    test_split(arena);
    test_split_all(arena);
    test_errors();
    qw_arena_destroy(arena);
    if (failures != 0) {
        fprintf(stderr, "pdf_compose_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("pdf_compose_test: all checks passed\n");
    return 0;
}
