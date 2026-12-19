/* PDF writer round-trip test over a hand-built Flow document. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"
#include "quirewise/pdf/pdf.h"

#ifndef QW_PDF_PASSTHROUGH_FIXTURE
#  define QW_PDF_PASSTHROUGH_FIXTURE "minimal.pdf"
#endif

static int g_failures;

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            g_failures++;                                                       \
        }                                                                       \
    } while (0)

static const unsigned char qw_test_png[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
    0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
    0x08, 0x02, 0x00, 0x00, 0x00, 0x90, 0x77, 0x53, 0xde, 0x00, 0x00, 0x00,
    0x0c, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0xf8, 0xcf, 0xc0, 0x00,
    0x00, 0x03, 0x01, 0x01, 0x00, 0xc9, 0xfe, 0x92, 0xef, 0x00, 0x00, 0x00,
    0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82};

static QwRun *add_run(QwDocumentBuilder *builder, QwBlock *block,
                      const char *text) {
    QwRun *run = qw_block_add_run(block);
    if (run != NULL) {
        run->text = qw_arena_strdup(qw_document_builder_arena(builder), text);
    }
    return run;
}

static QwDocument *build_document(void) {
    QwError error;
    QwDocumentBuilder *builder;
    QwDocument *document;
    QwMetadata *metadata;
    QwSection *section;
    QwBlock *block;
    QwRun *run;
    QwImage image;

    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) {
        return NULL;
    }
    qw_document_builder_set_fingerprint(builder, "sha256:source",
                                        "sha256:options");
    qw_document_builder_set_source(builder, "pdf", 8192, "test.pdf");
    qw_document_builder_set_provenance(builder, "pdf", "1", "sha256:options",
                                       0.9, 1);
    metadata = qw_document_builder_metadata(builder);
    metadata->title = qw_arena_strdup(qw_document_builder_arena(builder),
                                      "PDF Writer");
    metadata->author = qw_arena_strdup(qw_document_builder_arena(builder),
                                       "Tester");
    metadata->subject = qw_arena_strdup(qw_document_builder_arena(builder),
                                        "PDF subject");

    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_HEADING);
    block->heading_level = 1;
    add_run(builder, block, "PDF Writer");

    block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
    add_run(builder, block, "Plain ");
    run = add_run(builder, block, "bold");
    run->style.flags = QW_STYLE_BOLD;
    add_run(builder, block, " ");
    run = add_run(builder, block, "italic");
    run->style.flags = QW_STYLE_ITALIC;
    add_run(builder, block, " ");
    run = add_run(builder, block, "link");
    run->href = qw_arena_strdup(qw_document_builder_arena(builder),
                                "https://quirewise.example/pdf");
    add_run(builder, block, " and more words to wrap across the page width.");
    add_run(builder, block, " 中文测试：合同、条款、签名。");

    block = qw_flow_section_add_block(section, QW_BLOCK_LIST);
    block->list.kind = QW_LIST_UNORDERED;
    block->list.level = 1;
    add_run(builder, block, "First item");

    block = qw_flow_section_add_block(section, QW_BLOCK_LIST);
    block->list.kind = QW_LIST_ORDERED;
    block->list.level = 1;
    block->list.ordinal = 1;
    add_run(builder, block, "First step");

    block = qw_flow_section_add_block(section, QW_BLOCK_TABLE);
    CHECK(qw_block_init_table(block, 2, 2, 1) == QW_STATUS_OK);
    qw_table_cell(block, 0, 0)->text =
        qw_arena_strdup(qw_document_builder_arena(builder), "Name");
    qw_table_cell(block, 0, 1)->text =
        qw_arena_strdup(qw_document_builder_arena(builder), "Value");
    qw_table_cell(block, 1, 0)->text =
        qw_arena_strdup(qw_document_builder_arena(builder), "System");
    qw_table_cell(block, 1, 1)->text =
        qw_arena_strdup(qw_document_builder_arena(builder), "Quirewise");

    block = qw_flow_section_add_block(section, QW_BLOCK_CODE);
    block->language =
        qw_arena_strdup(qw_document_builder_arena(builder), "c");
    add_run(builder, block, "int main(void);");

    block = qw_flow_section_add_block(section, QW_BLOCK_QUOTE);
    add_run(builder, block, "Quoted text.");

    block = qw_flow_section_add_block(section, QW_BLOCK_FIGURE);
    memset(&image, 0, sizeof(image));
    image.href = qw_arena_strdup(qw_document_builder_arena(builder),
                                 "media/image1.png");
    image.alt = qw_arena_strdup(qw_document_builder_arena(builder), "Picture");
    image.media_type =
        qw_arena_strdup(qw_document_builder_arena(builder), "image/png");
    image.data = qw_test_png;
    image.size = sizeof(qw_test_png);
    image.pixel_width = 1;
    image.pixel_height = 1;
    CHECK(qw_block_set_figure(block, &image, NULL) == QW_STATUS_OK);

    block = qw_flow_section_add_block(section, QW_BLOCK_PAGE_BREAK);
    block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
    add_run(builder, block, "After the break.");

    document = qw_document_builder_finish(builder, &error);
    return document;
}

static QwBuffer write_pdf(const QwDocument *document, int *status_out) {
    QwBuffer output;
    QwSink sink;
    QwWriteOptions options;
    int status;
    qw_buffer_init(&output);
    qw_write_options_init(&options);
    if (qw_sink_memory(&output, &sink) != QW_STATUS_OK) {
        status = QW_STATUS_ERR_IO;
    } else {
        status = qw_write(document, "pdf", &options, &sink, NULL);
        qw_sink_close(&sink);
    }
    if (status_out != NULL) {
        *status_out = status;
    }
    return output;
}

static QwDocument *read_pdf(const QwBuffer *input, int *status_out) {
    QwReadOptions options;
    QwSource source;
    QwDocument *document = NULL;
    int status;
    qw_read_options_init(&options);
    options.format_hint = "pdf";
    if (qw_source_memory(input->data, input->size, &source) != QW_STATUS_OK) {
        return NULL;
    }
    status = qw_read(&source, &options, &document, NULL);
    qw_source_close(&source);
    if (status_out != NULL) {
        *status_out = status;
    }
    return document;
}

static QwDocument *read_pdf_views(const QwBuffer *input, uint32_t view_hints,
                                  int *status_out) {
    QwReadOptions options;
    QwSource source;
    QwDocument *document = NULL;
    int status;
    qw_read_options_init(&options);
    options.format_hint = "pdf";
    options.view_hints = view_hints;
    if (qw_source_memory(input->data, input->size, &source) != QW_STATUS_OK) {
        return NULL;
    }
    status = qw_read(&source, &options, &document, NULL);
    qw_source_close(&source);
    if (status_out != NULL) {
        *status_out = status;
    }
    return document;
}

static int buffer_contains(const QwBuffer *buffer, const char *needle) {
    size_t needle_size = strlen(needle);
    size_t index;
    if (buffer == NULL || needle_size == 0u || buffer->size < needle_size) {
        return 0;
    }
    for (index = 0; index + needle_size <= buffer->size; index++) {
        if (memcmp(buffer->data + index, needle, needle_size) == 0) {
            return 1;
        }
    }
    return 0;
}

typedef struct QwTestTextOp {
    double x;
    double y;
    char text[512];
    size_t text_size;
} QwTestTextOp;

/* Collects the uncompressed `BT ... Td (...) Tj ET` operations the writer
 * emits. Test text deliberately avoids PDF string escapes and parentheses. */
