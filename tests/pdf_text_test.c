#include <stdio.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"

#ifndef QW_PDF_SCALED_TEXT
#  define QW_PDF_SCALED_TEXT "scaled_text.pdf"
#endif
#ifndef QW_PDF_KERNED_TEXT
#  define QW_PDF_KERNED_TEXT "kerned_text.pdf"
#endif

#define MAX_RUNS 32u
#define TEXT_SIZE 64u

typedef struct RunInfo {
    char text[TEXT_SIZE];
    double x0;
    double y0;
    double x1;
    double y1;
} RunInfo;

static int fail(const char *message) {
    fprintf(stderr, "pdf_text_test: %s\n", message);
    return 1;
}

static size_t collect_runs(const char *path, RunInfo *runs, size_t capacity) {
    QwError error;
    QwReadOptions options;
    QwSource source;
    QwDocument *document = NULL;
    const QwFixedView *fixed;
    size_t count = 0;
    size_t status;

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
                    const QwFixedTextRun *run = &block->text_runs[run_index];
                    size_t length;
                    if (count == capacity || run->text == NULL) {
                        continue;
                    }
                    length = strlen(run->text);
                    if (length >= TEXT_SIZE) {
                        length = TEXT_SIZE - 1u;
                    }
                    memcpy(runs[count].text, run->text, length);
                    runs[count].text[length] = '\0';
                    runs[count].x0 = block->bbox.x0;
                    runs[count].y0 = block->bbox.y0;
                    runs[count].x1 = block->bbox.x1;
                    runs[count].y1 = block->bbox.y1;
                    count++;
                }
            }
        }
    }
    qw_document_free(document);
    return count;
}

static const RunInfo *find_run(const RunInfo *runs, size_t count,
                               const char *text) {
    size_t i;
    for (i = 0; i < count; i++) {
        if (strcmp(runs[i].text, text) == 0) {
            return &runs[i];
        }
    }
    return NULL;
}

static int check_scaled_text(const RunInfo *runs, size_t count) {
    const RunInfo *first = find_run(runs, count, "Scaled");
    const RunInfo *second = find_run(runs, count, "Second");
    double delta;

    if (first == NULL || second == NULL) {
        return fail("scaled fixture: both runs were not decoded");
    }
    /* Tm 10 scales 1pt text to 10pt; TD -12 must move 120 points down.
     * The fixed view uses top-down coordinates, so the second run has the
     * larger y. */
    delta = second->y0 - first->y0;
    if (delta < 115.0 || delta > 125.0) {
        return fail("scaled fixture: TD was applied without the Tm scale");
    }
    if (first->x0 < 71.0 || first->x0 > 73.0 || second->x0 < 71.0 ||
        second->x0 > 73.0) {
        return fail("scaled fixture: text origin is not the Tm translation");
    }
    return 0;
}

static int check_kerned_text(const RunInfo *runs, size_t count) {
    const RunInfo *first = find_run(runs, count, "Ker");
    const RunInfo *second = find_run(runs, count, "ning");

    if (first == NULL || second == NULL) {
        return fail("kerned fixture: TJ array runs were not decoded");
    }
    if (second->x0 <= first->x0 + 20.0) {
        return fail("kerned fixture: TJ advance did not move the pen");
    }
    return 0;
}

int main(void) {
    RunInfo runs[MAX_RUNS];
    size_t count;
    QwError error;

    qw_error_clear(&error);
    if (quirewise_pdf_register(&error) != QW_STATUS_OK) {
        return fail("registration failed");
    }
    count = collect_runs(QW_PDF_SCALED_TEXT, runs, MAX_RUNS);
    if (count < 2u) {
        return fail("scaled fixture: read failed");
    }
    if (check_scaled_text(runs, count) != 0) {
        return 1;
    }
    count = collect_runs(QW_PDF_KERNED_TEXT, runs, MAX_RUNS);
    if (count < 2u) {
        return fail("kerned fixture: read failed");
    }
    if (check_kerned_text(runs, count) != 0) {
        return 1;
    }
    puts("pdf_text_test: ok");
    return 0;
}