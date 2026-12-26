/* Exercise document flow through the installed writer and reader interfaces.
 * Coordinates below are calculated independently of the Layout library. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"

static int failures;
#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); \
    ++failures; } } while (0)

typedef struct Sample {
    QwDocumentBuilder *builder;
    QwSection *section;
} Sample;

static Sample sample(void) {
    QwError error;
    Sample s;
    qw_error_clear(&error);
    s.builder = qw_document_builder_create(&error);
    s.section = qw_builder_add_flow_section(s.builder);
    return s;
}

static QwRun *append(Sample s, QwBlock *block, const char *text) {
    QwRun *run = qw_block_add_run(block);
    run->text = qw_arena_strdup(qw_document_builder_arena(s.builder), text);
    return run;
}

static void numbered(Sample s, int first, int count) {
    char lines[1024];
    int i;
    size_t used = 0u;
    QwBlock *block = qw_flow_section_add_block(s.section, QW_BLOCK_PARAGRAPH);
    for (i = 0; i < count; ++i) {
        used += (size_t)snprintf(lines + used, sizeof(lines) - used,
                                 "%sR%03d", i ? "\n" : "", first + i);
    }
    append(s, block, lines);
}

static QwBuffer generate_view(Sample s, const char *profile, int expected,
                              int view, QwReport *report) {
    QwError error;
    QwBuffer out;
    QwSink sink;
    QwWriteOptions options;
    QwDocument *doc;
    int status;
    qw_error_clear(&error);
    doc = qw_document_builder_finish(s.builder, &error);
    CHECK(doc != NULL);
    qw_write_options_init(&options);
    options.profile = profile;
    options.view = view;
    qw_buffer_init(&out);
    CHECK(qw_sink_memory(&out, &sink) == QW_STATUS_OK);
    status = qw_write(doc, "pdf", &options, &sink, report);
    qw_sink_close(&sink);
    qw_document_free(doc);
    if (status != expected) {
        fprintf(stderr, "write %s: expected %d, got %d, bytes %zu\n",
                profile ? profile : "default", expected, status, out.size);
        ++failures;
    }
    CHECK(expected == QW_STATUS_OK ? out.size != 0u : out.size == 0u);
    return out;
}

static QwBuffer generate(Sample s, const char *profile, int expected) {
    return generate_view(s, profile, expected, QW_VIEW_FLOW, NULL);
}

static void check_pages(const QwBuffer *out, size_t expected) {
    QwSource src;
    QwReadOptions read;
    QwDocument *doc = NULL;
    const QwFixedView *fixed;
    if (!out->size) return;
    qw_read_options_init(&read);
    read.format_hint = "pdf";
    CHECK(qw_source_memory(out->data, out->size, &src) == QW_STATUS_OK);
    CHECK(qw_read(&src, &read, &doc, NULL) == QW_STATUS_OK);
    qw_source_close(&src);
    fixed = doc ? qw_document_fixed(doc) : NULL;
    CHECK(fixed && fixed->page_count == expected);
    qw_document_free(doc);
}

#ifdef QUIREWISE_PDF_USE_LAYOUT
/* The writer emits one plain content stream per page before the font data.
 * Check the actual text operators, independent of extraction heuristics. */
static size_t find(const QwBuffer *out, size_t from, const char *needle) {
    size_t i, n = strlen(needle);
    for (i = from; i < out->size && n <= out->size - i; ++i) {
        if (memcmp(out->data + i, needle, n) == 0) return i;
    }
    return out->size;
}

static size_t placed(const QwBuffer *out, size_t from, const char *text,
                     double x, double baseline) {
    char needle[128];
    size_t offset;
    snprintf(needle, sizeof(needle), "Tf %.2f %.2f Td (%s) Tj",
             x, baseline, text);
    offset = find(out, from, needle);
    if (offset == out->size) {
        fprintf(stderr, "missing %s after %zu\n", needle, from);
        ++failures;
    }
    return offset;
}