static size_t collect_text_ops(const QwBuffer *pdf, QwTestTextOp *ops,
                               size_t capacity) {
    char *copy;
    const char *cursor;
    size_t count = 0;
    if (pdf == NULL || ops == NULL || capacity == 0) {
        return 0;
    }
    copy = (char *)malloc(pdf->size + 1u);
    if (copy == NULL) {
        return 0;
    }
    memcpy(copy, pdf->data, pdf->size);
    copy[pdf->size] = '\0';
    cursor = copy;
    while (count < capacity) {
        const char *bt = strstr(cursor, "BT /F");
        const char *tf;
        const char *td;
        const char *start;
        const char *close;
        double x;
        double y;
        size_t length;
        if (bt == NULL) {
            break;
        }
        tf = strstr(bt, "Tf ");
        td = tf != NULL ? strstr(tf, " Td (") : NULL;
        if (tf == NULL || td == NULL ||
            sscanf(tf + 3, "%lf %lf Td (", &x, &y) != 2) {
            cursor = bt + 5;
            continue;
        }
        start = td + 5;
        close = strstr(start, ") Tj ET");
        if (close == NULL) {
            break;
        }
        length = (size_t)(close - start);
        if (length >= sizeof(ops[count].text)) {
            length = sizeof(ops[count].text) - 1u;
        }
        memcpy(ops[count].text, start, length);
        ops[count].text[length] = '\0';
        ops[count].text_size = length;
        ops[count].x = x;
        ops[count].y = y;
        count++;
        cursor = close + 7;
    }
    free(copy);
    return count;
}

