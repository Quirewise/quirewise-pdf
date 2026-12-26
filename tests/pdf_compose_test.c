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
#ifndef QW_PDF_COMPOSE_STRUCTURE
#  define QW_PDF_COMPOSE_STRUCTURE "with-structure.pdf"
#endif
#ifndef QW_PDF_COMPOSE_OUTLINES
#  define QW_PDF_COMPOSE_OUTLINES "outlines-two-pages.pdf"
#endif
#ifndef QW_PDF_COMPOSE_NAMED_DESTS
#  define QW_PDF_COMPOSE_NAMED_DESTS "outlines-named-dests.pdf"
#endif
#ifndef QW_PDF_COMPOSE_INLINE_DESTS
#  define QW_PDF_COMPOSE_INLINE_DESTS "outlines-inline-dests.pdf"
#endif
#ifndef QW_PDF_COMPOSE_INLINE_NAMES
#  define QW_PDF_COMPOSE_INLINE_NAMES "outlines-inline-names.pdf"
#endif

static int failures;

static void check(int condition, const char *message) {
    if (!condition) {
        failures++;
        fprintf(stderr, "pdf_compose_test: %s\n", message);
    }
}

static int report_has_warning(const QwReport *report, const char *code) {
    size_t index;
    if (report == NULL) return 0;
    for (index = 0u; index < qw_report_warning_count(report); index++) {
        const QwWarning *warning = qw_report_warning(report, index);
        if (warning != NULL && warning->code != NULL &&
            strcmp(warning->code, code) == 0) {
            return 1;
        }
    }
    return 0;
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

static void test_outline_preservation(QwArena *arena) {
    const char *paths[2] = {QW_PDF_COMPOSE_STRUCTURE, QW_PDF_COMPOSE_MINIMAL};
    const char *outline_paths[2] = {QW_PDF_COMPOSE_OUTLINES,
                                    QW_PDF_COMPOSE_MINIMAL};
    QwReport *report;
    QwTestOutput output;
    QwPdfDocument *document;
    QwPdfObj *outlines;
    check(test_output_init(&output) == QW_STATUS_OK, "outline merge sink");
    check(qw_pdf_merge(paths, 2, NULL, &output.sink, NULL) == QW_STATUS_OK,
          "merge with first-source outlines");
    qw_sink_close(&output.sink);
    memset(&output.sink, 0, sizeof(output.sink));
    document = test_open_output(&output, arena);
    check(document != NULL, "outline merge output reopens");
    if (document != NULL) {
        check(qw_pdf_page_count(document) == 2u,
              "outline merge kept both pages");
        outlines = qw_pdf_dict_get(document, document->root, "Outlines");
        check(outlines != NULL && outlines->kind == QW_PDF_DICT,
              "merge preserves first-source outline root when pages mapped");
        qw_pdf_close(document);
    }
    test_output_free(&output);
    check(test_output_init(&output) == QW_STATUS_OK, "outline split sink");
    check(qw_pdf_split(QW_PDF_COMPOSE_STRUCTURE, 0, 0, NULL, &output.sink,
                       NULL) == QW_STATUS_OK,
          "all-pages split with outlines");
    qw_sink_close(&output.sink);
    memset(&output.sink, 0, sizeof(output.sink));
    document = test_open_output(&output, arena);
    check(document != NULL, "outline split output reopens");
    if (document != NULL) {
        outlines = qw_pdf_dict_get(document, document->root, "Outlines");
        check(outlines != NULL && outlines->kind == QW_PDF_DICT,
              "all-pages split preserves outline root");
        qw_pdf_close(document);
    }
    test_output_free(&output);
    check(test_output_init(&output) == QW_STATUS_OK,
          "nested outline merge sink");
    report = qw_report_create();
    check(qw_pdf_merge(outline_paths, 2, NULL, &output.sink, NULL) ==
              QW_STATUS_OK &&
              report != NULL &&
              !report_has_warning(report, "pdf/compose_structure_dropped"),
          "merge nested outline fixture with second document");
    qw_report_destroy(report);
    qw_sink_close(&output.sink);
    memset(&output.sink, 0, sizeof(output.sink));
    document = test_open_output(&output, arena);
    check(document != NULL, "nested outline merge output reopens");
    if (document != NULL) {
        QwPdfObj *first;
        QwPdfObj *child;
        QwPdfObj *next;
        check(qw_pdf_page_count(document) == 3u,
              "nested outline merge kept all three pages");
        outlines = qw_pdf_dict_get(document, document->root, "Outlines");
        check(outlines != NULL && outlines->kind == QW_PDF_DICT &&
                  qw_pdf_obj_int(document, qw_pdf_dict_get(document, outlines,
                                                          "Count"),
                                 -1) == 3,
              "nested outline root Count is preserved");
        first = qw_pdf_dict_get(document, outlines, "First");
        check(first != NULL &&
                  qw_pdf_obj_int(document, qw_pdf_dict_get(document, first,
                                                          "Count"),
                                 -1) == 1,
              "nested first outline item count is preserved");
        check(first != NULL &&
                  strcmp(qw_pdf_string_text(
                             document,
                             qw_pdf_dict_get(document, first, "Title")),
                         "First chapter") == 0,
              "nested first outline item title is preserved");
        child = qw_pdf_dict_get(document, first, "First");
        check(first != NULL && child != NULL &&
                  strcmp(qw_pdf_string_text(
                             document,
                             qw_pdf_dict_get(document, child, "Title")),
                         "Section") == 0 &&
                  qw_pdf_array_get(
                      document,
                      qw_pdf_dict_get(document, child, "Dest"), 0u) ==
                      qw_pdf_page(document, 0u)->dict,
              "nested child outline title/destination is preserved");
        next = qw_pdf_dict_get(document, first, "Next");
        check(next != NULL &&
                  strcmp(qw_pdf_string_text(
                             document,
                             qw_pdf_dict_get(document, next, "Title")),
                         "Second chapter") == 0 &&
                  qw_pdf_array_get(
                      document,
                      qw_pdf_dict_get(document, next, "Dest"), 0u) ==
                      qw_pdf_page(document, 1u)->dict,
              "sibling outline title/destination is preserved and remapped");
        qw_pdf_close(document);
    }
    test_output_free(&output);
    check(test_output_init(&output) == QW_STATUS_OK,
          "partial outline split sink");
    report = qw_report_create();
    check(qw_pdf_split(QW_PDF_COMPOSE_OUTLINES, 1, 1, NULL, &output.sink,
                       report) == QW_STATUS_OK &&
              report != NULL &&
              report_has_warning(report, "pdf/compose_structure_dropped"),
          "partial-page split with outlines");
    qw_report_destroy(report);
    qw_sink_close(&output.sink);
    memset(&output.sink, 0, sizeof(output.sink));
    document = test_open_output(&output, arena);
    check(document != NULL, "partial outline split output reopens");
    if (document != NULL) {
        check(qw_pdf_page_count(document) == 1u,
              "partial outline split kept one page");
        check(qw_pdf_dict_get(document, document->root, "Outlines") == NULL,
              "partial selection drops unmapped outlines");
        qw_pdf_close(document);
    }
    test_output_free(&output);
}

static void test_named_destination_preservation(QwArena *arena) {
    const char *paths[2] = {QW_PDF_COMPOSE_NAMED_DESTS,
                            QW_PDF_COMPOSE_MINIMAL};
    const char *inline_paths[2] = {QW_PDF_COMPOSE_INLINE_DESTS,
                                   QW_PDF_COMPOSE_MINIMAL};
    const char *inline_names_paths[2] = {QW_PDF_COMPOSE_INLINE_NAMES,
                                          QW_PDF_COMPOSE_MINIMAL};
    QwTestOutput output;
    QwPdfDocument *document;
    QwPdfObj *outlines;
    QwPdfObj *first;
    QwPdfObj *second;
    QwPdfObj *names;
    QwPdfObj *dests;
    QwPdfObj *name_array;
    QwPdfObj *first_dest;
    QwPdfObj *second_dest;
    check(test_output_init(&output) == QW_STATUS_OK,
          "named destination merge sink");
    check(qw_pdf_merge(paths, 2, NULL, &output.sink, NULL) == QW_STATUS_OK,
          "merge outlines with named destinations");
    qw_sink_close(&output.sink);
    memset(&output.sink, 0, sizeof(output.sink));
    document = test_open_output(&output, arena);
    check(document != NULL, "named destination merge output reopens");
    if (document != NULL) {
        check(qw_pdf_page_count(document) == 3u,
              "named destination merge kept three pages");
        outlines = qw_pdf_dict_get(document, document->root, "Outlines");
        first = qw_pdf_dict_get(document, outlines, "First");
        second = qw_pdf_dict_get(document, outlines, "Last");
        check(first != NULL &&
                  strcmp(qw_pdf_string_text(
                             document,
                             qw_pdf_dict_get(document, first, "Dest")),
                         "first") == 0 &&
                  second != NULL &&
                  strcmp(qw_pdf_string_text(
                             document,
                             qw_pdf_dict_get(
                                 document,
                                 qw_pdf_dict_get(document, second, "A"),
                                 "D")),
                         "second") == 0,
              "outline destination names survive merge");
        names = qw_pdf_dict_get(document, document->root, "Names");
        dests = qw_pdf_dict_get(document, names, "Dests");
        name_array = qw_pdf_dict_get(document, dests, "Names");
        check(names != NULL && dests != NULL && name_array != NULL &&
                  name_array->kind == QW_PDF_ARRAY &&
                  name_array->value.array.count == 4u,
              "catalog Names/Dests tree is copied to output");
        first_dest = qw_pdf_array_get(document, name_array, 1u);
        second_dest = qw_pdf_array_get(document, name_array, 3u);
        check(first_dest != NULL && second_dest != NULL &&
                  strcmp(qw_pdf_string_text(
                             document,
                             qw_pdf_array_get(document, name_array, 0u)),
                         "first") == 0 &&
                  strcmp(qw_pdf_string_text(
                             document,
                             qw_pdf_array_get(document, name_array, 2u)),
                         "second") == 0 &&
                  qw_pdf_array_get(document, first_dest, 0u) ==
                      qw_pdf_page(document, 0u)->dict &&
                  qw_pdf_array_get(document, second_dest, 0u) ==
                      qw_pdf_page(document, 1u)->dict,
              "named destinations remap to composed page objects");
        qw_pdf_close(document);
    }
    test_output_free(&output);
    check(test_output_init(&output) == QW_STATUS_OK,
          "inline destination merge sink");
    check(qw_pdf_merge(inline_paths, 2, NULL, &output.sink, NULL) ==
              QW_STATUS_OK,
          "merge outlines with inline Dests dictionary");
    qw_sink_close(&output.sink);
    memset(&output.sink, 0, sizeof(output.sink));
    document = test_open_output(&output, arena);
    check(document != NULL, "inline destination merge output reopens");
    if (document != NULL) {
        check(qw_pdf_page_count(document) == 3u,
              "inline destination merge kept three pages");
        dests = qw_pdf_dict_get(document, document->root, "Dests");
        first_dest = qw_pdf_dict_get(document, dests, "first");
        second_dest = qw_pdf_dict_get(document, dests, "second");
        check(dests != NULL && dests->kind == QW_PDF_DICT &&
                  first_dest != NULL && second_dest != NULL &&
                  qw_pdf_array_get(document, first_dest, 0u) ==
                      qw_pdf_page(document, 0u)->dict &&
                  qw_pdf_array_get(document, second_dest, 0u) ==
                      qw_pdf_page(document, 1u)->dict,
              "inline catalog Dests destinations remap to output pages");
        qw_pdf_close(document);
    }
    test_output_free(&output);
    check(test_output_init(&output) == QW_STATUS_OK,
          "inline Names/Dests merge sink");
    check(qw_pdf_merge(inline_names_paths, 2, NULL, &output.sink, NULL) ==
              QW_STATUS_OK,
          "merge outlines with inline Names/Dests tree");
    qw_sink_close(&output.sink);
    memset(&output.sink, 0, sizeof(output.sink));
    document = test_open_output(&output, arena);
    check(document != NULL, "inline Names/Dests merge output reopens");
    if (document != NULL) {
        check(qw_pdf_page_count(document) == 3u,
              "inline Names/Dests merge kept three pages");
        names = qw_pdf_dict_get(document, document->root, "Names");
        dests = qw_pdf_dict_get(document, names, "Dests");
        name_array = qw_pdf_dict_get(document, dests, "Names");
        first_dest = qw_pdf_array_get(document, name_array, 1u);
        second_dest = qw_pdf_array_get(document, name_array, 3u);
        check(names != NULL && dests != NULL && name_array != NULL &&
                  name_array->kind == QW_PDF_ARRAY &&
                  name_array->value.array.count == 4u &&
                  first_dest != NULL && second_dest != NULL &&
                  qw_pdf_array_get(document, first_dest, 0u) ==
                      qw_pdf_page(document, 0u)->dict &&
                  qw_pdf_array_get(document, second_dest, 0u) ==
                      qw_pdf_page(document, 1u)->dict,
              "inline Names/Dests tree remaps to output pages");
        qw_pdf_close(document);
    }
    test_output_free(&output);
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
    test_outline_preservation(arena);
    test_named_destination_preservation(arena);
    qw_arena_destroy(arena);
    if (failures != 0) {
        fprintf(stderr, "pdf_compose_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("pdf_compose_test: all checks passed\n");
    return 0;
}
