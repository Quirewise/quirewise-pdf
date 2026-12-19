/*
 * TeX-style PDF word spacing in the extracted text.
 *
 * TeX positioners express interword glue as a TJ displacement (or a text
 * position change) instead of a space glyph. The test reads synthetic,
 * redistributable fixtures through the normal read/convert path and checks
 * the resulting text: real word gaps become one space, while kerning, tight
 * TJ adjustments, explicit spaces, CJK text and line breaks are preserved.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"

#ifndef QW_PDF_TEX_SPACING_FIXTURES
#  define QW_PDF_TEX_SPACING_FIXTURES "tests/fixtures"
#endif

static int g_failures;

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            g_failures++;                                                       \
        }                                                                       \
    } while (0)

static const char *const test_writer_targets[] = {"txt"};

static int block_has_text(const QwBlock *block) {
    size_t run_index;
    for (run_index = 0; run_index < block->run_count; run_index++) {
        if (block->runs[run_index].text != NULL &&
            block->runs[run_index].text[0] != '\0') {
            return 1;
        }
    }
    return 0;
}

static int test_writer_run(const QwProvider *provider,
                           const QwDocument *document,
                           const QwWriteOptions *options, QwSink *sink,
                           QwReport *report) {
    const QwFlowView *flow = qw_document_flow(document);
    size_t section_index;
    size_t block_index;
    int first = 1;
    (void)provider;
    (void)options;
    (void)report;
    if (flow == NULL) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    for (section_index = 0; section_index < flow->section_count; section_index++) {
        const QwSection *section = &flow->sections[section_index];
        for (block_index = 0; block_index < section->block_count; block_index++) {
            const QwBlock *block = &section->blocks[block_index];
            size_t run_index;
            if (block->kind == QW_BLOCK_PAGE_BREAK) {
                if (sink->write(sink->ctx, "\f", 1) != QW_STATUS_OK) {
                    return QW_STATUS_ERR_IO;
                }
                continue;
            }
            if (!block_has_text(block)) {
                continue;
            }
            if (!first) {
                if (sink->write(sink->ctx, "\n", 1) != QW_STATUS_OK) {
                    return QW_STATUS_ERR_IO;
                }
            }
            first = 0;
            for (run_index = 0; run_index < block->run_count; run_index++) {
                const QwRun *run = &block->runs[run_index];
                if (run->text != NULL &&
                    sink->write(sink->ctx, run->text, strlen(run->text)) !=
                        QW_STATUS_OK) {
                    return QW_STATUS_ERR_IO;
                }
            }
        }
    }
    return QW_STATUS_OK;
}

static const QwProvider test_writer = {
    "pdfcheck",
    "1",
    NULL,
    0,
    NULL,
    0,
    {0, 0, 0, 0, NULL},
    {test_writer_targets, 1, QW_VIEW_MASK(QW_VIEW_FLOW),
     QW_VIEW_MASK(QW_VIEW_FLOW), QW_FEATURE_TEXT | QW_FEATURE_LAYOUT,
     QW_TIER_T2, QW_QUALITY_B, test_writer_run},
    {0, 0, 0, 0, 0, 0},
    {"corpus/quirewise-pdf/pdf@1.0", NULL, 0, "reports/quirewise-pdf/pdf.json"},
    NULL,
    0};

static int extract_text(const char *name, char *out, size_t capacity) {
    char path[1024];
    QwError error;
    QwConvertOptions options;
    QwSource source;
    QwBuffer buffer;
    QwSink sink;
    QwStatus status;
    size_t length;

    if (snprintf(path, sizeof(path), "%s/%s", QW_PDF_TEX_SPACING_FIXTURES,
                 name) <= 0) {
        return 0;
    }
    qw_error_clear(&error);
    qw_convert_options_init(&options);
    options.format_hint = "pdf";
    qw_buffer_init(&buffer);
    if (qw_source_file(path, &source, &error) != QW_STATUS_OK) {
        qw_buffer_free(&buffer);
        return 0;
    }
    if (qw_sink_memory(&buffer, &sink) != QW_STATUS_OK) {
        qw_source_close(&source);
        qw_buffer_free(&buffer);
        return 0;
    }
    status = qw_convert(&source, "txt", &options, &sink, NULL);
    qw_source_close(&source);
    (void)qw_sink_close(&sink);
    if (status != QW_STATUS_OK || buffer.data == NULL || buffer.size == 0u) {
        qw_buffer_free(&buffer);
        return 0;
    }
    length = buffer.size < capacity - 1u ? buffer.size : capacity - 1u;
    memcpy(out, buffer.data, length);
    out[length] = '\0';
    qw_buffer_free(&buffer);
    return 1;
}

static void check_text(const char *name, const char *expected) {
    char actual[1024];
    if (!extract_text(name, actual, sizeof(actual))) {
        fprintf(stderr, "FAIL %s: extraction failed\n", name);
        g_failures++;
        return;
    }
    if (strcmp(actual, expected) != 0) {
        fprintf(stderr, "FAIL %s: got \"%s\", expected \"%s\"\n", name, actual,
                expected);
        g_failures++;
        return;
    }
    if (strstr(actual, "  ") != NULL) {
        fprintf(stderr, "FAIL %s: duplicate spaces in \"%s\"\n", name, actual);
        g_failures++;
    }
    if (strstr(actual, "\xEF\xBF\xBD") != NULL) {
        fprintf(stderr, "FAIL %s: replacement character in \"%s\"\n", name,
                actual);
        g_failures++;
    }
}

int main(void) {
    QwError error;

    qw_error_clear(&error);
    qw_registry_clear();
    CHECK(qw_registry_register(&test_writer, &error) == QW_STATUS_OK);
    CHECK(quirewise_pdf_register(&error) == QW_STATUS_OK);

    /* Real TeX interword glue: -333/1000 em becomes exactly one space. */
    check_text("tex_words.pdf", "Hello World");
    check_text("tex_tm.pdf", "Hello World");
    check_text("tex_scaled.pdf", "Scaled Words");
    check_text("tex_hscale.pdf", "Scaled Words");
    check_text("tex_sizes.pdf", "Tiny Words Big Words");
    check_text("tex_widths.pdf", "Hello World AV");

    /* Kerning and tight adjustments stay inside the word. */
    check_text("tex_kerning.pdf", "Kerning AV");
    check_text("kerned_text.pdf", "Kerning");
    /* A wide space glyph makes 0.333 em kerning, while 0.6 em is the space. */
    check_text("tex_wide_space.pdf", "AB A B");

    /* Explicit spaces, including a space glyph inside a TJ array, are not
     * doubled. */
    check_text("tex_explicit.pdf", "Hello World Already spaced One Two");

    /* Continuous CJK text stays continuous, even with a small TJ gap. */
    check_text("tex_cjk.pdf",
               "\xE4\xBD\xA0\xE5\xA5\xBD\xE4\xB8\x96");

    /* A line break inside a paragraph is whitespace; a paragraph gap is a
     * newline. */
    check_text("tex_lines.pdf", "First line Second line\nThird line");

    /* A column/tab-sized displacement on one baseline is not a word gap. */
    check_text("tex_large_gap.pdf", "Left\nRight");
    /* Embedded Type3 glyphs paint image blocks while the string is shown. */
    check_text("tex_type3.pdf", "Hello World");

    if (g_failures != 0) {
        fprintf(stderr, "pdf_tex_spacing_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("pdf_tex_spacing_test: ok\n");
    return 0;
}