static int is_bullet_op(const QwTestTextOp *op) {
    return op->text_size == 1u && (unsigned char)op->text[0] == 0x95u;
}

static int collect_fixed_text(const QwFixedView *fixed, char *buffer,
                              size_t capacity) {
    size_t used = 0;
    size_t p;
    buffer[0] = '\0';
    for (p = 0; p < fixed->page_count; p++) {
        const QwFixedPage *page = &fixed->pages[p];
        size_t b;
        for (b = 0; b < page->block_count; b++) {
            const QwFixedBlock *block = &page->blocks[b];
            size_t r;
            for (r = 0; r < block->text_run_count; r++) {
                const char *text = block->text_runs[r].text;
                size_t length = text != NULL ? strlen(text) : 0;
                if (used + length + 2u >= capacity) {
                    return 0;
                }
                if (length > 0) {
                    memcpy(buffer + used, text, length);
                    used += length;
                }
            }
            if (used + 2u < capacity) {
                buffer[used++] = ' ';
                buffer[used] = '\0';
            }
        }
    }
    /* Collapse whitespace runs so word wrapping does not affect the asserts. */
    {
        size_t read_index = 0;
        size_t write_index = 0;
        int pending_space = 0;
        while (read_index < used) {
            unsigned char c = (unsigned char)buffer[read_index++];
            if (c == ' ' || c == '\n' || c == '\r' || c == '\t') {
                pending_space = write_index > 0;
                continue;
            }
            if (pending_space) {
                buffer[write_index++] = ' ';
                pending_space = 0;
            }
            buffer[write_index++] = (char)c;
        }
        buffer[write_index] = '\0';
    }
    return 1;
}

static void check_roundtrip(const QwDocument *original) {
    QwBuffer first;
    QwBuffer second;
    QwDocument *parsed;
    int status = 0;
    const QwFixedView *fixed;
    char text[8192];
    first = write_pdf(original, &status);
    CHECK(status == QW_STATUS_OK);
    CHECK(first.size > 0);
    CHECK(memcmp(first.data, "%PDF-", 5) == 0);
    second = write_pdf(original, &status);
    CHECK(status == QW_STATUS_OK);
    CHECK(first.size == second.size);
    CHECK(first.size == 0 || memcmp(first.data, second.data, first.size) == 0);
    CHECK(buffer_contains(&first, "/F9 "));
    CHECK(buffer_contains(&first, "/Identity-H"));
    CHECK(buffer_contains(&first, "/FontFile2"));
    CHECK(buffer_contains(&first, "/Subtype /TrueType"));
    CHECK(buffer_contains(&first, "/NotoSans"));
    CHECK(buffer_contains(&first, "/NotoSansSC"));
    CHECK(first.size < 200000u); /* subset Latin and CJK faces */
    CHECK(buffer_contains(&first, "/Subtype /Image"));
    CHECK(buffer_contains(&first, "/DeviceRGB"));
    CHECK(buffer_contains(&first, "/Im1 Do"));

    parsed = read_pdf(&first, &status);
    CHECK(status == QW_STATUS_OK);
    CHECK(parsed != NULL);
    if (parsed != NULL) {
        fixed = qw_document_fixed(parsed);
        CHECK(fixed != NULL && fixed->page_count >= 2);
        if (fixed != NULL && collect_fixed_text(fixed, text, sizeof(text))) {
            CHECK(strstr(text, "PDF Writer") != NULL);
            CHECK(strstr(text, "Plain") != NULL);
            CHECK(strstr(text, "bold") != NULL);
            CHECK(strstr(text, "italic") != NULL);
            CHECK(strstr(text, "First item") != NULL);
            CHECK(strstr(text, "First step") != NULL);
            CHECK(strstr(text, "Name") != NULL);
            CHECK(strstr(text, "Quirewise") != NULL);
            CHECK(strstr(text, "int main(void);") != NULL);
            CHECK(strstr(text, "Quoted text.") != NULL);
            /* Embedded images have no text run; the image XObject is checked
             * in the serialized PDF instead. */
            CHECK(strstr(text, "After the break.") != NULL);
        }
        {
            const QwMetadata *metadata = qw_document_metadata(parsed);
            CHECK(metadata->title != NULL &&
                  strcmp(metadata->title, "PDF Writer") == 0);
            CHECK(metadata->author != NULL &&
                  strcmp(metadata->author, "Tester") == 0);
            CHECK(metadata->subject != NULL &&
                  strcmp(metadata->subject, "PDF subject") == 0);
            CHECK(metadata->creator != NULL &&
                  strcmp(metadata->creator, "Quirewise") == 0);
        }
        qw_document_free(parsed);
    }
    qw_buffer_free(&first);
    qw_buffer_free(&second);
}