static void check_numbered(int initial, int tail, int first_right,
                           int first_next) {
    Sample s = sample();
    QwBuffer out;
    size_t cursor = 0u;
    int i;
    numbered(s, 0, initial);
    if (tail) numbered(s, initial, tail);
    out = generate(s, "pdf/flow-2col", QW_STATUS_OK);
    check_pages(&out, first_next < initial + tail ? 2u : 1u);
    for (i = 0; i < initial + tail && cursor < out.size; ++i) {
        int right = i >= first_right && i < first_next;
        int row = i >= first_next ? i - first_next : right ? i - first_right : i;
        char line[12];
        snprintf(line, sizeof(line), "R%03d", i);
        cursor = placed(&out, cursor, line, right ? 306.5 : 72.0,
                        770.0 - row * 14.85);
        if (i + 1 == first_next && first_next < initial + tail) {
            cursor = find(&out, cursor, "\nendstream\n");
            CHECK(cursor < out.size);
        }
    }
    qw_buffer_free(&out);
}

static void check_mixed(void) {
    Sample s = sample();
    QwBlock *block = qw_flow_section_add_block(s.section, QW_BLOCK_HEADING);
    QwBuffer out;
    size_t cursor;
    int i;
    block->heading_level = 1;
    append(s, block, "Title");
    numbered(s, 0, 88);
    block = qw_flow_section_add_block(s.section, QW_BLOCK_TABLE);
    CHECK(qw_block_init_table(block, 56u, 1u, 1) == QW_STATUS_OK);
    qw_table_cell(block, 0u, 0u)->text = "Header";
    for (i = 1; i < 56; ++i) {
        char label[16];
        snprintf(label, sizeof(label), "Cell%02d", i);
        qw_table_cell(block, (size_t)i, 0u)->text =
            qw_arena_strdup(qw_document_builder_arena(s.builder), label);
    }
    block = qw_flow_section_add_block(s.section, QW_BLOCK_PARAGRAPH);
    append(s, block, "Bold")->style.flags = QW_STYLE_BOLD;
    append(s, block, "\xE4\xB8\xAD");
    append(s, block, "After")->style.flags = QW_STYLE_ITALIC;
    out = generate(s, "pdf/flow-2col", QW_STATUS_OK);
    check_pages(&out, 3u);
    if (out.size) {
        /* A 22 pt heading costs 64.90 pt, leaving 42 lines per column.
         * The next page regains the full text height. */
        cursor = placed(&out, 0u, "Title", 72., 748.);
        cursor = placed(&out, cursor, "R000", 72., 705.1);
        cursor = placed(&out, cursor, "R042", 306.5, 705.1);
        cursor = find(&out, cursor, "\nendstream\n");
        cursor = placed(&out, cursor, "R084", 72., 770.);
        cursor = placed(&out, cursor, "R087", 72., 725.45);
        cursor = find(&out, cursor, "(Header) Tj");
        CHECK(cursor < out.size);
        for (i = 1; i < 56; ++i) {
            char label[24];
            snprintf(label, sizeof(label), "(Cell%02d) Tj", i);
            if (i == 37) {
                cursor = find(&out, cursor, "\nendstream\n");
                cursor = find(&out, cursor, "(Header) Tj");
                CHECK(cursor < out.size);
            }
            cursor = find(&out, cursor, label);
            CHECK(cursor < out.size);
        }
        cursor = find(&out, cursor, "(Bold) Tj");
        cursor = find(&out, cursor, "/F9 ");
        cursor = find(&out, cursor, "(After) Tj");
        CHECK(cursor < out.size);
    }
    qw_buffer_free(&out);
}

static void check_wide_fallback(void) {
    Sample s = sample();
    QwBuffer out, ref;
    QwReport *report = qw_report_create();
    size_t i;
    int warned = 0;
    const char *wide = "WWWWWWWWWWWWWWWWWWWWWWWWWWWWWW";
    append(s, qw_flow_section_add_block(s.section, QW_BLOCK_PARAGRAPH), wide);
    numbered(s, 0, 55);
    out = generate_view(s, "pdf/flow-2col", QW_STATUS_OK, QW_VIEW_FLOW, report);
    for (i = 0u; i < qw_report_warning_count(report); ++i) {
        const QwWarning *warning = qw_report_warning(report, i);
        if (warning && strcmp(warning->code, "pdf/column_overflow") == 0)
            ++warned;
    }
    CHECK(warned == 1);
    qw_report_destroy(report);
    s = sample();
    append(s, qw_flow_section_add_block(s.section, QW_BLOCK_PARAGRAPH), wide);
    numbered(s, 0, 55);
    ref = generate(s, NULL, QW_STATUS_OK);
    CHECK(out.size == ref.size && out.size &&
          memcmp(out.data, ref.data, out.size) == 0);
    qw_buffer_free(&out);
    qw_buffer_free(&ref);
}

