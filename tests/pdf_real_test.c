#include <stdio.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"

#ifndef QW_PDF_SIMPLE_TOUNICODE
#  define QW_PDF_SIMPLE_TOUNICODE "simple-tounicode.pdf"
#endif

static int fail(const char *message) {
    fprintf(stderr, "pdf_real_test: %s\n", message);
    return 1;
}

int main(void) {
    QwError error;
    QwReadOptions options;
    QwSource source;
    QwDocument *document = NULL;
    const QwFixedView *fixed;
    size_t page_index;
    size_t block_index;
    size_t run_index;
    int found_dummy = 0;
    int found_pdf = 0;
    int status;

    qw_error_clear(&error);
    if (quirewise_pdf_register(&error) != QW_STATUS_OK) {
        return fail("registration failed");
    }
    qw_read_options_init(&options);
    options.format_hint = "pdf";
    status = qw_source_file(QW_PDF_SIMPLE_TOUNICODE, &source, &error);
    if (status != QW_STATUS_OK) {
        return fail("cannot open the fixture");
    }
    status = qw_read(&source, &options, &document, NULL);
    qw_source_close(&source);
    if (status != QW_STATUS_OK || document == NULL) {
        qw_document_free(document);
        return fail("read failed");
    }
    fixed = qw_document_fixed(document);
    if (fixed != NULL) {
        for (page_index = 0; page_index < fixed->page_count; page_index++) {
            const QwFixedPage *page = &fixed->pages[page_index];
            for (block_index = 0; block_index < page->block_count;
                 block_index++) {
                const QwFixedBlock *block = &page->blocks[block_index];
                for (run_index = 0; run_index < block->text_run_count;
                     run_index++) {
                    const char *text = block->text_runs[run_index].text;
                    if (text != NULL && strstr(text, "Dumm") != NULL) {
                        found_dummy = 1;
                    }
                    if (text != NULL && strstr(text, "PDF") != NULL) {
                        found_pdf = 1;
                    }
                }
            }
        }
    }
    qw_document_free(document);
    if (!found_dummy || !found_pdf) {
        return fail("simple TrueType /ToUnicode text was not decoded");
    }
    puts("pdf_real_test: ok");
    return 0;
}