static void check_passthrough(void) {
    QwReadOptions read_options;
    QwSource source;
    QwSource file_source;
    QwBuffer source_bytes;
    QwBuffer written;
    QwSink sink;
    QwWriteOptions write_options;
    QwError error;
    QwDocument *document = NULL;
    int status;

    qw_error_clear(&error);
    qw_read_options_init(&read_options);
    read_options.format_hint = "pdf";
    CHECK(qw_source_file(QW_PDF_PASSTHROUGH_FIXTURE, &source, &error) ==
          QW_STATUS_OK);
    CHECK(qw_read(&source, &read_options, &document, NULL) == QW_STATUS_OK);
    qw_source_close(&source);
    CHECK(document != NULL);
    if (document == NULL) {
        return;
    }
    qw_buffer_init(&source_bytes);
    qw_error_clear(&error);
    CHECK(qw_source_file(QW_PDF_PASSTHROUGH_FIXTURE, &file_source, &error) ==
          QW_STATUS_OK);
    CHECK(qw_source_read_all(&file_source, &source_bytes, NULL, &error) ==
          QW_STATUS_OK);
    qw_source_close(&file_source);
    qw_buffer_init(&written);
    qw_write_options_init(&write_options);
    CHECK(qw_sink_memory(&written, &sink) == QW_STATUS_OK);
    status = qw_write(document, "pdf", &write_options, &sink, NULL);
    qw_sink_close(&sink);
    CHECK(status == QW_STATUS_OK);
    CHECK(written.size == source_bytes.size);
    CHECK(written.size == 0u ||
          memcmp(written.data, source_bytes.data, written.size) == 0);
    qw_buffer_free(&written);
    qw_buffer_free(&source_bytes);
    qw_document_free(document);
}

/*
 * An explicit PDF/A profile must never hand back the input bytes unchanged.
 * The raw-source compatibility path keeps working without a profile, and the
 * Flow writer still generates a real PDF/A when the caller asks for it.
 */