static void check_view(void) {
    Sample s = sample();
    QwBuffer out;
    numbered(s, 0, 48);
    CHECK(qw_document_builder_set_raw_source(s.builder, "raw", 3u) == QW_STATUS_OK);
    out = generate_view(s, "pdf/flow-2col", QW_STATUS_OK, -1, NULL);
    check_pages(&out, 1u);
    qw_buffer_free(&out);
    s = sample();
    numbered(s, 0, 48);
    CHECK(qw_document_builder_set_raw_source(s.builder, "raw", 3u) == QW_STATUS_OK);
    out = generate_view(s, "pdf/flow-2col", QW_STATUS_ERR_UNSUPPORTED,
                        QW_VIEW_FIXED, NULL);
    qw_buffer_free(&out);
}

static void check_keep(void) {
    Sample s = sample();
    QwBlock *heading, *table;
    QwBuffer out;
    size_t cursor;
    /* 41 occupied rows leave 85.15 pt. A 64.90 pt heading can fit
     * alongside one line, yet the two-line minimum requires a new page. */
    numbered(s, 0, 41);
    heading = qw_flow_section_add_block(s.section, QW_BLOCK_HEADING);
    heading->heading_level = 1;
    append(s, heading, "Keep");
    numbered(s, 41, 2);
    out = generate(s, "pdf/flow-2col", QW_STATUS_OK);
    check_pages(&out, 2u);
    cursor = find(&out, 0u, "\nendstream\n");
    cursor = placed(&out, cursor, "Keep", 72., 748.);
    placed(&out, cursor, "R041", 72., 705.1);
    qw_buffer_free(&out);

    /* A full-width table follows the deepest row, even when the
     * right column ends higher. Never strand the header on page one. */
    s = sample();
    numbered(s, 0, 45);
    numbered(s, 45, 3);
    table = qw_flow_section_add_block(s.section, QW_BLOCK_TABLE);
    CHECK(qw_block_init_table(table, 2, 1, 1) == QW_STATUS_OK);
    qw_table_cell(table, 0, 0)->text = "Key";
    qw_table_cell(table, 1, 0)->text = "Value";
    out = generate(s, "pdf/flow-2col", QW_STATUS_OK);
    check_pages(&out, 2u);
    cursor = find(&out, 0u, "\nendstream\n");
    CHECK(find(&out, 0u, "(Key) Tj") > cursor);
    placed(&out, cursor, "Value", 76., 742.35);
    qw_buffer_free(&out);
}
#endif

int main(void) {
    QwError error;
    Sample s;
    QwBuffer out;
    qw_error_clear(&error);
    CHECK(quirewise_pdf_register(&error) == QW_STATUS_OK);
    s = sample();
    numbered(s, 0, 48);
    out = generate(s, NULL, QW_STATUS_OK);
    check_pages(&out, 2u);
    qw_buffer_free(&out);
#ifdef QUIREWISE_PDF_USE_LAYOUT
    check_numbered(48, 0, 46, 48);  /* two lines at the top */
    check_numbered(45, 3, 45, 48);  /* avoid one line at the bottom */
    check_numbered(95, 0, 47, 93);  /* widow across a page boundary */
    check_mixed();
    check_wide_fallback();
    check_view();
    check_keep();
#else
    s = sample();
    numbered(s, 0, 48);
    out = generate(s, "pdf/flow-2col", QW_STATUS_ERR_UNSUPPORTED);
    qw_buffer_free(&out);
#endif
    return failures == 0 ? 0 : 1;
}
