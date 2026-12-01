#include <stdio.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"

#ifndef QW_PDF_FILTER_LZW
#  define QW_PDF_FILTER_LZW "lzw.pdf"
#endif
#ifndef QW_PDF_FILTER_LZW_EARLY_ZERO
#  define QW_PDF_FILTER_LZW_EARLY_ZERO "lzw_early_zero.pdf"
#endif
#ifndef QW_PDF_FILTER_RUNLENGTH
#  define QW_PDF_FILTER_RUNLENGTH "runlength.pdf"
#endif
#ifndef QW_PDF_FILTER_CHAIN
#  define QW_PDF_FILTER_CHAIN "chain.pdf"
#endif

#define TEXT_CAPACITY 65536u

static int fail(const char *path, const char *message) {
    fprintf(stderr, "pdf_filter_test: %s: %s\n", path, message);
    return 1;
}

static int read_fixed_text(const char *path, char *text, size_t capacity) {
    QwError error;
    QwReadOptions options;
    QwSource source;
    QwDocument *document = NULL;
    const QwFixedView *fixed;
    size_t used = 0;
    int status;

    if (capacity == 0u) {
        return 0;
    }
    text[0] = '\0';
    qw_error_clear(&error);
    qw_read_options_init(&options);
    options.format_hint = "pdf";
    status = qw_source_file(path, &source, &error);
    if (status != QW_STATUS_OK) {
        return 0;
    }
    status = qw_read(&source, &options, &document, NULL);
    qw_source_close(&source);
    if (status != QW_STATUS_OK || document == NULL) {
        qw_document_free(document);
        return 0;
    }
    fixed = qw_document_fixed(document);
    if (fixed != NULL) {
        size_t page_index;
        for (page_index = 0; page_index < fixed->page_count; page_index++) {
            const QwFixedPage *page = &fixed->pages[page_index];
            size_t block_index;
            for (block_index = 0; block_index < page->block_count;
                 block_index++) {
                const QwFixedBlock *block = &page->blocks[block_index];
                size_t run_index;
                for (run_index = 0; run_index < block->text_run_count;
                     run_index++) {
                    const char *run = block->text_runs[run_index].text;
                    size_t length;
                    if (run == NULL) {
                        continue;
                    }
                    length = strlen(run);
                    if (used + length + 1u >= capacity) {
                        continue;
                    }
                    memcpy(text + used, run, length);
                    used += length;
                    text[used] = '\0';
                }
            }
        }
    }
    qw_document_free(document);
    return 1;
}

static int expect_text(const char *path, const char *needle) {
    char text[TEXT_CAPACITY];
    if (!read_fixed_text(path, text, sizeof(text))) {
        return fail(path, "read failed");
    }
    if (strstr(text, needle) == NULL) {
        return fail(path, "stream filter content was not decoded");
    }
    return 0;
}

int main(void) {
    QwError error;

    qw_error_clear(&error);
    if (quirewise_pdf_register(&error) != QW_STATUS_OK) {
        fprintf(stderr, "pdf_filter_test: registration failed\n");
        return 1;
    }
    if (expect_text(QW_PDF_FILTER_LZW, "w0199") != 0) {
        return 1;
    }
    if (expect_text(QW_PDF_FILTER_LZW_EARLY_ZERO, "w0199") != 0) {
        return 1;
    }
    if (expect_text(QW_PDF_FILTER_RUNLENGTH, "RunLength works") != 0) {
        return 1;
    }
    if (expect_text(QW_PDF_FILTER_CHAIN, "Chain works") != 0) {
        return 1;
    }
    puts("pdf_filter_test: ok");
    return 0;
}