static void check_passthrough_profiles(void) {
    const char *profiles[] = {"pdf/a-1b", "pdf/a-2b", "pdf/a-3b"};
    QwReadOptions read_options;
    QwSource source;
    QwSource file_source;
    QwBuffer source_bytes;
    QwDocument *document = NULL;
    QwError error;
    size_t index;
    int status;

    qw_error_clear(&error);
    qw_read_options_init(&read_options);
    read_options.format_hint = "pdf";
    read_options.view_hints =
        QW_VIEW_MASK(QW_VIEW_FIXED) | QW_VIEW_MASK(QW_VIEW_FLOW);
    CHECK(qw_source_file(QW_PDF_PASSTHROUGH_FIXTURE, &source, &error) ==
          QW_STATUS_OK);
    CHECK(qw_read(&source, &read_options, &document, NULL) == QW_STATUS_OK);
    qw_source_close(&source);
    CHECK(document != NULL);
    if (document == NULL) {
        return;
    }
    qw_buffer_init(&source_bytes);
    qw_error_clear(&error);
    CHECK(qw_source_file(QW_PDF_PASSTHROUGH_FIXTURE, &file_source, &error) ==
          QW_STATUS_OK);
    CHECK(qw_source_read_all(&file_source, &source_bytes, NULL, &error) ==
          QW_STATUS_OK);
    qw_source_close(&file_source);
    for (index = 0; index < 3u; index++) {
        QwBuffer output;
        QwSink sink;
        QwReport *report = qw_report_create();
        QwWriteOptions options;
        const QwError *error_out;
        qw_buffer_init(&output);
        qw_write_options_init(&options);
        options.profile = profiles[index];
        options.view = -1; /* the CLI's default: raw/Fixed passthrough path */
        CHECK(report != NULL);
        CHECK(qw_sink_memory(&output, &sink) == QW_STATUS_OK);
        status = qw_write(document, "pdf", &options, &sink, report);
        qw_sink_close(&sink);
        CHECK(status == QW_STATUS_ERR_UNSUPPORTED);
        CHECK(output.size == 0u);
        error_out = qw_report_error(report);
        CHECK(error_out != NULL);
        if (error_out != NULL) {
            CHECK(error_out->status == QW_STATUS_ERR_UNSUPPORTED);
            CHECK(strcmp(error_out->code,
                         "pdf/pdfa_passthrough_unsupported") == 0);
            CHECK(strstr(error_out->message, "PDF/A") != NULL);
        }
        qw_report_destroy(report);
        qw_buffer_free(&output);
    }
    /* The explicit Fixed view takes the same raw passthrough predicate. */
    {
        QwBuffer output;
        QwSink sink;
        QwReport *report = qw_report_create();
        QwWriteOptions options;
        qw_buffer_init(&output);
        qw_write_options_init(&options);
        options.profile = "pdf/a-2b";
        options.view = QW_VIEW_FIXED;
        CHECK(qw_sink_memory(&output, &sink) == QW_STATUS_OK);
        status = qw_write(document, "pdf", &options, &sink, report);
        qw_sink_close(&sink);
        CHECK(status == QW_STATUS_ERR_UNSUPPORTED);
        CHECK(output.size == 0u);
        qw_report_destroy(report);
        qw_buffer_free(&output);
    }
    /* Default passthrough stays byte-identical, with and without an explicit
     * Fixed view. */
    {
        QwBuffer output;
        QwSink sink;
        QwWriteOptions options;
        qw_buffer_init(&output);
        qw_write_options_init(&options);
        options.view = QW_VIEW_FIXED;
        CHECK(qw_sink_memory(&output, &sink) == QW_STATUS_OK);
        status = qw_write(document, "pdf", &options, &sink, NULL);
        qw_sink_close(&sink);
        CHECK(status == QW_STATUS_OK);
        CHECK(output.size == source_bytes.size);
        CHECK(output.size == 0u ||
              memcmp(output.data, source_bytes.data, output.size) == 0);
        qw_buffer_free(&output);
    }
    /* Flow PDF/A generation is not gated by the raw passthrough guard. */
    {
        QwBuffer output;
        QwSink sink;
        QwReport *report = qw_report_create();
        QwWriteOptions options;
        qw_buffer_init(&output);
        qw_write_options_init(&options);
        options.profile = "pdf/a-2b";
        options.view = QW_VIEW_FLOW;
        CHECK(qw_sink_memory(&output, &sink) == QW_STATUS_OK);
        status = qw_write(document, "pdf", &options, &sink, report);
        qw_sink_close(&sink);
        CHECK(status == QW_STATUS_OK);
        CHECK(output.size > 0u);
        CHECK(output.size != source_bytes.size ||
              memcmp(output.data, source_bytes.data, output.size) != 0);
        CHECK(buffer_contains(&output, "/OutputIntents"));
        CHECK(buffer_contains(&output, "/Metadata"));
        CHECK(buffer_contains(&output, "/FontFile2"));
        qw_report_destroy(report);
        qw_buffer_free(&output);
    }
    qw_buffer_free(&source_bytes);
    qw_document_free(document);
}

static QwDocument *build_list_document(void) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) {
        return NULL;
    }
    qw_document_builder_set_fingerprint(builder, "sha256:source",
                                        "sha256:options");
    qw_document_builder_set_source(builder, "md", 64, "list.md");
    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_LIST);
    block->list.kind = QW_LIST_UNORDERED;
    block->list.level = 1;
    add_run(builder, block,
            "Alpha beta gamma delta epsilon zeta eta theta iota kappa "
            "lambda mu nu xi omicron pi rho sigma tau upsilon phi chi psi "
            "omega alpha beta gamma delta epsilon zeta eta theta iota kappa "
            "lambda mu nu xi omicron pi rho sigma tau upsilon phi chi psi "
            "omega");
    block = qw_flow_section_add_block(section, QW_BLOCK_LIST);
    block->list.kind = QW_LIST_UNORDERED;
    block->list.level = 1;
    add_run(builder, block, "Second item");
    return qw_document_builder_finish(builder, &error);
}

