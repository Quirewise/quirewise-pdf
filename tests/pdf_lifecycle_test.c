/* Repeated open/read/extract/compose cycles.
 *
 * The test is deliberately leak-shaped: every iteration must release the
 * document, source wrapper and output buffer. LeakSanitizer turns any missed
 * release into a failure in the shared runtime job. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"
#include "quirewise/pdf/internal/pdf_internal.h"

#ifndef QW_PDF_LIFECYCLE_MINIMAL
#  define QW_PDF_LIFECYCLE_MINIMAL "minimal.pdf"
#endif
#ifndef QW_PDF_LIFECYCLE_PATTERN
#  define QW_PDF_LIFECYCLE_PATTERN "tiling-pattern.pdf"
#endif

static int failures;

static void check(int condition, const char *message) {
    if (!condition) {
        failures++;
        fprintf(stderr, "pdf_lifecycle_test: %s\n", message);
    }
}

static unsigned char *read_file(const char *path, size_t *size_out) {
    FILE *file;
    long length;
    unsigned char *bytes;
    *size_out = 0u;
    file = fopen(path, "rb");
    if (file == NULL) {
        return NULL;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    length = ftell(file);
    if (length <= 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    bytes = (unsigned char *)malloc((size_t)length);
    if (bytes == NULL) {
        fclose(file);
        return NULL;
    }
    if (fread(bytes, 1u, (size_t)length, file) != (size_t)length) {
        free(bytes);
        fclose(file);
        return NULL;
    }
    fclose(file);
    *size_out = (size_t)length;
    return bytes;
}

static void check_memory_reads(const unsigned char *bytes, size_t size,
                               const char *label) {
    size_t iteration;
    for (iteration = 0u; iteration < 200u; ++iteration) {
        QwReadOptions options;
        QwSource source;
        QwDocument *document = NULL;
        memset(&source, 0, sizeof(source));
        qw_read_options_init(&options);
        options.format_hint = "pdf";
        check(qw_source_memory(bytes, size, &source) == QW_STATUS_OK, label);
        check(qw_read(&source, &options, &document, NULL) == QW_STATUS_OK,
              label);
        qw_source_close(&source);
        check(document != NULL, label);
        if (document != NULL) {
            check(qw_document_view_count(document) > 0u, label);
        }
        qw_document_free(document);
    }
}

static void check_internal_open(const char *path) {
    size_t iteration;
    for (iteration = 0u; iteration < 100u; ++iteration) {
        QwArena *arena = qw_arena_create(4096u);
        QwSource source;
        QwPdfDocument *document = NULL;
        QwError error;
        int status;
        check(arena != NULL, "arena");
        if (arena == NULL) {
            return;
        }
        memset(&source, 0, sizeof(source));
        qw_error_clear(&error);
        status = qw_source_file(path, &source, &error);
        check(status == QW_STATUS_OK, "file source");
        if (status == QW_STATUS_OK) {
            status = qw_pdf_open(&source, NULL, QW_REPAIR_NONE, NULL, arena,
                                 &document, NULL);
        }
        qw_source_close(&source);
        check(status == QW_STATUS_OK, "internal open");
        if (status == QW_STATUS_OK && document != NULL) {
            const QwPdfPage *page = qw_pdf_page(document, 0u);
            QwPdfPageText text;
            memset(&text, 0, sizeof(text));
            check(page != NULL, "page");
            if (page != NULL) {
                check(qw_pdf_extract_text(document, page, arena, &text, NULL) ==
                          QW_STATUS_OK,
                      "text extraction");
            }
            qw_pdf_close(document);
        }
        qw_arena_destroy(arena);
    }
}

static void check_compose(const char *path) {
    const char *paths[2];
    size_t iteration;
    paths[0] = path;
    paths[1] = path;
    for (iteration = 0u; iteration < 50u; ++iteration) {
        QwBuffer output;
        QwSink sink;
        qw_buffer_init(&output);
        check(qw_sink_memory(&output, &sink) == QW_STATUS_OK, "memory sink");
        check(qw_pdf_merge(paths, 2u, NULL, &sink, NULL) == QW_STATUS_OK,
              "merge");
        qw_sink_close(&sink);
        check(output.size > 0u, "merge produced bytes");
        qw_buffer_free(&output);
    }
}

int main(void) {
    size_t minimal_size = 0u;
    size_t pattern_size = 0u;
    unsigned char *minimal = read_file(QW_PDF_LIFECYCLE_MINIMAL, &minimal_size);
    unsigned char *pattern = read_file(QW_PDF_LIFECYCLE_PATTERN, &pattern_size);
    QwError error;
    qw_error_clear(&error);
    check(quirewise_pdf_register(&error) == QW_STATUS_OK, "register provider");
    check(minimal != NULL && minimal_size > 0u, "minimal fixture");
    check(pattern != NULL && pattern_size > 0u, "pattern fixture");
    if (minimal != NULL) {
        check_memory_reads(minimal, minimal_size, "minimal memory read");
        check_internal_open(QW_PDF_LIFECYCLE_MINIMAL);
        check_compose(QW_PDF_LIFECYCLE_MINIMAL);
    }
    if (pattern != NULL) {
        check_memory_reads(pattern, pattern_size, "pattern memory read");
        check_internal_open(QW_PDF_LIFECYCLE_PATTERN);
    }
    free(pattern);
    free(minimal);
    if (failures != 0) {
        fprintf(stderr, "pdf_lifecycle_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("pdf_lifecycle_test: ok\n");
    return 0;
}