/*
 * Marker and body share the first body baseline; the body starts at the
 * hanging indent on every line (including the first one), and the second
 * item is below the first. Regression for the pre-M2 state where the body
 * reused a stale paragraph cursor (x=72 on the first line) and the marker
 * was drawn 11pt below the body baseline.
 */
static void check_list_geometry(void) {
    QwDocument *document = build_list_document();
    QwBuffer output;
    QwTestTextOp ops[128];
    size_t op_count;
    size_t index;
    size_t line_count = 0;
    size_t bullet_lines = 0;
    double item1_y = 0.0;
    double item2_y = 0.0;
    int saw_second_item = 0;
    int status = 0;
    CHECK(document != NULL);
    if (document == NULL) {
        return;
    }
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK);
    op_count = collect_text_ops(&output, ops, sizeof(ops) / sizeof(ops[0]));
    CHECK(op_count > 4u);
    /* The writer emits one BT/Tj operation per word; group operations that
     * share a baseline into lines and inspect each line's left and body
     * starts. */
    index = 0;
    while (index < op_count) {
        size_t end = index;
        size_t bullets = 0;
        size_t body_count = 0;
        double min_body_x = 100000.0;
        char body_text[1024];
        size_t body_used = 0;
        body_text[0] = '\0';
        while (end < op_count &&
               ops[end].y > ops[index].y - 0.005 &&
               ops[end].y < ops[index].y + 0.005) {
            if (is_bullet_op(&ops[end])) {
                bullets++;
                CHECK(ops[end].x == 72.0);
            } else if (ops[end].text_size == 1u &&
                       ops[end].text[0] == ' ') {
                /* Explicit inter-word spacing uses its own text operation. */
            } else {
                size_t length = ops[end].text_size;
                CHECK(ops[end].x >= 88.0);
                if (ops[end].x < min_body_x) {
                    min_body_x = ops[end].x;
                }
                if (body_used + length + 2u < sizeof(body_text)) {
                    if (body_used > 0u) {
                        body_text[body_used++] = ' ';
                    }
                    memcpy(body_text + body_used, ops[end].text, length);
                    body_used += length;
                    body_text[body_used] = '\0';
                }
                body_count++;
            }
            end++;
        }
        CHECK(body_count > 0u);
        CHECK(min_body_x == 88.0);
        if (bullets > 0u) {
            CHECK(bullets == 1u);
            CHECK(is_bullet_op(&ops[index]));
            if (bullet_lines == 0u) {
                CHECK(strncmp(body_text, "Alpha", 5u) == 0);
                item1_y = ops[index].y;
            } else if (bullet_lines == 1u) {
                CHECK(strcmp(body_text, "Second item") == 0);
                item2_y = ops[index].y;
                saw_second_item = 1;
            } else {
                CHECK(0);
            }
            bullet_lines++;
        } else {
            /* Only the wrapped continuation lines of the first item may
             * exist without a marker. */
            CHECK(bullet_lines == 1u);
            CHECK(!saw_second_item);
        }
        line_count++;
        index = end;
    }
    CHECK(bullet_lines == 2u);
    CHECK(line_count >= 3u); /* first item wraps, second item follows */
    CHECK(saw_second_item);
    CHECK(item1_y > item2_y);
    qw_buffer_free(&output);
    qw_document_free(document);
}

static QwDocument *build_pdfa_document(const char *text) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) {
        return NULL;
    }
    qw_document_builder_set_fingerprint(builder, "sha256:source",
                                        "sha256:options");
    qw_document_builder_set_source(builder, "txt", 16, "font.txt");
    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
    add_run(builder, block, text);
    return qw_document_builder_finish(builder, &error);
}

static void check_pdfa(void) {
    const char *texts[] = {"Hello embedded font", "中文测试：合同、条款、签名。"};
    size_t text_index;
    for (text_index = 0; text_index < 2u; text_index++) {
    QwDocument *document = build_pdfa_document(texts[text_index]);
    QwBuffer output;
    QwSink sink;
    QwWriteOptions options;
    int status;
    CHECK(document != NULL);
    if (document == NULL) {
        return;
    }
    qw_buffer_init(&output);
    qw_write_options_init(&options);
    options.profile = "pdf/a-2b";
    CHECK(qw_sink_memory(&output, &sink) == QW_STATUS_OK);
    status = qw_write(document, "pdf", &options, &sink, NULL);
    qw_sink_close(&sink);
    CHECK(status == QW_STATUS_OK);
    CHECK(buffer_contains(&output, "/OutputIntents"));
    CHECK(buffer_contains(&output, "/Metadata"));
    CHECK(buffer_contains(&output, "/FontFile2"));
    CHECK(buffer_contains(&output, "/ToUnicode"));
    CHECK(!buffer_contains(&output, "/F1 "));
    qw_buffer_free(&output);
    qw_document_free(document);
    }
}

static const uint8_t alpha64[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
    0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
    0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4, 0x89, 0x00, 0x00, 0x00,
    0x0d, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0x10, 0x54, 0x32, 0x76,
    0x00, 0x00, 0x01, 0x55, 0x00, 0xa7, 0xd8, 0xda, 0x43, 0x41, 0x00, 0x00,
    0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
};
static const uint8_t alpha128[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
    0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
    0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4, 0x89, 0x00, 0x00, 0x00,
    0x0d, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0x10, 0x54, 0x32, 0x6e,
    0x00, 0x00, 0x01, 0x95, 0x00, 0xe7, 0x6b, 0x98, 0x46, 0x38, 0x00, 0x00,
    0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
};
static const uint8_t alpha255[] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
    0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
    0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4, 0x89, 0x00, 0x00, 0x00,
    0x0d, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0x10, 0x54, 0x32, 0xfe,
    0x0f, 0x00, 0x02, 0x14, 0x01, 0x66, 0x04, 0xe0, 0xde, 0x7f, 0x00, 0x00,
    0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
};

/* Identical colour with two distinct alpha planes must not be deduplicated.
 * A duplicate shares its image and a fully opaque pixel needs no mask. */
static void check_soft_masks(void) {
    const uint8_t *sources[] = {alpha64, alpha128, alpha64, alpha255};
    size_t sizes[] = {sizeof(alpha64), sizeof(alpha128), sizeof(alpha64),
                      sizeof(alpha255)};
    QwError error;
    QwDocumentBuilder *builder;
    QwDocument *doc;
    QwSection *section;
    QwBuffer output;
    QwImage image = {0};
    size_t i, count = 0;
    int status;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    CHECK(builder != NULL);
    if (!builder) return;
    qw_document_builder_set_source(builder, "txt", 16, "alpha.txt");
    section = qw_builder_add_flow_section(builder);
    image.media_type = "image/png";
    image.pixel_width = image.pixel_height = 1;
    for (i = 0; i < 4; ++i) {
        QwBlock *block = qw_flow_section_add_block(section, QW_BLOCK_FIGURE);
        image.data = sources[i];
        image.size = sizes[i];
        CHECK(qw_block_set_figure(block, &image, NULL) == QW_STATUS_OK);
    }
    doc = qw_document_builder_finish(builder, &error);
    CHECK(doc != NULL);
    if (!doc) return;
    output = write_pdf(doc, &status);
    CHECK(status == QW_STATUS_OK);
    for (i = 0; i + 7 <= output.size; ++i) {
        if (memcmp(output.data + i, "/SMask ", 7) == 0) ++count;
    }
    CHECK(count == 2);
    CHECK(buffer_contains(&output, "/DeviceGray /Length 1 >>\nstream\n\x40\n"));
    CHECK(buffer_contains(&output, "/DeviceGray /Length 1 >>\nstream\n\x80\n"));
    CHECK(buffer_contains(&output, "stream\n\x11\x22\x33\nendstream"));
    qw_buffer_free(&output);
    qw_document_free(doc);
}

int main(void) {
    QwError error;
    QwDocument *document;

    qw_error_clear(&error);
    CHECK(quirewise_pdf_register(&error) == QW_STATUS_OK);
    check_passthrough();
    check_passthrough_profiles();
    document = build_document();
    CHECK(document != NULL);
    if (document != NULL) {
        check_roundtrip(document);
        qw_document_free(document);
    }
    check_list_geometry();
    check_pdfa();
    check_soft_masks();
    if (g_failures != 0) {
        fprintf(stderr, "%d pdf writer check(s) failed\n", g_failures);
        return 1;
    }
    printf("quirewise_pdf_write: all checks passed\n");
    return 0;
}
