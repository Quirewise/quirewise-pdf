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

static const unsigned char qw_test_bmp[] = {
    0x42, 0x4d, 0x46, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x36,
    0x00, 0x00, 0x00, 0x28, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00,
    0x02, 0x00, 0x00, 0x00, 0x01, 0x00, 0x18, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x99,
    0x88, 0x77, 0xcc, 0xbb, 0xaa, 0x00, 0x00, 0x33, 0x22, 0x11, 0x66,
    0x55, 0x44, 0x00, 0x00};

static const unsigned char qw_test_bmp_rgb[] = {
    0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
    0x88, 0x99, 0xaa, 0xbb, 0xcc};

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

static int buffer_contains_bytes(const QwBuffer *buffer, const uint8_t *needle,
                                 size_t needle_size) {
    size_t index;
    if (buffer == NULL || needle == NULL || needle_size == 0u ||
        buffer->size < needle_size)
        return 0;
    for (index = 0u; index + needle_size <= buffer->size; index++) {
        if (memcmp(buffer->data + index, needle, needle_size) == 0)
            return 1;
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

/* Counts non-overlapping occurrences of `needle` in the produced PDF bytes;
 * used for the writer's vector rule commands, which collect_text_ops skips. */
static int count_pdf_needle(const QwBuffer *pdf, const char *needle) {
    size_t length = strlen(needle);
    size_t i;
    int count = 0;
    if (length == 0u || pdf == NULL || pdf->size < length) return 0;
    for (i = 0u; i + length <= pdf->size; ++i) {
        if (memcmp(pdf->data + i, needle, length) == 0) {
            count++;
            i += length - 1u;
        }
    }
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
    CHECK(buffer_contains(&first, "/Type /Outlines"));
    CHECK(buffer_contains(&first, "/Title (PDF Writer)"));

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

static QwDocument *build_overflow_document(void) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    size_t i;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) {
        return NULL;
    }
    qw_document_builder_set_fingerprint(builder, "sha256:overflow",
                                        "sha256:overflow");
    qw_document_builder_set_source(builder, "md", 4096, "overflow.md");
    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
    for (i = 0u; i < 140u; ++i) {
        add_run(builder, block,
                "Alpha beta gamma delta epsilon zeta eta theta iota kappa "
                "lambda mu ");
    }
    block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
    add_run(builder, block, "Tail paragraph after the overflow.");
    return qw_document_builder_finish(builder, &error);
}

/*
 * A paragraph longer than one page must continue on the next page at a line
 * boundary instead of running below the bottom margin. Before the fix the
 * page check used the paragraph's start y for every word, so no line of a
 * long paragraph ever triggered a page and baselines went below 72 pt.
 */
static void check_long_paragraph_pagination(void) {
    QwDocument *document = build_overflow_document();
    QwBuffer output;
    QwTestTextOp *ops;
    const size_t capacity = 8192u;
    size_t op_count;
    size_t i;
    int status = 0;
    int multi_page = 0;
    double min_y = 100000.0;
    CHECK(document != NULL);
    if (document == NULL) {
        return;
    }
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(capacity * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        op_count = collect_text_ops(&output, ops, capacity);
        CHECK(op_count > 1000u);
        for (i = 0u; i < op_count; ++i) {
            if (ops[i].y < min_y) {
                min_y = ops[i].y;
            }
        }
        CHECK(min_y >= 72.0 - 0.01);
        {
            char needle[16];
            size_t pages;
            for (pages = 2u; pages <= 9u; ++pages) {
                (void)snprintf(needle, sizeof(needle), "/Count %lu",
                               (unsigned long)pages);
                if (buffer_contains(&output, needle)) {
                    multi_page = 1;
                    break;
                }
            }
        }
        CHECK(multi_page == 1);
        free(ops);
    }
    qw_buffer_free(&output);
    qw_document_free(document);
}

static QwDocument *build_wrapped_table_document(void) {
    static const char sentence[] =
        "A long table cell sentence with several words that must wrap onto "
        "more than one line inside the column width.";
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) return NULL;
    qw_document_builder_set_fingerprint(builder, "sha256:table-wrap",
                                        "sha256:table-wrap");
    qw_document_builder_set_source(builder, "md", 2048, "table-wrap.md");
    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_TABLE);
    if (qw_block_init_table(block, 2u, 2u, 1u) != QW_STATUS_OK) {
        return NULL;
    }
    qw_table_cell(block, 0u, 0u)->text =
        qw_arena_strdup(qw_document_builder_arena(builder), "Name");
    qw_table_cell(block, 0u, 1u)->text =
        qw_arena_strdup(qw_document_builder_arena(builder), "Description");
    qw_table_cell(block, 1u, 0u)->text =
        qw_arena_strdup(qw_document_builder_arena(builder), "Row");
    qw_table_cell(block, 1u, 1u)->text =
        qw_arena_strdup(qw_document_builder_arena(builder), sentence);
    return qw_document_builder_finish(builder, &error);
}

/*
 * A table cell whose text is wider than its column must wrap inside the
 * column (the row height already reserved wrapped lines); before the fix the
 * whole cell string was drawn as one operation and ran into the next column.
 * Column 1 of the 2-column A4 table starts at x = 72 + (451/2) + 4 = 301.5.
 */
static void check_table_cell_wrapping(void) {
    QwDocument *document = build_wrapped_table_document();
    QwBuffer output;
    QwTestTextOp *ops;
    size_t op_count;
    size_t i;
    int status = 0;
    int saw_name = 0, saw_description = 0, saw_row = 0;
    int word_ops = 0;
    double ys[64];
    size_t y_count = 0u;
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(256u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        op_count = collect_text_ops(&output, ops, 256u);
        for (i = 0u; i < op_count; ++i) {
            if (strcmp(ops[i].text, "Name") == 0) saw_name = 1;
            if (strcmp(ops[i].text, "Description") == 0) saw_description = 1;
            if (strcmp(ops[i].text, "Row") == 0) saw_row = 1;
            /* Word operations of the wrapped data-row cell in column 1:
             * everything right of x=301 on the data row baseline range. */
            if (ops[i].x >= 301.0 && ops[i].y < 750.0) {
                size_t k;
                int seen = 0;
                word_ops++;
                for (k = 0u; k < y_count; ++k) {
                    if (ops[i].y == ys[k]) seen = 1;
                }
                if (!seen && y_count < sizeof(ys) / sizeof(ys[0])) {
                    ys[y_count++] = ops[i].y;
                }
            }
        }
        CHECK(saw_name == 1 && saw_description == 1 && saw_row == 1);
        CHECK(word_ops >= 6);
        CHECK(y_count >= 2u);
        CHECK(y_count <= 10u);
        free(ops);
    }
    qw_buffer_free(&output);
    qw_document_free(document);
}

static QwDocument *build_long_table_document(int with_header,
                                             size_t data_rows) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    char buffer[32];
    size_t row;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) return NULL;
    qw_document_builder_set_fingerprint(builder, "sha256:long-table",
                                        "sha256:long-table");
    qw_document_builder_set_source(builder, "md", 8192, "long-table.md");
    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_TABLE);
    if (qw_block_init_table(block, data_rows + 1u, 2u, with_header) !=
        QW_STATUS_OK) {
        return NULL;
    }
    qw_table_cell(block, 0u, 0u)->text =
        qw_arena_strdup(qw_document_builder_arena(builder), "ColA");
    qw_table_cell(block, 0u, 1u)->text =
        qw_arena_strdup(qw_document_builder_arena(builder), "ColB");
    for (row = 1u; row <= data_rows; ++row) {
        snprintf(buffer, sizeof(buffer), "r%lu", (unsigned long)row);
        qw_table_cell(block, row, 0u)->text =
            qw_arena_strdup(qw_document_builder_arena(builder), buffer);
        snprintf(buffer, sizeof(buffer), "v%lu", (unsigned long)row);
        qw_table_cell(block, row, 1u)->text =
            qw_arena_strdup(qw_document_builder_arena(builder), buffer);
    }
    return qw_document_builder_finish(builder, &error);
}

/*
 * A table that declares a header (qw_block_init_table(..., has_header=1))
 * repeats row 0 at the top of every continuation page. Before the fix only
 * the page break existed and the header was never drawn again.
 */
/*
 * One table row whose wrapped cell text needs far more lines than fit on a
 * page (500 copies of a 12-character word at 9.5 pt in a single 451 pt
 * column = about 70 wrapped lines, ~900 pt tall). The old table loop drew
 * such a row in one go below the bottom margin; the new slice loop must
 * keep every word inside [72, 770] PDF y, split the row right away when at
 * least two lines fit below the header row on page one (52 of 84 lines),
 * repeat the header above the continuation slice on page two (two Head ops:
 * row 0 on page one and the repeated header on page two) and wrap the
 * remaining 32 lines there in the same row.
 */
static QwDocument *build_tall_row_document(size_t words) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    char *text;
    size_t i;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) return NULL;
    qw_document_builder_set_fingerprint(builder, "sha256:tall-row",
                                        "sha256:tall-row");
    qw_document_builder_set_source(builder, "md", 8192, "tall-row.md");
    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_TABLE);
    if (qw_block_init_table(block, 2u, 1u, 1) != QW_STATUS_OK) return NULL;
    qw_table_cell(block, 0u, 0u)->text =
        qw_arena_strdup(qw_document_builder_arena(builder), "Head");
    text = (char *)malloc(words * 13u + 1u);
    if (text == NULL) return NULL;
    for (i = 0u; i < words; ++i) {
        memcpy(text + i * 13u, "wrappingword", 12u);
        text[i * 13u + 12u] = ' ';
    }
    text[words * 13u] = '\0';
    qw_table_cell(block, 1u, 0u)->text =
        qw_arena_strdup(qw_document_builder_arena(builder), text);
    free(text);
    return qw_document_builder_finish(builder, &error);
}

static void check_table_tall_row_splits(void) {
    QwDocument *document = build_tall_row_document(500u);
    QwBuffer output;
    QwTestTextOp *ops;
    size_t i;
    int status = 0;
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(2048u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        size_t op_count = collect_text_ops(&output, ops, 2048u);
        size_t words = 0u;
        size_t heads = 0u;
        size_t jumps = 0u;
        double previous_word_y = 842.0;
        double last_head_y = 0.0;
        size_t heads_with_word_below = 0u;
        int inside = 1;
        int after_head = 0;
        for (i = 0u; i < op_count; ++i) {
            if (strcmp(ops[i].text, "Head") == 0) {
                heads++;
                if (heads >= 2u) {
                    last_head_y = ops[i].y;
                    after_head = 1;
                }
            } else if (strcmp(ops[i].text, "wrappingword") == 0) {
                words++;
                if (ops[i].y < 72.0 - 1e-6 || ops[i].y > 770.0 + 1e-6) {
                    inside = 0;
                }
                if (ops[i].y > previous_word_y + 100.0) jumps++;
                previous_word_y = ops[i].y;
                if (after_head) {
                    if (ops[i].y < last_head_y) heads_with_word_below++;
                    after_head = 0;
                }
            }
        }
        CHECK(words == 500u);
        CHECK(inside == 1);
        CHECK(jumps >= 1u);
        CHECK(heads == 2u);
        CHECK(last_head_y > 700.0 && heads_with_word_below == 1u);
        free(ops);
    }
    qw_buffer_free(&output);
    qw_document_free(document);
}

/*
 * Partial row split. 30 one-line paragraphs (30*18.85) and a 6-line code
 * block (6*11.25+4) put the table at y = 72 + 565.5 + 71.5 = 709.0, leaving
 * 61 pt on the page. A single row of 58 "wrappingword" words is 10 wrapped
 * lines tall (10*12.825+4 = 132.25), which fits a fresh page but not the 61
 * pt left: 4 lines fit here (4*12.825+4 = 55.3 <= 61) and 6 lines remain
 * (>=2), so the row splits: 24 words on page one, 34 words on page two.
 */
static QwDocument *build_partial_row_document(void) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    char *text;
    size_t i;
    size_t words = 58u;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) return NULL;
    qw_document_builder_set_fingerprint(builder, "sha256:partial-row",
                                        "sha256:partial-row");
    qw_document_builder_set_source(builder, "md", 8192, "partial-row.md");
    section = qw_builder_add_flow_section(builder);
    for (i = 0u; i < 30u; ++i) {
        block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
        add_run(builder, block, "filler");
    }
    block = qw_flow_section_add_block(section, QW_BLOCK_CODE);
    add_run(builder, block, "x\nx\nx\nx\nx\nx");
    block = qw_flow_section_add_block(section, QW_BLOCK_TABLE);
    if (qw_block_init_table(block, 1u, 1u, 0) != QW_STATUS_OK) return NULL;
    text = (char *)malloc(words * 13u + 1u);
    if (text == NULL) return NULL;
    for (i = 0u; i < words; ++i) {
        memcpy(text + i * 13u, "wrappingword", 12u);
        text[i * 13u + 12u] = ' ';
    }
    text[words * 13u] = '\0';
    qw_table_cell(block, 0u, 0u)->text =
        qw_arena_strdup(qw_document_builder_arena(builder), text);
    free(text);
    return qw_document_builder_finish(builder, &error);
}

static void check_table_row_split_partial(void) {
    QwDocument *document = build_partial_row_document();
    QwBuffer output;
    QwTestTextOp *ops;
    size_t i;
    int status = 0;
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(1024u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        size_t op_count = collect_text_ops(&output, ops, 1024u);
        size_t words = 0u;
        size_t low = 0u;
        size_t high = 0u;
        int inside = 1;
        for (i = 0u; i < op_count; ++i) {
            if (strcmp(ops[i].text, "wrappingword") != 0) continue;
            words++;
            if (ops[i].y < 72.0 - 1e-6 || ops[i].y > 770.0 + 1e-6) inside = 0;
            if (ops[i].y < 200.0) low++;
            if (ops[i].y > 600.0) high++;
        }
        CHECK(words == 58u);
        CHECK(low == 24u);
        CHECK(high == 34u);
        CHECK(inside == 1);
        free(ops);
    }
    qw_buffer_free(&output);
    qw_document_free(document);
}

/*
 * Orphan guard: 5 one-line paragraphs plus a 51-line code block put the
 * table at y = 72 + 94.25 + 577.75 = 744.0, leaving only 26 pt. The same
 * 10-line row (132.25 pt) would fit just one line here (16.825 <= 26,
 * two lines need 29.65): fewer than the two-line minimum, so the whole row
 * moves to the next page and page one gets no row text at all.
 */
static QwDocument *build_orphan_row_document(void) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    char lines[128];
    char *text;
    size_t i;
    size_t words = 58u;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) return NULL;
    qw_document_builder_set_fingerprint(builder, "sha256:orphan-row",
                                        "sha256:orphan-row");
    qw_document_builder_set_source(builder, "md", 8192, "orphan-row.md");
    section = qw_builder_add_flow_section(builder);
    for (i = 0u; i < 5u; ++i) {
        block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
        add_run(builder, block, "filler");
    }
    for (i = 0u; i < 51u; ++i) {
        lines[2u * i] = 'x';
        if (i + 1u < 51u) lines[2u * i + 1u] = '\n';
    }
    lines[101] = '\0';
    block = qw_flow_section_add_block(section, QW_BLOCK_CODE);
    add_run(builder, block, lines);
    block = qw_flow_section_add_block(section, QW_BLOCK_TABLE);
    if (qw_block_init_table(block, 1u, 1u, 0) != QW_STATUS_OK) return NULL;
    text = (char *)malloc(words * 13u + 1u);
    if (text == NULL) return NULL;
    for (i = 0u; i < words; ++i) {
        memcpy(text + i * 13u, "wrappingword", 12u);
        text[i * 13u + 12u] = ' ';
    }
    text[words * 13u] = '\0';
    qw_table_cell(block, 0u, 0u)->text =
        qw_arena_strdup(qw_document_builder_arena(builder), text);
    free(text);
    return qw_document_builder_finish(builder, &error);
}

static void check_table_row_split_orphan_guard(void) {
    QwDocument *document = build_orphan_row_document();
    QwBuffer output;
    QwTestTextOp *ops;
    size_t i;
    int status = 0;
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(1024u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        size_t op_count = collect_text_ops(&output, ops, 1024u);
        size_t words = 0u;
        size_t low = 0u;
        size_t high = 0u;
        size_t first_word = (size_t)-1;
        int inside = 1;
        for (i = 0u; i < op_count; ++i) {
            if (strcmp(ops[i].text, "wrappingword") != 0) continue;
            if (first_word == (size_t)-1) first_word = i;
            words++;
            if (ops[i].y < 72.0 - 1e-6 || ops[i].y > 770.0 + 1e-6) inside = 0;
            if (ops[i].y < 200.0) low++;
            if (ops[i].y > 600.0) high++;
        }
        CHECK(words == 58u);
        CHECK(low == 0u);
        CHECK(first_word != (size_t)-1 && ops[first_word].y > 700.0 &&
              high == 58u);
        CHECK(inside == 1);
        free(ops);
    }
    qw_buffer_free(&output);
    qw_document_free(document);
}

/*
 * Unsupported image -> placeholder box at x=72,y=72 (120x120 by default)
 * with the alt text wrapped at 10 pt inside x=80..184 (8 pt padding).
 * Expected with the words below: line 1 (PDF y 752.00 = 842-90) alpha
 * beta gamma delta; line 2 (740.00) epsilon zeta eta theta; line 3
 * (728.00) iota kappa lambda mu; the paragraph "After" follows the box:
 * top-down y = 72+120+8 = 200 → PDF 642.00.
 */
static QwDocument *build_figure_placeholder_document(const char *alt) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    QwImage image;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) return NULL;
    qw_document_builder_set_fingerprint(builder, "sha256:figure-alt",
                                        "sha256:figure-alt");
    qw_document_builder_set_source(builder, "md", 8192, "figure-alt.md");
    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_FIGURE);
    memset(&image, 0, sizeof(image));
    image.href =
        qw_arena_strdup(qw_document_builder_arena(builder), "media/x.png");
    image.alt = qw_arena_strdup(qw_document_builder_arena(builder), alt);
    image.media_type =
        qw_arena_strdup(qw_document_builder_arena(builder), "image/png");
    image.data = (const uint8_t *)"not-an-image";
    image.size = 12u;
    image.pixel_width = 1u;
    image.pixel_height = 1u;
    if (qw_block_set_figure(block, &image, NULL) != QW_STATUS_OK) return NULL;
    block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
    add_run(builder, block, "After");
    return qw_document_builder_finish(builder, &error);
}

static void check_figure_placeholder_alt_wrap(void) {
    static const char *const words[12] = {
        "alpha", "beta",  "gamma", "delta", "epsilon", "zeta",
        "eta",   "theta", "iota",  "kappa", "lambda",  "mu"};
    QwDocument *document = build_figure_placeholder_document(
        "alpha beta gamma delta epsilon zeta eta theta iota kappa lambda mu");
    QwBuffer output;
    QwTestTextOp *ops;
    size_t i, w;
    int status = 0;
    int seen = 0;
    int x_ok = 1;
    double y_alpha = 0.0, y_epsilon = 0.0, y_iota = 0.0, y_lambda = 0.0;
    double after_y = 0.0;
    double x_alpha = 0.0, x_beta = 0.0, x_delta = 0.0, x_theta = 0.0;
    double x_lambda = 0.0, y_delta = 0.0, y_theta = 0.0, y_mu = 0.0;
    double x_epsilon = 0.0, x_iota = 0.0;
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(128u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        size_t op_count = collect_text_ops(&output, ops, 128u);
        for (i = 0u; i < op_count; ++i) {
            if (strcmp(ops[i].text, "After") == 0) {
                after_y = ops[i].y;
                continue;
            }
            for (w = 0u; w < 12u; ++w) {
                if (strcmp(ops[i].text, words[w]) == 0) {
                    seen |= (1 << (int)w);
                    if (ops[i].x < 79.99 || ops[i].x > 184.01) {
                        x_ok = 0;
                    }
                    if (w == 0u && y_alpha == 0.0) {
                        y_alpha = ops[i].y;
                        x_alpha = ops[i].x;
                    }
                    if (w == 1u) x_beta = ops[i].x;
                    if (w == 3u) {
                        y_delta = ops[i].y;
                        x_delta = ops[i].x;
                    }
                    if (w == 4u) {
                        y_epsilon = ops[i].y;
                        x_epsilon = ops[i].x;
                    }
                    if (w == 7u) {
                        y_theta = ops[i].y;
                        x_theta = ops[i].x;
                    }
                    if (w == 8u) {
                        y_iota = ops[i].y;
                        x_iota = ops[i].x;
                    }
                    if (w == 10u) {
                        y_lambda = ops[i].y;
                        x_lambda = ops[i].x;
                    }
                    if (w == 11u) y_mu = ops[i].y;
                    break;
                }
            }
        }
        /* Wrapped lines (measured by qw_pdfw_measure at 10 pt, text area
         * x=80..184):
         *   y=752.00: alpha beta gamma
         *   y=740.00: delta epsilon zeta eta
         *   y=728.00: theta iota kappa
         *   y=716.00: lambda mu
         * The first word of each line starts at x=80.00; beta is a later
         * word on the first line; every word starts at or before x=184. */
        CHECK(seen == 4095);
        CHECK(x_ok == 1 && x_alpha > 79.99 && x_alpha < 80.01 &&
              x_delta > 79.99 && x_delta < 80.01 &&
              x_theta > 79.99 && x_theta < 80.01 &&
              x_lambda > 79.99 && x_lambda < 80.01 && x_beta > 80.5);
        CHECK(x_epsilon > x_delta + 0.5 && x_iota > x_theta + 0.5);
        CHECK(y_alpha > 751.99 && y_alpha < 752.01);
        CHECK(y_epsilon > 739.99 && y_epsilon < 740.01 &&
              y_delta > 739.99 && y_delta < 740.01);
        CHECK(y_iota > 727.99 && y_iota < 728.01 &&
              y_theta > 727.99 && y_theta < 728.01);
        CHECK(y_lambda > 715.99 && y_lambda < 716.01 &&
              y_mu > 715.99 && y_mu < 716.01);
        CHECK(after_y > 641.99 && after_y < 642.01);
        free(ops);
    }
    qw_buffer_free(&output);
    qw_document_free(document);
}

/* 40 x "alpha": three words per line (four would exceed 104 pt) → fourteen
 * lines (13 full lines of 3 and a last line with one word), so the box
 * grows from 120 to 18 + 14*12 + 6 = 192 pt. First alpha at PDF y 752.00,
 * last line (index 13) at 752-13*12 = 596.00, and the following paragraph
 * at top-down 72+192+8 = 272 → PDF 570.00. */
static void check_figure_placeholder_alt_grows(void) {
    char alt[512];
    size_t length = 0u;
    size_t i;
    QwDocument *document;
    QwBuffer output;
    QwTestTextOp *ops;
    int status = 0;
    int alpha_ops = 0;
    int distinct = 0;
    double ys[20];
    double first_y = 0.0, last_y = 0.0, after_y = 0.0;
    int x_ok = 1;
    for (i = 0u; i < 40u; ++i) {
        length += (size_t)snprintf(alt + length, sizeof(alt) - length,
                                   "%s%s", i == 0u ? "" : " ", "alpha");
    }
    document = build_figure_placeholder_document(alt);
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(128u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        size_t op_count = collect_text_ops(&output, ops, 128u);
        for (i = 0u; i < op_count; ++i) {
            if (strcmp(ops[i].text, "alpha") == 0) {
                size_t k;
                int known = 0;
                if (alpha_ops == 0) first_y = ops[i].y;
                last_y = ops[i].y;
                alpha_ops++;
                if (ops[i].x < 79.99 || ops[i].x > 184.01) x_ok = 0;
                for (k = 0u; k < (size_t)distinct; ++k) {
                    if (ys[k] == ops[i].y) known = 1;
                }
                if (!known && distinct < 20) ys[distinct++] = ops[i].y;
            } else if (strcmp(ops[i].text, "After") == 0) {
                after_y = ops[i].y;
            }
        }
        CHECK(alpha_ops == 40);
        CHECK(distinct == 14);
        CHECK(x_ok == 1);
        CHECK(first_y > 751.99 && first_y < 752.01);
        CHECK(last_y > 595.99 && last_y < 596.01);
        CHECK(after_y > 569.99 && after_y < 570.01);
        free(ops);
    }
    qw_buffer_free(&output);
    qw_document_free(document);
}

/*
 * Code tab stops count UTF-8 scalar values, not bytes: "\xC3\xA9" (é, two
 * bytes, one scalar) followed by a tab advances from column 1 to 4, i.e.
 * three spaces. "é<TAB>é<TAB>b" expands to "é   é   b" (widths 1+3+1+3+1 =
 * 9 columns); the old byte-counted version produced "é  é  b".
 */
static QwDocument *build_code_tabs_utf8_document(void) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) return NULL;
    qw_document_builder_set_fingerprint(builder, "sha256:code-tabs-utf8",
                                        "sha256:code-tabs-utf8");
    qw_document_builder_set_source(builder, "md", 8192, "code-tabs-utf8.md");
    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_CODE);
    add_run(builder, block, "\xC3\xA9\t\xC3\xA9\tb");
    return qw_document_builder_finish(builder, &error);
}

static void check_code_tabs_utf8_columns(void) {
    QwDocument *document = build_code_tabs_utf8_document();
    QwBuffer output;
    QwTestTextOp *ops;
    int status = 0;
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(16u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        size_t op_count = collect_text_ops(&output, ops, 16u);
        CHECK(op_count == 1u);
        /* The writer maps é (U+00E9, UTF-8 C3 A9) to WinAnsi byte 0xE9 in
         * the PDF string; the tab expansion used scalar columns (3 spaces
         * after each é). */
        CHECK(strcmp(ops[0].text, "\xE9   \xE9   b") == 0);
        CHECK(ops[0].x > 83.99 && ops[0].x < 84.01);
        CHECK(ops[0].y > 760.99 && ops[0].y < 761.01);
        free(ops);
    }
    qw_buffer_free(&output);
    qw_document_free(document);
}

/*
 * Placeholder alt text with explicit terminators: "one two\nthree four\r\n
 * five\rsix" is four lines — line 0 "one two" (y=752), line 1 "three four"
 * (740), line 2 "five" (728), line 3 "six" (716); the following paragraph
 * "After" stays at 642 because four lines keep the default 120 pt box.
 */
static void check_figure_placeholder_alt_breaks(void) {
    QwDocument *document = build_figure_placeholder_document(
        "one two\nthree four\r\nfive\rsix");
    QwBuffer output;
    QwTestTextOp *ops;
    size_t i;
    int status = 0;
    int found = 0;
    int clean = 1;
    int x_ok = 1;
    double after_y = 0.0;
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(32u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        size_t op_count = collect_text_ops(&output, ops, 32u);
        for (i = 0u; i < op_count; ++i) {
            const char *t = ops[i].text;
            if (strchr(t, '\r') != NULL || strchr(t, '\n') != NULL) clean = 0;
            if (strcmp(t, "one") == 0) {
                found |= 1;
                CHECK(ops[i].x > 79.99 && ops[i].x < 80.01 &&
                      ops[i].y > 751.99 && ops[i].y < 752.01);
            } else if (strcmp(t, "two") == 0) {
                found |= 2;
                CHECK(ops[i].y > 751.99 && ops[i].y < 752.01);
            } else if (strcmp(t, "three") == 0) {
                found |= 4;
                CHECK(ops[i].x > 79.99 && ops[i].x < 80.01 &&
                      ops[i].y > 739.99 && ops[i].y < 740.01);
            } else if (strcmp(t, "four") == 0) {
                found |= 8;
                CHECK(ops[i].y > 739.99 && ops[i].y < 740.01);
            } else if (strcmp(t, "five") == 0) {
                found |= 16;
                CHECK(ops[i].x > 79.99 && ops[i].x < 80.01 &&
                      ops[i].y > 727.99 && ops[i].y < 728.01);
            } else if (strcmp(t, "six") == 0) {
                found |= 32;
                CHECK(ops[i].x > 79.99 && ops[i].x < 80.01 &&
                      ops[i].y > 715.99 && ops[i].y < 716.01);
            } else if (strcmp(t, "After") == 0) {
                found |= 64;
                after_y = ops[i].y;
            }
            if (strcmp(t, "After") != 0 &&
                (ops[i].x < 79.99 || ops[i].x > 184.01)) {
                x_ok = 0;
            }
        }
        CHECK(op_count == 7u && found == 127);
        CHECK(clean == 1 && x_ok == 1);
        CHECK(after_y > 641.99 && after_y < 642.01);
        free(ops);
    }
    qw_buffer_free(&output);
    qw_document_free(document);
}

/*
 * Placeholder alt whitespace/fallback: tabs are collapsible whitespace
 * exactly like spaces (never drawn as part of a word), and an empty alt
 * string falls back to a non-empty href and then to "image".
 */
static QwDocument *build_figure_placeholder_href_document(const char *alt,
                                                          const char *href) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    QwImage image;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) return NULL;
    qw_document_builder_set_fingerprint(builder, "sha256:figure-alt-href",
                                        "sha256:figure-alt-href");
    qw_document_builder_set_source(builder, "md", 8192, "figure-alt-href.md");
    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_FIGURE);
    memset(&image, 0, sizeof(image));
    image.href = qw_arena_strdup(qw_document_builder_arena(builder), href);
    image.alt = qw_arena_strdup(qw_document_builder_arena(builder), alt);
    image.media_type =
        qw_arena_strdup(qw_document_builder_arena(builder), "image/png");
    image.data = (const uint8_t *)"not-an-image";
    image.size = 12u;
    image.pixel_width = 1u;
    image.pixel_height = 1u;
    if (qw_block_set_figure(block, &image, NULL) != QW_STATUS_OK) return NULL;
    block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
    add_run(builder, block, "After");
    return qw_document_builder_finish(builder, &error);
}

static void check_figure_placeholder_alt_tabs(void) {
    QwDocument *document =
        build_figure_placeholder_href_document("alpha\tbeta\t\tgamma",
                                               "media/x.png");
    QwBuffer output;
    QwTestTextOp *ops;
    size_t i;
    int status = 0;
    int found = 0;
    int clean = 1;
    double xa = 0.0, xb = 0.0, xg = 0.0, ay = 0.0, by = 0.0, gy = 0.0;
    double after_y = 0.0;
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(16u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        size_t op_count = collect_text_ops(&output, ops, 16u);
        for (i = 0u; i < op_count; ++i) {
            const char *t = ops[i].text;
            if (strchr(t, '\t') != NULL) clean = 0;
            if (strcmp(t, "alpha") == 0) {
                found |= 1;
                xa = ops[i].x;
                ay = ops[i].y;
            } else if (strcmp(t, "beta") == 0) {
                found |= 2;
                xb = ops[i].x;
                by = ops[i].y;
            } else if (strcmp(t, "gamma") == 0) {
                found |= 4;
                xg = ops[i].x;
                gy = ops[i].y;
            } else if (strcmp(t, "After") == 0) {
                found |= 8;
                after_y = ops[i].y;
            }
        }
        /* "alpha<tab>beta<tab><tab>gamma": tabs act as separators like a
         * single space (collapsed), so the three words sit on line 1. */
        CHECK(op_count == 4u && found == 15);
        CHECK(clean == 1);
        CHECK(xa > 79.99 && xa < 80.01 && xb > xa + 0.5 && xg > xb + 0.5);
        CHECK(ay > 751.99 && ay < 752.01 && by > 751.99 && by < 752.01 &&
              gy > 751.99 && gy < 752.01);
        CHECK(after_y > 641.99 && after_y < 642.01);
        free(ops);
    }
    qw_buffer_free(&output);
    qw_document_free(document);
}

static void check_figure_placeholder_empty_alt_fallback(void) {
    QwDocument *document =
        build_figure_placeholder_href_document("", "media/x.png");
    QwBuffer output;
    QwTestTextOp *ops;
    size_t i;
    int status = 0;
    int saw_href = 0, saw_after = 0, saw_image = 0;
    double href_x = 0.0, href_y = 0.0, after_y = 0.0;
    CHECK(document != NULL);
    if (document != NULL) {
        output = write_pdf(document, &status);
        CHECK(status == QW_STATUS_OK && output.size > 0u);
        ops = (QwTestTextOp *)malloc(16u * sizeof(QwTestTextOp));
        CHECK(ops != NULL);
        if (ops != NULL) {
            size_t op_count = collect_text_ops(&output, ops, 16u);
            for (i = 0u; i < op_count; ++i) {
                if (strcmp(ops[i].text, "media/x.png") == 0) {
                    saw_href = 1;
                    href_x = ops[i].x;
                    href_y = ops[i].y;
#ifdef QUIREWISE_PDF_USE_UAX14_LINE_BREAK
                } else if (strcmp(ops[i].text, "media/") == 0) {
                    saw_href |= 1;
                    href_x = ops[i].x;
                    href_y = ops[i].y;
                } else if (strcmp(ops[i].text, "x.png") == 0) {
                    saw_href |= 2;
#endif
                } else if (strcmp(ops[i].text, "After") == 0) {
                    saw_after = 1;
                    after_y = ops[i].y;
                }
            }
#ifdef QUIREWISE_PDF_USE_UAX14_LINE_BREAK
            CHECK(op_count == 3u && saw_href == 3 && saw_after && !saw_image);
#else
            CHECK(op_count == 2u && saw_href && saw_after && !saw_image);
#endif
            CHECK(href_x > 79.99 && href_x < 80.01 && href_y > 751.99 &&
                  href_y < 752.01);
            CHECK(after_y > 641.99 && after_y < 642.01);
            free(ops);
        }
        qw_buffer_free(&output);
        qw_document_free(document);
    }

    /* Both alt and href empty: the literal "image" is drawn instead. */
    document = build_figure_placeholder_href_document("", "");
    CHECK(document != NULL);
    if (document != NULL) {
        output = write_pdf(document, &status);
        CHECK(status == QW_STATUS_OK && output.size > 0u);
        ops = (QwTestTextOp *)malloc(16u * sizeof(QwTestTextOp));
        CHECK(ops != NULL);
        if (ops != NULL) {
            size_t op_count = collect_text_ops(&output, ops, 16u);
            saw_after = 0;
            for (i = 0u; i < op_count; ++i) {
                if (strcmp(ops[i].text, "image") == 0) {
                    saw_image = 1;
                    href_x = ops[i].x;
                    href_y = ops[i].y;
                } else if (strcmp(ops[i].text, "After") == 0) {
                    saw_after = 1;
                }
            }
            CHECK(op_count == 2u && saw_image && saw_after);
            CHECK(href_x > 79.99 && href_x < 80.01 && href_y > 751.99 &&
                  href_y < 752.01);
            free(ops);
        }
        qw_buffer_free(&output);
        qw_document_free(document);
    }
}

/*
 * A table cell without plain `text` uses its runs: a single run is drawn
 * as-is ("styled"); multiple runs are concatenated in order into one string
 * — "alpha"+"beta" → "alphabeta" (one text op), and "one "+"two\n"+"three"
 * → "one two\nthree" whose words wrap onto separate lines. Per-run styling
 * is not applied (first run's flags only), which is invisible here because
 * the bundled embedded font is active.
 */
static QwDocument *build_table_cell_multi_run_document(void) {
    static QwRun runs[6];
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    QwCell *cell;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) return NULL;
    qw_document_builder_set_fingerprint(builder, "sha256:cell-multi-run",
                                        "sha256:cell-multi-run");
    qw_document_builder_set_source(builder, "md", 8192, "cell-multi-run.md");
    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_TABLE);
    if (qw_block_init_table(block, 1u, 3u, 0u) != QW_STATUS_OK) return NULL;
    memset(runs, 0, sizeof(runs));
    runs[0].text = "styled";
    runs[0].style.flags = QW_STYLE_ITALIC;
    runs[1].text = "alpha";
    runs[2].text = "beta";
    runs[3].text = "one ";
    runs[4].text = "two\n";
    runs[5].text = "three";
    cell = qw_table_cell(block, 0u, 0u);
    cell->text = NULL;
    cell->runs = &runs[0];
    cell->run_count = 1u;
    cell = qw_table_cell(block, 0u, 1u);
    cell->text = NULL;
    cell->runs = &runs[1];
    cell->run_count = 2u;
    cell = qw_table_cell(block, 0u, 2u);
    cell->text = NULL;
    cell->runs = &runs[3];
    cell->run_count = 3u;
    return qw_document_builder_finish(builder, &error);
}

static void check_table_cell_multi_run_text(void) {
    QwDocument *document = build_table_cell_multi_run_document();
    QwBuffer output;
    QwTestTextOp *ops;
    size_t i;
    int status = 0;
    int found = 0;
    double y_one = 0.0, y_two = 0.0, y_three = 0.0;
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(32u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        size_t op_count = collect_text_ops(&output, ops, 32u);
        for (i = 0u; i < op_count; ++i) {
            if (strcmp(ops[i].text, "styled") == 0) found |= 1;
            if (strcmp(ops[i].text, "alphabeta") == 0) found |= 2;
            if (strcmp(ops[i].text, "one") == 0) {
                found |= 4;
                y_one = ops[i].y;
            }
            if (strcmp(ops[i].text, "two") == 0) {
                found |= 8;
                y_two = ops[i].y;
            }
            if (strcmp(ops[i].text, "three") == 0) {
                found |= 16;
                y_three = ops[i].y;
            }
        }
        CHECK(op_count == 5u && found == 31);
        CHECK(buffer_contains(&output, "(styled) Tj ET"));
        CHECK(buffer_contains(&output, "(alphabeta) Tj ET"));
        CHECK(!buffer_contains(&output, "(alpha) Tj ET") &&
              !buffer_contains(&output, "(beta) Tj ET"));
        /* The newline inside the second run still forces a hard break:
         * "one two" share the first line at y=759.17, "three" descends to
         * 746.35. */
        CHECK(y_one > 759.15 && y_one < 759.19 && y_two > 759.15 &&
              y_two < 759.19 && y_three > 746.33 && y_three < 746.37);
        free(ops);
    }
    qw_buffer_free(&output);
    qw_document_free(document);
}

/*
 * Captions: a figure's block->figure.caption and a standalone QW_BLOCK_CAPTION
 * block (its runs) are drawn as an italic 9.5 pt paragraph from x=margin+12
 * (84.00), before the following paragraph "After".
 */
static QwDocument *build_caption_document(const char *figure_caption,
                                          const char *block_text) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    QwImage image;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) return NULL;
    qw_document_builder_set_fingerprint(builder, "sha256:captions",
                                        "sha256:captions");
    qw_document_builder_set_source(builder, "md", 8192, "captions.md");
    section = qw_builder_add_flow_section(builder);
    if (figure_caption != NULL) {
        block = qw_flow_section_add_block(section, QW_BLOCK_FIGURE);
        memset(&image, 0, sizeof(image));
        image.href =
            qw_arena_strdup(qw_document_builder_arena(builder), "media/x.png");
        image.alt = qw_arena_strdup(qw_document_builder_arena(builder), "Pic");
        image.media_type =
            qw_arena_strdup(qw_document_builder_arena(builder), "image/png");
        image.data = (const uint8_t *)"not-an-image";
        image.size = 12u;
        image.pixel_width = 1u;
        image.pixel_height = 1u;
        if (qw_block_set_figure(
                block, &image,
                qw_arena_strdup(qw_document_builder_arena(builder),
                                figure_caption)) != QW_STATUS_OK) {
            return NULL;
        }
    }
    if (block_text != NULL) {
        block = qw_flow_section_add_block(section, QW_BLOCK_CAPTION);
        add_run(builder, block, block_text);
    }
    block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
    add_run(builder, block, "After");
    return qw_document_builder_finish(builder, &error);
}

static void check_captions(void) {
    QwDocument *document = build_caption_document("Figure caption text", NULL);
    QwBuffer output;
    QwTestTextOp *ops;
    size_t i;
    int status = 0;
    int found = 0;
    double caption_x = 0.0, after_y = 0.0;
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(32u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        size_t op_count = collect_text_ops(&output, ops, 32u);
        for (i = 0u; i < op_count; ++i) {
            if (strstr(ops[i].text, "Figure") != NULL) {
                found |= 1;
                if (caption_x == 0.0) caption_x = ops[i].x;
            }
            if (strstr(ops[i].text, "caption") != NULL) found |= 2;
            if (strstr(ops[i].text, "text") != NULL) found |= 4;
            if (strcmp(ops[i].text, "After") == 0) after_y = ops[i].y;
        }
        /* Without a caption "After" sits at 642.00; 9.5pt caption line
         * height + 4 pt pushes it well below that. */
        CHECK(found == 7 && caption_x > 83.99 && caption_x < 84.01);
        CHECK(after_y < 632.0 && after_y > 600.0);
        qw_buffer_free(&output);
        qw_document_free(document);
    }

    document = build_caption_document(NULL, "Standalone caption block.");
    CHECK(document != NULL);
    if (document == NULL) {
        free(ops);
        return;
    }
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    found = 0;
    caption_x = 0.0;
    after_y = 0.0;
    if (ops != NULL) {
        size_t op_count = collect_text_ops(&output, ops, 32u);
        for (i = 0u; i < op_count; ++i) {
            if (strstr(ops[i].text, "Standalone") != NULL) {
                found |= 1;
                caption_x = ops[i].x;
            }
            if (strstr(ops[i].text, "caption") != NULL) found |= 2;
            if (strstr(ops[i].text, "block.") != NULL) found |= 4;
            if (strcmp(ops[i].text, "After") == 0) after_y = ops[i].y;
        }
        /* A caption as the first block starts at top y=72; "After" follows it
         * (roughly 11.875 + 4 pt lower, y around 766), not at 770. */
        CHECK(found == 7 && caption_x > 83.99 && caption_x < 84.01);
        CHECK(after_y < 766.0 && after_y > 740.0);
    }
    free(ops);
    qw_buffer_free(&output);
    qw_document_free(document);
}

/*
 * List markers: block->list.marker (when non-NULL and non-empty) replaces
 * the synthesized bullet/ordinal verbatim; an absent or empty marker keeps
 * the synthesized form. The body text stays at x=88 (marker advance 16).
 */
static QwDocument *build_custom_marker_document(const char *marker, int ordered,
                                                size_t ordinal) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) return NULL;
    qw_document_builder_set_fingerprint(builder, "sha256:listmarker",
                                        "sha256:listmarker");
    qw_document_builder_set_source(builder, "md", 8192, "listmarker.md");
    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_LIST);
    block->list.kind = ordered ? QW_LIST_ORDERED : QW_LIST_UNORDERED;
    block->list.level = 1;
    block->list.ordinal = ordinal;
    if (marker != NULL) {
        block->list.marker =
            qw_arena_strdup(qw_document_builder_arena(builder), marker);
    }
    add_run(builder, block, "Item");
    return qw_document_builder_finish(builder, &error);
}

static void run_marker_case(const char *marker, int ordered, size_t ordinal,
                            const char *expect, const char *absent) {
    QwDocument *document =
        build_custom_marker_document(marker, ordered, ordinal);
    QwBuffer output;
    QwTestTextOp *ops;
    size_t i;
    int status = 0;
    int marker_ok = 0, absent_ok = 1, body_ok = 0;
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    ops = (QwTestTextOp *)malloc(16u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        size_t op_count = collect_text_ops(&output, ops, 16u);
        for (i = 0u; i < op_count; ++i) {
            if (strcmp(ops[i].text, expect) == 0 && ops[i].x > 71.99 &&
                ops[i].x < 72.01) {
                marker_ok = 1;
            }
            if (absent != NULL && strcmp(ops[i].text, absent) == 0) {
                absent_ok = 0;
            }
            if (strcmp(ops[i].text, "Item") == 0 && ops[i].x > 87.99 &&
                ops[i].x < 88.01) {
                body_ok = 1;
            }
        }
        CHECK(status == QW_STATUS_OK && output.size > 0u);
        CHECK(marker_ok && absent_ok && body_ok);
        free(ops);
    }
    qw_buffer_free(&output);
    qw_document_free(document);
}

static void check_list_markers(void) {
    /* "a)" would be PDF-escaped as "a\)" in the content stream, so use a
     * marker without characters that need escaping. */
    run_marker_case("a.", 1, 3, "a.", "3.");
    run_marker_case("*", 0, 0, "*", "\xE2\x80\xA2");
    run_marker_case("", 1, 3, "3.", "a.");
    run_marker_case(NULL, 1, 3, "3.", "a.");
}

/*
 * Footnote blocks are drawn as a small 8.5 pt paragraph from x=84.00 in
 * block order, followed by 2 pt of space; an empty footnote draws nothing.
 */
static QwDocument *build_footnote_document(int with_text) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) return NULL;
    qw_document_builder_set_fingerprint(builder, "sha256:footnote",
                                        "sha256:footnote");
    qw_document_builder_set_source(builder, "md", 8192, "footnote.md");
    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_FOOTNOTE);
    if (with_text) add_run(builder, block, "Footnote text here.");
    block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
    add_run(builder, block, "After");
    return qw_document_builder_finish(builder, &error);
}

static void check_footnote_block(void) {
    QwDocument *document = build_footnote_document(1);
    QwBuffer output;
    QwTestTextOp *ops;
    size_t i;
    int status = 0;
    int found = 0;
    double text_x = 0.0, after_y = 0.0;
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(32u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        size_t op_count = collect_text_ops(&output, ops, 32u);
        for (i = 0u; i < op_count; ++i) {
            if (strstr(ops[i].text, "Footnote") != NULL) {
                found |= 1;
                if (text_x == 0.0) text_x = ops[i].x;
            }
            if (strstr(ops[i].text, "text") != NULL) found |= 2;
            if (strstr(ops[i].text, "here.") != NULL) found |= 4;
            if (strcmp(ops[i].text, "After") == 0) after_y = ops[i].y;
        }
        CHECK(found == 7 && text_x > 83.99 && text_x < 84.01);
        /* Three words plus two separate space operations, then After. */
        CHECK(op_count == 6u);
        /* 8.5 pt footnote line (about 10.625 pt) + 2 pt pushes "After" from
         * 770.00 down into roughly 757. */
        CHECK(after_y < 766.0 && after_y > 740.0);
        qw_buffer_free(&output);
        qw_document_free(document);
    }

    document = build_footnote_document(0);
    CHECK(document != NULL);
    if (document == NULL) {
        free(ops);
        return;
    }
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    after_y = 0.0;
    found = 0;
    if (ops != NULL) {
        size_t op_count = collect_text_ops(&output, ops, 32u);
        for (i = 0u; i < op_count; ++i) {
            if (strstr(ops[i].text, "Footnote") != NULL) found = 1;
            if (strcmp(ops[i].text, "After") == 0) after_y = ops[i].y;
        }
        CHECK(found == 0);
        CHECK(after_y > 769.99 && after_y < 770.01);
    }
    free(ops);
    qw_buffer_free(&output);
    qw_document_free(document);
}

/*
 * Quote rule height. A quote of three hard-broken lines at the top of the
 * page (quote text left = 72+24 = 96, first baseline top-down y=72):
 *   line one     y=72       → PDF 770.00
 *   line two     y=86.85    → PDF 755.15
 *   line three   y=101.7    → PDF 740.30
 * paragraph end = 72 + 3*14.85 = 116.55 → rule from PDF y 770.00 down to
 * 725.45, x=72: "q 1.5 w 0.7 0.7 0.7 RG 72.00 770.00 m 72.00 725.45 l S Q".
 * The following paragraph starts at top-down 116.55+4 = 120.55 → 721.45.
 * The old fixed 12 pt stub ran only from PDF 770.00 to 758.00.
 */
static QwDocument *build_quote_lines_document(void) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) return NULL;
    qw_document_builder_set_fingerprint(builder, "sha256:quote-lines",
                                        "sha256:quote-lines");
    qw_document_builder_set_source(builder, "md", 8192, "quote-lines.md");
    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_QUOTE);
    add_run(builder, block, "line one\nline two\nline three");
    block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
    add_run(builder, block, "After");
    return qw_document_builder_finish(builder, &error);
}

static void check_quote_rule_height(void) {
    QwDocument *document = build_quote_lines_document();
    QwBuffer output;
    QwTestTextOp *ops;
    size_t i;
    int status = 0;
    int found = 0;
    int line_ops = 0;
    double first_y = 0.0, three_y = 0.0, after_y = 0.0;
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(64u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        size_t op_count = collect_text_ops(&output, ops, 64u);
        for (i = 0u; i < op_count; ++i) {
            if (strcmp(ops[i].text, "line") == 0) {
                found |= 1;
                if (line_ops == 0) first_y = ops[i].y;
                line_ops++;
            } else if (strcmp(ops[i].text, "one") == 0) {
                found |= 2;
            } else if (strcmp(ops[i].text, "two") == 0) {
                found |= 4;
            } else if (strcmp(ops[i].text, "three") == 0) {
                found |= 8;
                three_y = ops[i].y;
            } else if (strcmp(ops[i].text, "After") == 0) {
                found |= 16;
                after_y = ops[i].y;
            }
        }
        CHECK(line_ops == 3 && found == 31);
        CHECK(first_y > 769.99 && first_y < 770.01);
        CHECK(three_y > 740.29 && three_y < 740.31);
        CHECK(after_y > 721.44 && after_y < 721.46);
        free(ops);
    }
    CHECK(count_pdf_needle(&output, "1.5 w 0.7 0.7 0.7 RG") == 1);
    CHECK(count_pdf_needle(&output,
                           "q 1.5 w 0.7 0.7 0.7 RG 72.00 770.00 m 72.00 "
                           "725.45 l S Q\n") == 1);
    qw_buffer_free(&output);
    qw_document_free(document);
}

/*
 * Multi-page quote rule: 60 hard-broken lines "L01".."L60". At 14.85 pt
 * per line the first page holds 47 lines (72 + 46*14.85 = 755.10 is the
 * last baseline allowed; the 48th would cross the 770 bottom margin), the
 * second page holds the remaining 13 lines (end y = 72 + 13*14.85 =
 * 265.05). Segments: page 1 x=72 PDF y 770.00→72.00 (start_y 72 to bottom
 * margin 770); page 2 PDF y 770.00→576.95 (top margin 72 to 265.05).
 * Dashes: L01 at PDF 770.00 (x=96), L47 at 86.90, L48 at 770.00 on page 2,
 * L60 at 591.80; the following paragraph "After" at 572.95.
 */
static QwDocument *build_quote_multipage_document(void) {
    char text[1024];
    size_t length = 0u;
    size_t i;
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    for (i = 1u; i <= 60u; ++i) {
        length += (size_t)snprintf(text + length, sizeof(text) - length,
                                   "L%02d%s", (int)i,
                                   i < 60u ? "\n" : "");
    }
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) return NULL;
    qw_document_builder_set_fingerprint(builder, "sha256:quote-multi",
                                        "sha256:quote-multi");
    qw_document_builder_set_source(builder, "md", 8192, "quote-multi.md");
    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_QUOTE);
    add_run(builder, block, text);
    block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
    add_run(builder, block, "After");
    return qw_document_builder_finish(builder, &error);
}

static void check_quote_rule_multipage(void) {
    QwDocument *document = build_quote_multipage_document();
    QwBuffer output;
    QwTestTextOp *ops;
    size_t i;
    int status = 0;
    int found = 0;
    int x_ok = 1;
    double y_l01 = 0.0, y_l47 = 0.0, y_l48 = 0.0, y_l60 = 0.0;
    double after_y = 0.0;
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(64u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        size_t op_count = collect_text_ops(&output, ops, 64u);
        for (i = 0u; i < op_count; ++i) {
            if (strcmp(ops[i].text, "L01") == 0) {
                found |= 1;
                y_l01 = ops[i].y;
                if (ops[i].x < 95.99 || ops[i].x > 96.01) x_ok = 0;
            } else if (strcmp(ops[i].text, "L47") == 0) {
                found |= 2;
                y_l47 = ops[i].y;
            } else if (strcmp(ops[i].text, "L48") == 0) {
                found |= 4;
                y_l48 = ops[i].y;
                if (ops[i].x < 95.99 || ops[i].x > 96.01) x_ok = 0;
            } else if (strcmp(ops[i].text, "L60") == 0) {
                found |= 8;
                y_l60 = ops[i].y;
            } else if (strcmp(ops[i].text, "After") == 0) {
                found |= 16;
                after_y = ops[i].y;
            }
        }
        CHECK(found == 31);
        CHECK(x_ok == 1);
        CHECK(y_l01 > 769.99 && y_l01 < 770.01);
        CHECK(y_l47 > 86.89 && y_l47 < 86.91);
        CHECK(y_l48 > 769.99 && y_l48 < 770.01);
        CHECK(y_l60 > 591.79 && y_l60 < 591.81);
        CHECK(after_y > 572.94 && after_y < 572.96);
        free(ops);
    }
    CHECK(count_pdf_needle(&output, "1.5 w 0.7 0.7 0.7 RG") == 2);
    CHECK(count_pdf_needle(&output,
                           "q 1.5 w 0.7 0.7 0.7 RG 72.00 770.00 m 72.00 "
                           "72.00 l S Q\n") == 1);
    CHECK(count_pdf_needle(&output,
                           "q 1.5 w 0.7 0.7 0.7 RG 72.00 770.00 m 72.00 "
                           "576.95 l S Q\n") == 1);
    qw_buffer_free(&output);
    qw_document_free(document);
}

/*
 * Code block tabs and line endings: "a\tb\t\tc\rx\ty\r\nz" is three code
 * lines. Tabs expand to spaces up to the next 4-column stop counted in
 * bytes from the line start: "a   b       c" (1+3+1+3+4+1 = 13 columns),
 * "x   y", "z". A lone '\r' and a "\r\n" pair each end one code line.
 * The block starts at y=72; code baselines are *y+9 at y=72, 83.25, 94.5:
 * PDF y 761.00, 749.75, 738.50 at x=84.00.
 */
static QwDocument *build_code_tabs_document(void) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) return NULL;
    qw_document_builder_set_fingerprint(builder, "sha256:code-tabs",
                                        "sha256:code-tabs");
    qw_document_builder_set_source(builder, "md", 8192, "code-tabs.md");
    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_CODE);
    add_run(builder, block, "a\tb\t\tc\rx\ty\r\nz");
    return qw_document_builder_finish(builder, &error);
}

static void check_code_tabs_and_lone_cr(void) {
    QwDocument *document = build_code_tabs_document();
    QwBuffer output;
    QwTestTextOp *ops;
    size_t i;
    int status = 0;
    int found = 0;
    int clean = 1;
    int x_ok = 1;
    double y1 = 0.0, y2 = 0.0, y3 = 0.0;
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(32u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        size_t op_count = collect_text_ops(&output, ops, 32u);
        for (i = 0u; i < op_count; ++i) {
            if (strchr(ops[i].text, '\t') != NULL ||
                strchr(ops[i].text, '\r') != NULL) {
                clean = 0;
            }
            if (ops[i].x <= 83.99 || ops[i].x >= 84.01) x_ok = 0;
            if (strcmp(ops[i].text, "a   b       c") == 0) {
                found |= 1;
                y1 = ops[i].y;
            } else if (strcmp(ops[i].text, "x   y") == 0) {
                found |= 2;
                y2 = ops[i].y;
            } else if (strcmp(ops[i].text, "z") == 0) {
                found |= 4;
                y3 = ops[i].y;
            }
        }
        CHECK(op_count == 3u);
        CHECK(found == 7);
        CHECK(clean == 1);
        CHECK(x_ok == 1);
        CHECK(y1 > 760.99 && y1 < 761.01 && y2 > 749.74 && y2 < 749.76 &&
              y3 > 738.49 && y3 < 738.51);
        free(ops);
    }
    qw_buffer_free(&output);
    qw_document_free(document);
}

/*
 * Ordered list markers of different widths: "1." (fits the historical 16 pt
 * indent), "10." and "1000." (wider than 16 pt once followed by a 6 pt gap)
 * and an unordered bullet. Each block is one single-line 11 pt list item at
 * x=72: the marker baseline is the item's *y, the body starts at
 * left + max(16, measured_marker + 6). Wide markers must push the body right
 * instead of overlapping it; one-digit markers and bullets keep 16 pt.
 */
static QwDocument *build_list_marker_document(void) {
    static const struct {
        QwListKind kind;
        unsigned long long ordinal;
        const char *marker;
        const char *body;
    } items[] = {
        {QW_LIST_ORDERED, 1u, "1.", "One"},
        {QW_LIST_ORDERED, 10u, "10.", "Ten"},
        {QW_LIST_ORDERED, 1000u, "1000.", "Thousand"},
        {QW_LIST_UNORDERED, 1u, "\xE2\x80\xA2", "Bullet"},
    };
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    size_t i;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) return NULL;
    qw_document_builder_set_fingerprint(builder, "sha256:list-marker",
                                        "sha256:list-marker");
    qw_document_builder_set_source(builder, "md", 8192, "list-marker.md");
    section = qw_builder_add_flow_section(builder);
    for (i = 0u; i < sizeof(items) / sizeof(items[0]); ++i) {
        block = qw_flow_section_add_block(section, QW_BLOCK_LIST);
        block->list.kind = items[i].kind;
        block->list.level = 1;
        block->list.ordinal = (size_t)items[i].ordinal;
        add_run(builder, block, items[i].body);
    }
    return qw_document_builder_finish(builder, &error);
}

static void check_list_marker_width(void) {
    QwDocument *document = build_list_marker_document();
    QwBuffer output;
    QwTestTextOp *ops;
    size_t i;
    int status = 0;
    double one_x = 0.0, one_y = 0.0, ten_x = 0.0;
    double thousand_x = 0.0, bullet_x = 0.0;
    double marker1_x = 0.0, marker10_x = 0.0, marker1000_x = 0.0;
    int found = 0;
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(64u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        size_t op_count = collect_text_ops(&output, ops, 64u);
        for (i = 0u; i < op_count; ++i) {
            if (strcmp(ops[i].text, "1.") == 0) {
                found |= 1;
                marker1_x = ops[i].x;
            } else if (strcmp(ops[i].text, "One") == 0) {
                found |= 2;
                one_x = ops[i].x;
                one_y = ops[i].y;
            } else if (strcmp(ops[i].text, "10.") == 0) {
                found |= 4;
                marker10_x = ops[i].x;
            } else if (strcmp(ops[i].text, "Ten") == 0) {
                found |= 8;
                ten_x = ops[i].x;
            } else if (strcmp(ops[i].text, "1000.") == 0) {
                found |= 16;
                marker1000_x = ops[i].x;
            } else if (strcmp(ops[i].text, "Thousand") == 0) {
                found |= 32;
                thousand_x = ops[i].x;
            } else if (strcmp(ops[i].text, "Bullet") == 0) {
                found |= 128;
                bullet_x = ops[i].x;
            }
        }
        /* The bullet glyph is written as a PDF octal string and is not
         * needed here: only the ordered markers and the four bodies are
         * asserted (bits 1..32 and 128). */
        CHECK((found & 191) == 191);
        CHECK(marker1_x == 72.0 && marker10_x == 72.0 &&
              marker1000_x == 72.0);
        CHECK(one_x > 87.99 && one_x < 88.01);
        CHECK(bullet_x > 87.99 && bullet_x < 88.01);
        CHECK(ten_x > 89.0 && ten_x < 120.0);
        CHECK(thousand_x > ten_x + 1.0 && thousand_x < 160.0);
        CHECK(one_y > 769.99 && one_y < 770.01);
        free(ops);
    }
    qw_buffer_free(&output);
    qw_document_free(document);
}

/*
 * CRLF / lone-CR line endings. Paragraph "alpha\r\nbeta gamma" (two lines),
 * level-6 heading "Head\r\nLine" (two lines), code "first\r\nsecond\r\nthird"
 * (three lines, the CR of each CRLF stripped) and a 1x1 table whose cell is
 * "cellA\r\ncellB" (two lines). Expected PDF y baselines:
 *   alpha 770.00; beta/gamma 755.15 (second paragraph line, 72+14.85);
 *   heading after the paragraph at y=105.7: top 116.7 → Head 725.30,
 *     Line 710.45; heading end 116.7+2*14.85+6.6 = 153.0;
 *   code baselines *y+9 at *y=153.0, 164.25, 175.5 → 680.00, 668.75, 657.50;
 *     code end 153.0+3*11.25+4 = 190.75;
 *   cell lines at 190.75+12.825-2 = 201.575 → 640.425 and 214.4 → 627.60.
 */
static QwDocument *build_crlf_document(void) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) return NULL;
    qw_document_builder_set_fingerprint(builder, "sha256:crlf", "sha256:crlf");
    qw_document_builder_set_source(builder, "md", 8192, "crlf.md");
    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
    add_run(builder, block, "alpha\r\nbeta gamma");
    block = qw_flow_section_add_block(section, QW_BLOCK_HEADING);
    block->heading_level = 6;
    add_run(builder, block, "Head\r\nLine");
    block = qw_flow_section_add_block(section, QW_BLOCK_CODE);
    add_run(builder, block, "first\r\nsecond\r\nthird");
    block = qw_flow_section_add_block(section, QW_BLOCK_TABLE);
    if (qw_block_init_table(block, 1u, 1u, 0) != QW_STATUS_OK) return NULL;
    qw_table_cell(block, 0u, 0u)->text =
        qw_arena_strdup(qw_document_builder_arena(builder), "cellA\r\ncellB");
    return qw_document_builder_finish(builder, &error);
}

static void check_crlf_line_endings(void) {
    QwDocument *document = build_crlf_document();
    QwBuffer output;
    QwTestTextOp *ops;
    size_t i;
    int status = 0;
    int found = 0;
    int no_cr = 1;
    double alpha_y = 0.0, beta_y = 0.0, gamma_y = 0.0, beta_x = 0.0;
    double head_y = 0.0, line_y = 0.0;
    double first_y = 0.0, second_y = 0.0, third_y = 0.0;
    double cella_y = 0.0, cellb_y = 0.0;
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(128u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        size_t op_count = collect_text_ops(&output, ops, 128u);
        for (i = 0u; i < op_count; ++i) {
            if (strchr(ops[i].text, '\r') != NULL) no_cr = 0;
            if (strcmp(ops[i].text, "alpha") == 0) {
                found |= 1;
                alpha_y = ops[i].y;
            } else if (strcmp(ops[i].text, "beta") == 0) {
                found |= 2;
                beta_y = ops[i].y;
                beta_x = ops[i].x;
            } else if (strcmp(ops[i].text, "gamma") == 0) {
                found |= 4;
                gamma_y = ops[i].y;
                CHECK(ops[i].x > beta_x);
            } else if (strcmp(ops[i].text, "Head") == 0) {
                found |= 8;
                head_y = ops[i].y;
            } else if (strcmp(ops[i].text, "Line") == 0) {
                found |= 16;
                line_y = ops[i].y;
            } else if (strcmp(ops[i].text, "first") == 0) {
                found |= 32;
                first_y = ops[i].y;
            } else if (strcmp(ops[i].text, "second") == 0) {
                found |= 64;
                second_y = ops[i].y;
            } else if (strcmp(ops[i].text, "third") == 0) {
                found |= 128;
                third_y = ops[i].y;
            } else if (strcmp(ops[i].text, "cellA") == 0) {
                found |= 256;
                cella_y = ops[i].y;
            } else if (strcmp(ops[i].text, "cellB") == 0) {
                found |= 512;
                cellb_y = ops[i].y;
            }
        }
        CHECK(found == 1023);
        CHECK(no_cr == 1);
        CHECK(alpha_y > 769.99 && alpha_y < 770.01);
        CHECK(beta_y > 755.14 && beta_y < 755.16 &&
              gamma_y > 755.14 && gamma_y < 755.16 &&
              beta_x > 71.99 && beta_x < 72.01);
        CHECK(head_y > 725.29 && head_y < 725.31 &&
              line_y > 710.44 && line_y < 710.46);
        CHECK(first_y > 679.99 && first_y < 680.01 &&
              second_y > 668.74 && second_y < 668.76 &&
              third_y > 657.49 && third_y < 657.51);
        /* ON/OFF accumulate the preceding heights with sub-0.01 rounding
         * differences, so the cell baselines are checked with 0.03 slack. */
        CHECK(cella_y > 640.40 && cella_y < 640.45 &&
              cellb_y > 627.57 && cellb_y < 627.63);
        free(ops);
    }
    qw_buffer_free(&output);
    qw_document_free(document);
}

/*
 * Table cell hard breaks: a 1x1 table at y=72 whose cell text is `text`,
 * followed by the paragraph "After". Line baselines are top + (n+1)*12.825
 * - 2 in PDF y from 842 (first line 759.175, second 746.35, third 733.525);
 * the row height is lines*12.825+4 and the following paragraph's first
 * baseline (paragraph lines draw at base_y without the cell's ascent
 * offset) is 842 - (72 + row_height + 6): 734.35 for a 2-line row,
 * 721.525 for 3 lines, 747.175 for 1 line.
 */
static QwDocument *build_cell_text_document(const char *cell_text) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) return NULL;
    qw_document_builder_set_fingerprint(builder, "sha256:cell-text",
                                        "sha256:cell-text");
    qw_document_builder_set_source(builder, "md", 8192, "cell-text.md");
    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_TABLE);
    if (qw_block_init_table(block, 1u, 1u, 0) != QW_STATUS_OK) return NULL;
    qw_table_cell(block, 0u, 0u)->text =
        qw_arena_strdup(qw_document_builder_arena(builder), cell_text);
    block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
    add_run(builder, block, "After");
    return qw_document_builder_finish(builder, &error);
}

/*
 * "alpha\nbeta gamma": alpha stays on the first line, the hard break puts
 * beta and gamma on the second line (beta at the cell's left padding x=76,
 * gamma as the next word on that line), and the row is two lines tall so
 * the following paragraph's baseline is 734.35 (a one-line row would put
 * it at 747.175).
 */
static void check_table_cell_hard_break(void) {
    QwDocument *document = build_cell_text_document("alpha\nbeta gamma");
    QwBuffer output;
    QwTestTextOp *ops;
    size_t i;
    int status = 0;
    int saw_alpha = 0, saw_beta = 0, saw_gamma = 0, saw_after = 0;
    double alpha_y = 0.0, beta_y = 0.0, gamma_y = 0.0;
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(64u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        size_t op_count = collect_text_ops(&output, ops, 64u);
        for (i = 0u; i < op_count; ++i) {
            if (strcmp(ops[i].text, "alpha") == 0) {
                saw_alpha = 1;
                alpha_y = ops[i].y;
                CHECK(ops[i].x > 75.99 && ops[i].x < 76.01);
            } else if (strcmp(ops[i].text, "beta") == 0) {
                saw_beta = 1;
                beta_y = ops[i].y;
                CHECK(ops[i].x > 75.99 && ops[i].x < 76.01);
            } else if (strcmp(ops[i].text, "gamma") == 0) {
                saw_gamma = 1;
                gamma_y = ops[i].y;
                CHECK(ops[i].x > 76.5);
            } else if (strcmp(ops[i].text, "After") == 0) {
                saw_after = 1;
                CHECK(ops[i].y > 734.30 && ops[i].y < 734.40);
            }
        }
        CHECK(saw_alpha && saw_beta && saw_gamma && saw_after);
        CHECK(alpha_y > 759.16 && alpha_y < 759.19);
        CHECK(beta_y > 746.34 && beta_y < 746.36 &&
              gamma_y > 746.34 && gamma_y < 746.36);
        free(ops);
    }
    qw_buffer_free(&output);
    qw_document_free(document);
}

/*
 * "a\n\nb": the blank hard-break line counts, so b sits two lines below a
 * (y=733.525; the following paragraph is at 721.525 after a 3-line row).
 * "x\n": a trailing newline is only a line terminator; the row stays one
 * line tall (After at 747.175).
 */
static void check_table_cell_blank_and_trailing_newlines(void) {
    QwDocument *document = build_cell_text_document("a\n\nb");
    QwBuffer output;
    QwTestTextOp *ops;
    size_t i;
    int status = 0;
    CHECK(document != NULL);
    if (document != NULL) {
        output = write_pdf(document, &status);
        CHECK(status == QW_STATUS_OK && output.size > 0u);
        ops = (QwTestTextOp *)malloc(64u * sizeof(QwTestTextOp));
        CHECK(ops != NULL);
        if (ops != NULL) {
            size_t op_count = collect_text_ops(&output, ops, 64u);
            double a_y = 0.0, b_y = 0.0;
            int saw_a = 0, saw_b = 0, saw_after = 0;
            for (i = 0u; i < op_count; ++i) {
                if (strcmp(ops[i].text, "a") == 0) {
                    saw_a = 1;
                    a_y = ops[i].y;
                } else if (strcmp(ops[i].text, "b") == 0) {
                    saw_b = 1;
                    b_y = ops[i].y;
                } else if (strcmp(ops[i].text, "After") == 0) {
                    saw_after = 1;
                    CHECK(ops[i].y > 721.50 && ops[i].y < 721.55);
                }
            }
            CHECK(saw_a && saw_b && saw_after);
            CHECK(a_y > 759.16 && a_y < 759.19);
            CHECK(b_y > 733.51 && b_y < 733.54);
            free(ops);
        }
        qw_buffer_free(&output);
        qw_document_free(document);
    }
    document = build_cell_text_document("x\n");
    CHECK(document != NULL);
    if (document != NULL) {
        output = write_pdf(document, &status);
        CHECK(status == QW_STATUS_OK && output.size > 0u);
        ops = (QwTestTextOp *)malloc(64u * sizeof(QwTestTextOp));
        CHECK(ops != NULL);
        if (ops != NULL) {
            size_t op_count = collect_text_ops(&output, ops, 64u);
            double x_y = 0.0, after_y = 0.0;
            int saw_x = 0, saw_after = 0;
            for (i = 0u; i < op_count; ++i) {
                if (strcmp(ops[i].text, "x") == 0) {
                    saw_x = 1;
                    x_y = ops[i].y;
                } else if (strcmp(ops[i].text, "After") == 0) {
                    saw_after = 1;
                    after_y = ops[i].y;
                }
            }
            CHECK(saw_x && saw_after);
            CHECK(x_y > 759.16 && x_y < 759.19);
            CHECK(after_y > 747.14 && after_y < 747.20);
            free(ops);
        }
        qw_buffer_free(&output);
        qw_document_free(document);
    }
}

static void check_table_header_repeat(void) {
    QwDocument *document = build_long_table_document(1, 60u);
    QwBuffer output;
    QwTestTextOp *ops;
    size_t i;
    int status = 0;
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(2048u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        size_t op_count = collect_text_ops(&output, ops, 2048u);
        size_t col_a = 0u, col_b = 0u, first = 0u, last = 0u;
        double col_a_y[4];
        size_t col_a_n = 0u;
        for (i = 0u; i < op_count; ++i) {
            if (strcmp(ops[i].text, "ColA") == 0) {
                if (col_a_n < 4u) col_a_y[col_a_n++] = ops[i].y;
                col_a++;
            } else if (strcmp(ops[i].text, "ColB") == 0) {
                col_b++;
            } else if (strcmp(ops[i].text, "r1") == 0) {
                first++;
            } else if (strcmp(ops[i].text, "r60") == 0) {
                last++;
            }
        }
        CHECK(col_a == 2u);
        CHECK(col_b == 2u);
        CHECK(first == 1u && last == 1u);
        CHECK(col_a_n == 2u && col_a_y[0] == col_a_y[1]);
        CHECK(buffer_contains(&output, "/Count 2") ||
              buffer_contains(&output, "/Count 3"));
        free(ops);
    }
    qw_buffer_free(&output);
    qw_document_free(document);

    /* has_header=0: same tall table, the first row is not repeated. */
    document = build_long_table_document(0, 60u);
    CHECK(document != NULL);
    if (document != NULL) {
        output = write_pdf(document, &status);
        CHECK(status == QW_STATUS_OK && output.size > 0u);
        ops = (QwTestTextOp *)malloc(2048u * sizeof(QwTestTextOp));
        CHECK(ops != NULL);
        if (ops != NULL) {
            size_t op_count = collect_text_ops(&output, ops, 2048u);
            size_t col_a = 0u, last = 0u;
            for (i = 0u; i < op_count; ++i) {
                if (strcmp(ops[i].text, "ColA") == 0) col_a++;
                if (strcmp(ops[i].text, "r60") == 0) last++;
            }
            CHECK(col_a == 1u);
            CHECK(last == 1u);
            CHECK(buffer_contains(&output, "/Count 2") ||
                  buffer_contains(&output, "/Count 3"));
            free(ops);
        }
        qw_buffer_free(&output);
        qw_document_free(document);
    }

    /* A short table with a header never breaks a page: header drawn once. */
    document = build_long_table_document(1, 2u);
    CHECK(document != NULL);
    if (document != NULL) {
        output = write_pdf(document, &status);
        CHECK(status == QW_STATUS_OK && output.size > 0u);
        ops = (QwTestTextOp *)malloc(64u * sizeof(QwTestTextOp));
        CHECK(ops != NULL);
        if (ops != NULL) {
            size_t op_count = collect_text_ops(&output, ops, 64u);
            size_t col_a = 0u, last = 0u;
            for (i = 0u; i < op_count; ++i) {
                if (strcmp(ops[i].text, "ColA") == 0) col_a++;
                if (strcmp(ops[i].text, "r2") == 0) last++;
            }
            CHECK(col_a == 1u && last == 1u);
            CHECK(buffer_contains(&output, "/Count 1"));
            free(ops);
        }
        qw_buffer_free(&output);
        qw_document_free(document);
    }
}

static QwDocument *build_heading_page_document(void) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    size_t i;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) return NULL;
    qw_document_builder_set_fingerprint(builder, "sha256:heading-page",
                                        "sha256:heading-page");
    qw_document_builder_set_source(builder, "md", 8192, "heading-page.md");
    section = qw_builder_add_flow_section(builder);
    /* 35 one-line 11 pt paragraphs: y = 72 + 35*18.85 = 731.75 pt. */
    for (i = 0u; i < 35u; ++i) {
        block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
        add_run(builder, block, "filler");
    }
    block = qw_flow_section_add_block(section, QW_BLOCK_HEADING);
    block->heading_level = 6;
    add_run(builder, block, "Chapter");
    block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
    add_run(builder, block, "Alpha beta");
    return qw_document_builder_finish(builder, &error);
}

/*
 * A level-6 heading (11 pt) at y=731.75 fits on the page (its own leading
 * ends at 757.6) and the old 2*size_pt precheck let it stay there, but the
 * following 11 pt body line then moved to the next page: the heading was
 * orphaned at the bottom. The fix reserves heading leading + 0.6*size gap +
 * one body line, so heading and first body line both move to page two.
 */
static void check_heading_keeps_with_body(void) {
    QwDocument *document = build_heading_page_document();
    QwBuffer output;
    QwTestTextOp *ops;
    size_t i;
    int status = 0;
    size_t chapter = (size_t)-1;
    size_t alpha = (size_t)-1;
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(256u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        size_t op_count = collect_text_ops(&output, ops, 256u);
        for (i = 0u; i < op_count; ++i) {
            if (strcmp(ops[i].text, "Chapter") == 0) chapter = i;
            if (strcmp(ops[i].text, "Alpha") == 0) alpha = i;
        }
        CHECK(chapter != (size_t)-1 && alpha != (size_t)-1);
        CHECK(alpha == chapter + 1u);
        CHECK(ops[chapter].y > 700.0);
        CHECK(ops[alpha].y < ops[chapter].y);
        CHECK(ops[chapter].y - ops[alpha].y > 0.0 &&
              ops[chapter].y - ops[alpha].y < 40.0);
        free(ops);
    }
    qw_buffer_free(&output);
    qw_document_free(document);
}

/*
 * A long level-6 heading that wraps to two lines. Like the table case, 5
 * one-line paragraphs and a 49-line code block put the heading at y=721.5:
 * the single-line estimate (32.45 + one body line 14.85 = 47.3) fits there
 * (768.8) but the real heading needs two lines (11 + 2*14.85 + 6.6 + 14.85
 * = 62.15 from y=721.5), so without counting wrapped heading lines the two
 * heading lines stayed at the page bottom and "Body text" moved to page two.
 */
static QwDocument *build_heading_wrap_page_document(void) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    char lines[128];
    size_t i;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) return NULL;
    qw_document_builder_set_fingerprint(builder, "sha256:heading-wrap",
                                        "sha256:heading-wrap");
    qw_document_builder_set_source(builder, "md", 8192, "heading-wrap.md");
    section = qw_builder_add_flow_section(builder);
    for (i = 0u; i < 5u; ++i) {
        block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
        add_run(builder, block, "filler");
    }
    for (i = 0u; i < 49u; ++i) {
        lines[2u * i] = 'x';
        if (i + 1u < 49u) lines[2u * i + 1u] = '\n';
    }
    lines[97] = '\0';
    block = qw_flow_section_add_block(section, QW_BLOCK_CODE);
    add_run(builder, block, lines);
    block = qw_flow_section_add_block(section, QW_BLOCK_HEADING);
    block->heading_level = 6;
    add_run(builder, block,
            "one two three four five six seven eight nine ten eleven twelve "
            "thirteen fourteen fifteen sixteen seventeen eighteen nineteen "
            "twenty");
    block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
    add_run(builder, block, "Body text");
    return qw_document_builder_finish(builder, &error);
}

static void check_heading_wrapped_lines_reserved(void) {
    QwDocument *document = build_heading_wrap_page_document();
    QwBuffer output;
    QwTestTextOp *ops;
    size_t i;
    int status = 0;
    size_t body = (size_t)-1;
    size_t first_word = (size_t)-1;
    size_t last_word = (size_t)-1;
    size_t heading_lines = 0u;
    double previous_y = 0.0;
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(512u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        size_t op_count = collect_text_ops(&output, ops, 512u);
        for (i = 0u; i < op_count; ++i) {
            if (strcmp(ops[i].text, "Body") == 0) {
                body = i;
                break;
            }
            if (strcmp(ops[i].text, "one") == 0 && first_word == (size_t)-1)
                first_word = i;
            if (strcmp(ops[i].text, "twenty") == 0) last_word = i;
        }
        CHECK(first_word != (size_t)-1 && last_word != (size_t)-1 &&
              body != (size_t)-1 && first_word < last_word &&
              last_word < body);
        for (i = first_word; i < body; ++i) {
            if (i == first_word || ops[i].y != previous_y) {
                heading_lines++;
                previous_y = ops[i].y;
            }
        }
        CHECK(heading_lines == 2u);
        CHECK(ops[first_word].y > 700.0);
        CHECK(ops[body].y < ops[last_word].y);
        CHECK(ops[last_word].y - ops[body].y > 0.0 &&
              ops[last_word].y - ops[body].y < 40.0);
        free(ops);
    }
    qw_buffer_free(&output);
    qw_document_free(document);
}

/*
 * Heading followed by a table. 5 one-line paragraphs (5*18.85) and a code
 * block of 49 lines (49*11.25 + 4) put the heading at y = 721.5. The old
 * heading check (heading + 11 pt line = 47.3) still fits (768.8), but after
 * the heading the table's first row (16.825) would cross the 770 margin, so
 * the table moved to page two and left the heading alone at the bottom.
 */
static QwDocument *build_heading_table_page_document(void) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    char lines[128];
    size_t i;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) return NULL;
    qw_document_builder_set_fingerprint(builder, "sha256:heading-table",
                                        "sha256:heading-table");
    qw_document_builder_set_source(builder, "md", 8192, "heading-table.md");
    section = qw_builder_add_flow_section(builder);
    for (i = 0u; i < 5u; ++i) {
        block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
        add_run(builder, block, "filler");
    }
    for (i = 0u; i < 49u; ++i) {
        lines[2u * i] = 'x';
        if (i + 1u < 49u) lines[2u * i + 1u] = '\n';
    }
    lines[97] = '\0';
    block = qw_flow_section_add_block(section, QW_BLOCK_CODE);
    add_run(builder, block, lines);
    block = qw_flow_section_add_block(section, QW_BLOCK_HEADING);
    block->heading_level = 6;
    add_run(builder, block, "Chapter");
    block = qw_flow_section_add_block(section, QW_BLOCK_TABLE);
    if (qw_block_init_table(block, 1u, 1u, 0) != QW_STATUS_OK) return NULL;
    qw_table_cell(block, 0u, 0u)->text =
        qw_arena_strdup(qw_document_builder_arena(builder), "ColA");
    return qw_document_builder_finish(builder, &error);
}

static void check_heading_keeps_with_table(void) {
    QwDocument *document = build_heading_table_page_document();
    QwBuffer output;
    QwTestTextOp *ops;
    size_t i;
    int status = 0;
    size_t chapter = (size_t)-1;
    size_t cola = (size_t)-1;
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(512u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        size_t op_count = collect_text_ops(&output, ops, 512u);
        for (i = 0u; i < op_count; ++i) {
            if (strcmp(ops[i].text, "Chapter") == 0) chapter = i;
            if (strcmp(ops[i].text, "ColA") == 0) cola = i;
        }
        CHECK(chapter != (size_t)-1 && cola != (size_t)-1);
        CHECK(ops[chapter].y > 700.0);
        CHECK(ops[cola].y < ops[chapter].y);
        CHECK(ops[chapter].y - ops[cola].y > 0.0 &&
              ops[chapter].y - ops[cola].y < 60.0);
        free(ops);
    }
    qw_buffer_free(&output);
    qw_document_free(document);
}

/*
 * Two consecutive headings. 32 one-line paragraphs and a two-line code block
 * put the first heading at y = 701.7. Without a chain lookahead the first
 * heading stayed on that page while the second heading (its own precheck) and
 * the body moved to page two. With the chain sum (two headings + body line)
 * the whole sequence moves together.
 */
static QwDocument *build_heading_chain_page_document(void) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    size_t i;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) return NULL;
    qw_document_builder_set_fingerprint(builder, "sha256:heading-chain",
                                        "sha256:heading-chain");
    qw_document_builder_set_source(builder, "md", 8192, "heading-chain.md");
    section = qw_builder_add_flow_section(builder);
    for (i = 0u; i < 32u; ++i) {
        block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
        add_run(builder, block, "filler");
    }
    block = qw_flow_section_add_block(section, QW_BLOCK_CODE);
    add_run(builder, block, "x\nx");
    block = qw_flow_section_add_block(section, QW_BLOCK_HEADING);
    block->heading_level = 6;
    add_run(builder, block, "First");
    block = qw_flow_section_add_block(section, QW_BLOCK_HEADING);
    block->heading_level = 6;
    add_run(builder, block, "Second");
    block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
    add_run(builder, block, "Alpha");
    return qw_document_builder_finish(builder, &error);
}

static void check_heading_chain_keeps_together(void) {
    QwDocument *document = build_heading_chain_page_document();
    QwBuffer output;
    QwTestTextOp *ops;
    size_t i;
    int status = 0;
    size_t first = (size_t)-1;
    size_t second = (size_t)-1;
    size_t alpha = (size_t)-1;
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(512u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        size_t op_count = collect_text_ops(&output, ops, 512u);
        for (i = 0u; i < op_count; ++i) {
            if (strcmp(ops[i].text, "First") == 0) first = i;
            if (strcmp(ops[i].text, "Second") == 0) second = i;
            if (strcmp(ops[i].text, "Alpha") == 0) alpha = i;
        }
        CHECK(first != (size_t)-1 && second != (size_t)-1 &&
              alpha != (size_t)-1);
        CHECK(ops[first].y > 700.0);
        CHECK(ops[second].y < ops[first].y);
        CHECK(ops[alpha].y < ops[second].y);
        CHECK(ops[first].y - ops[second].y > 0.0 &&
              ops[first].y - ops[second].y < 60.0);
        free(ops);
    }
    qw_buffer_free(&output);
    qw_document_free(document);
}

/*
 * A code line without spaces wider than the code area (x=84 .. x=511) must
 * continue on following lines instead of running past the right margin. The
 * old writer drew the whole '\n'-delimited segment as one text operation.
 */
static void check_code_block_wrapping(void) {
    char line[161];
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    QwDocument *document = NULL;
    QwBuffer output;
    QwTestTextOp *ops;
    size_t i;
    size_t op_count;
    size_t total_chars = 0u;
    size_t x_ops = 0u;
    double ys[32];
    size_t y_count = 0u;
    int status = 0;
    int all_inside_page = 1;
    for (i = 0u; i < 160u; ++i) line[i] = 'x';
    line[160] = '\0';
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    CHECK(builder != NULL);
    if (builder == NULL) return;
    qw_document_builder_set_fingerprint(builder, "sha256:code-wrap",
                                        "sha256:code-wrap");
    qw_document_builder_set_source(builder, "md", 2048, "code-wrap.md");
    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_CODE);
    add_run(builder, block, line);
    document = qw_document_builder_finish(builder, &error);
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(64u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        op_count = collect_text_ops(&output, ops, 64u);
        for (i = 0u; i < op_count; ++i) {
            size_t k;
            int only_x = ops[i].text_size > 0u;
            int seen = 0;
            for (k = 0u; k < ops[i].text_size; ++k) {
                if (ops[i].text[k] != 'x') only_x = 0;
            }
            if (!only_x) continue;
            x_ops++;
            total_chars += ops[i].text_size;
            if (ops[i].x < 83.5 || ops[i].x > 84.5) all_inside_page = 0;
            if (ops[i].y < 72.0) all_inside_page = 0;
            for (k = 0u; k < y_count; ++k) {
                if (ops[i].y == ys[k]) seen = 1;
            }
            if (!seen && y_count < sizeof(ys) / sizeof(ys[0])) {
                ys[y_count++] = ops[i].y;
            }
        }
        CHECK(total_chars == 160u);
        CHECK(x_ops >= 2u);
        CHECK(y_count >= 2u);
        CHECK(y_count <= 8u);
        CHECK(all_inside_page == 1);
        free(ops);
    }
    qw_buffer_free(&output);
    qw_document_free(document);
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

#ifdef QUIREWISE_PDF_USE_UNICODE_NORMALIZATION
static const char *test_pick(int decomposed, const char *composed,
                             const char *decomposed_text) {
    return decomposed ? decomposed_text : composed;
}

static QwBuffer write_pdf_with_profile(const QwDocument *document,
                                       const char *profile,
                                       int *status_out) {
    QwBuffer output;
    QwSink sink;
    QwWriteOptions options;
    int status;
    qw_buffer_init(&output);
    qw_write_options_init(&options);
    options.profile = profile;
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

/*
 * Every generated prose sink plus the three metadata fields participates in
 * the NFC comparison. The two builds differ only in the source spelling:
 * one uses precomposed scalar values, the other canonical decompositions
 * (including a combining-mark reorder for the subject). A code block is
 * identical in both inputs because code stays byte-exact.
 */
static QwDocument *build_unicode_normalization_document(int decomposed) {
    QwError error;
    QwDocumentBuilder *builder;
    QwArena *arena;
    QwMetadata *metadata;
    QwSection *section;
    QwBlock *block;
    QwCell *cell;
    QwRun *cell_runs;
    QwImage image;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) {
        return NULL;
    }
    qw_document_builder_set_fingerprint(builder, "sha256:unicode-nfc",
                                        "sha256:unicode-nfc");
    qw_document_builder_set_source(builder, "md", 4096, "unicode-nfc.md");
    arena = qw_document_builder_arena(builder);
    metadata = qw_document_builder_metadata(builder);
    metadata->title = qw_arena_strdup(
        arena, test_pick(decomposed, "Caf\xC3\xA9", "Cafe\xCC\x81"));
    metadata->author = qw_arena_strdup(
        arena, test_pick(decomposed, "\xC3\x9C" "ber", "U\xCC\x88" "ber"));
    metadata->subject = qw_arena_strdup(
        arena, test_pick(decomposed, "\xE1\xBB\x87", "e\xCC\x82\xCC\xA3"));

    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_HEADING);
    block->heading_level = 1;
    add_run(builder, block,
            test_pick(decomposed, "Caf\xC3\xA9" " heading",
                      "Cafe\xCC\x81" " heading"));

    block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
    add_run(builder, block,
            test_pick(decomposed, "Caf\xC3\xA9" " paragraph",
                      "Cafe\xCC\x81" " paragraph"));
    add_run(builder, block, " ");
    {
        QwRun *run = add_run(
            builder, block,
            test_pick(decomposed, "\xC3\x9C" "ber word",
                      "U\xCC\x88" "ber word"));
        if (run != NULL) {
            run->style.flags = QW_STYLE_BOLD;
        }
    }
    block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
    add_run(builder, block,
            test_pick(decomposed, "\xED\x95\x9C\xEA\xB8\x80",
                      "\xE1\x84\x92\xE1\x85\xA1\xE1\x86\xAB"
                      "\xE1\x84\x80\xE1\x85\xB3\xE1\x86\xAF"));

    block = qw_flow_section_add_block(section, QW_BLOCK_LIST);
    block->list.kind = QW_LIST_UNORDERED;
    block->list.level = 1;
    add_run(builder, block,
            test_pick(decomposed, "Caf\xC3\xA9" " item",
                      "Cafe\xCC\x81" " item"));

    block = qw_flow_section_add_block(section, QW_BLOCK_QUOTE);
    add_run(builder, block,
            test_pick(decomposed, "\xC3\x9C" "ber quote",
                      "U\xCC\x88" "ber quote"));

    block = qw_flow_section_add_block(section, QW_BLOCK_CAPTION);
    add_run(builder, block,
            test_pick(decomposed, "Caf\xC3\xA9" " caption",
                      "Cafe\xCC\x81" " caption"));

    block = qw_flow_section_add_block(section, QW_BLOCK_FOOTNOTE);
    add_run(builder, block,
            test_pick(decomposed, "\xC3\x9C" "ber footnote",
                      "U\xCC\x88" "ber footnote"));

    block = qw_flow_section_add_block(section, QW_BLOCK_TABLE);
    if (qw_block_init_table(block, 1u, 2u, 0u) != QW_STATUS_OK) {
        return NULL;
    }
    cell = qw_table_cell(block, 0u, 0u);
    cell->text = qw_arena_strdup(
        arena, test_pick(decomposed, "Caf\xC3\xA9" " cell",
                         "Cafe\xCC\x81" " cell"));
    cell = qw_table_cell(block, 0u, 1u);
    cell_runs = (QwRun *)qw_arena_alloc(arena, 2u * sizeof(QwRun),
                                        sizeof(void *));
    if (cell_runs == NULL) {
        return NULL;
    }
    memset(cell_runs, 0, 2u * sizeof(QwRun));
    cell_runs[0].text = qw_arena_strdup(
        arena, test_pick(decomposed, "Caf\xC3\xA9" " ",
                         "Cafe\xCC\x81" " "));
    cell_runs[1].text = qw_arena_strdup(
        arena, test_pick(decomposed, "\xC3\x9C" "ber run",
                         "U\xCC\x88" "ber run"));
    cell->text = NULL;
    cell->runs = cell_runs;
    cell->run_count = 2u;

    block = qw_flow_section_add_block(section, QW_BLOCK_FIGURE);
    memset(&image, 0, sizeof(image));
    image.href = qw_arena_strdup(arena, "media/missing.png");
    image.media_type = qw_arena_strdup(arena, "image/png");
    image.alt = qw_arena_strdup(
        arena, test_pick(decomposed, "Caf\xC3\xA9" " image",
                         "Cafe\xCC\x81" " image"));
    image.data = (const uint8_t *)"not-an-image";
    image.size = 12u;
    image.pixel_width = 1u;
    image.pixel_height = 1u;
    if (qw_block_set_figure(
            block, &image,
            test_pick(decomposed, "\xC3\x9C" "ber caption",
                      "U\xCC\x88" "ber caption")) != QW_STATUS_OK) {
        return NULL;
    }

    block = qw_flow_section_add_block(section, QW_BLOCK_CODE);
    block->language = qw_arena_strdup(arena, "c");
    add_run(builder, block, "int cafe = 1;");
    return qw_document_builder_finish(builder, &error);
}

static QwDocument *build_unicode_normalization_code_document(int decomposed) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) {
        return NULL;
    }
    qw_document_builder_set_fingerprint(builder, "sha256:unicode-nfc-code",
                                        "sha256:unicode-nfc-code");
    qw_document_builder_set_source(builder, "md", 4096, "unicode-nfc-code.md");
    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_CODE);
    block->language = qw_arena_strdup(qw_document_builder_arena(builder), "c");
    add_run(builder, block,
            test_pick(decomposed, "Caf\xC3\xA9", "Cafe\xCC\x81"));
    return qw_document_builder_finish(builder, &error);
}

static void check_unicode_normalization(void) {
    QwDocument *composed = build_unicode_normalization_document(0);
    QwDocument *decomposed = build_unicode_normalization_document(1);
    QwDocument *code_composed = build_unicode_normalization_code_document(0);
    QwDocument *code_decomposed = build_unicode_normalization_code_document(1);
    QwBuffer first;
    QwBuffer second;
    QwBuffer pdfa_first;
    QwBuffer pdfa_second;
    QwBuffer code_first;
    QwBuffer code_second;
    QwTestTextOp *ops = NULL;
    QwDocument *parsed = NULL;
    int status_first = 0;
    int status_second = 0;
    int parsed_status = 0;
    size_t op_count = 0;
    size_t cafe_words = 0;
    size_t uber_words = 0;
    size_t index;
    CHECK(composed != NULL && decomposed != NULL);
    CHECK(code_composed != NULL && code_decomposed != NULL);
    if (composed == NULL || decomposed == NULL || code_composed == NULL ||
        code_decomposed == NULL) {
        qw_document_free(composed);
        qw_document_free(decomposed);
        qw_document_free(code_composed);
        qw_document_free(code_decomposed);
        return;
    }
    first = write_pdf(composed, &status_first);
    second = write_pdf(decomposed, &status_second);
    CHECK(status_first == QW_STATUS_OK && status_second == QW_STATUS_OK);
    CHECK(first.size > 0u && first.size == second.size);
    CHECK(first.size == 0u ||
          memcmp(first.data, second.data, first.size) == 0);
    {
        const QwMetadata *source_metadata = qw_document_metadata(decomposed);
        const QwFlowView *source_flow = qw_document_flow(decomposed);
        CHECK(source_metadata != NULL);
        if (source_metadata != NULL) {
            CHECK(source_metadata->title != NULL &&
                  strcmp(source_metadata->title, "Cafe\xCC\x81") == 0);
            CHECK(source_metadata->author != NULL &&
                  strcmp(source_metadata->author, "U\xCC\x88" "ber") == 0);
        }
        CHECK(source_flow != NULL && source_flow->section_count > 0u &&
              source_flow->sections != NULL);
        if (source_flow != NULL && source_flow->section_count > 0u &&
            source_flow->sections != NULL &&
            source_flow->sections[0].block_count > 0u &&
            source_flow->sections[0].blocks != NULL) {
            const QwBlock *first_block = &source_flow->sections[0].blocks[0];
            CHECK(first_block->runs != NULL && first_block->run_count > 0u);
            if (first_block->runs != NULL && first_block->run_count > 0u) {
                CHECK(first_block->runs[0].text != NULL &&
                      strcmp(first_block->runs[0].text,
                             "Cafe\xCC\x81" " heading") == 0);
            }
        }
    }

    parsed = read_pdf(&first, &parsed_status);
    CHECK(parsed_status == QW_STATUS_OK && parsed != NULL);
    if (parsed != NULL) {
        const QwMetadata *metadata = qw_document_metadata(parsed);
        CHECK(metadata != NULL);
        if (metadata != NULL) {
            CHECK(metadata->title != NULL &&
                  strcmp(metadata->title, "Caf\xC3\xA9") == 0);
            CHECK(metadata->author != NULL &&
                  strcmp(metadata->author, "\xC3\x9C" "ber") == 0);
            CHECK(metadata->subject != NULL &&
                  strcmp(metadata->subject, "\xE1\xBB\x87") == 0);
        }
    }

    ops = (QwTestTextOp *)malloc(128u * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        op_count = collect_text_ops(&first, ops, 128u);
        for (index = 0u; index < op_count; index++) {
            if (strstr(ops[index].text, "Caf\xE9") != NULL) {
                cafe_words++;
            }
            if (strstr(ops[index].text, "\xDC" "ber") != NULL) {
                uber_words++;
            }
        }
        /* Heading, paragraph, list, caption, plain cell, run cell, alt. */
        CHECK(cafe_words >= 6u);
        /* Paragraph run, quote, footnote, run cell, figure caption. */
        CHECK(uber_words >= 4u);
    }
    CHECK(!buffer_contains(&first, "Cafe\xCC\x81"));
    CHECK(!buffer_contains(&first, "U\xCC\x88" "ber"));

    /* Code blocks deliberately bypass normalization. If the writer had
     * normalized everything, these two canonical equivalents would have
     * produced identical bytes. */
    code_first = write_pdf(code_composed, &status_first);
    code_second = write_pdf(code_decomposed, &status_second);
    CHECK(status_first == QW_STATUS_OK && status_second == QW_STATUS_OK);
    CHECK(code_first.size > 0u && code_second.size > 0u);
    CHECK(!(code_first.size == code_second.size &&
            memcmp(code_first.data, code_second.data, code_first.size) == 0));

    pdfa_first = write_pdf_with_profile(composed, "pdf/a-2b", &status_first);
    pdfa_second =
        write_pdf_with_profile(decomposed, "pdf/a-2b", &status_second);
    CHECK(status_first == QW_STATUS_OK && status_second == QW_STATUS_OK);
    CHECK(pdfa_first.size > 0u &&
          pdfa_first.size == pdfa_second.size);
    CHECK(pdfa_first.size == 0u ||
          memcmp(pdfa_first.data, pdfa_second.data, pdfa_first.size) == 0);
    CHECK(buffer_contains(&pdfa_first, "/Metadata"));
    CHECK(buffer_contains(&pdfa_first, "<FEFF00430061006600E9>"));
    CHECK(buffer_contains(&pdfa_first,
                          "<FEFF00DC006200650072>"));
    CHECK(buffer_contains(&pdfa_first, "<FEFF1EC7>"));
    CHECK(buffer_contains(&pdfa_first, "Caf\xC3\xA9"));
    CHECK(buffer_contains(&pdfa_first, "\xE1\xBB\x87"));
    CHECK(!buffer_contains(&pdfa_first, "Cafe\xCC\x81"));
    CHECK(!buffer_contains(&pdfa_first,
                           "<FEFF00430061006600650301>"));

    free(ops);
    qw_buffer_free(&code_first);
    qw_buffer_free(&code_second);
    qw_buffer_free(&pdfa_first);
    qw_buffer_free(&pdfa_second);
    qw_document_free(parsed);
    qw_buffer_free(&first);
    qw_buffer_free(&second);
    qw_document_free(composed);
    qw_document_free(decomposed);
    qw_document_free(code_composed);
    qw_document_free(code_decomposed);
}
#endif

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

#ifdef QUIREWISE_PDF_USE_UAX14_LINE_BREAK
/*
 * One long space-free hyphenated prose run: default UAX #14 allows breaks
 * after hyphens, so the opt-in writer turns it into many measured
 * CONT word pieces that Layout wraps. Without the opt-in the same run is one
 * oversized word and cannot occupy several baselines.
 */
static QwDocument *build_uax14_hyphen_document(const char *text) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) return NULL;
    qw_document_builder_set_fingerprint(builder, "sha256:uax14",
                                        "sha256:uax14");
    qw_document_builder_set_source(builder, "md", 2048, "uax14.md");
    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
    add_run(builder, block, text);
    return qw_document_builder_finish(builder, &error);
}

/* Counts distinct text baselines from all BT /F... Td x y operators, including
 * the hex-encoded CID-font operations used for CJK prose. */
static size_t count_tj_rows(const QwBuffer *pdf) {
    size_t position = 0u;
    size_t rows = 0u;
    double last_y = 0.0;
    char head[160];
    if (pdf == NULL || pdf->size == 0u) return 0u;
    while (position + 5u <= pdf->size) {
        size_t bt = position;
        const char *tf;
        size_t length;
        double x, y;
        while (bt + 5u <= pdf->size &&
               memcmp(pdf->data + bt, "BT /F", 5u) != 0) {
            bt++;
        }
        if (bt + 5u > pdf->size) break;
        length = pdf->size - bt;
        if (length > sizeof(head) - 1u) length = sizeof(head) - 1u;
        memcpy(head, pdf->data + bt, length);
        head[length] = '\0';
        tf = strstr(head, "Tf ");
        if (tf != NULL && strstr(tf + 3, " Tj ET") != NULL &&
            sscanf(tf + 3, "%lf %lf", &x, &y) == 2) {
            (void)x;
            if (rows == 0u || y - last_y > 0.01 || last_y - y > 0.01) {
                rows++;
                last_y = y;
            }
        }
        position = bt + 5u;
    }
    return rows;
}

static QwDocument *build_uax14_table_document(const char *cell_text) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    QwArena *arena;
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) return NULL;
    qw_document_builder_set_fingerprint(builder, "sha256:uax14-table",
                                        "sha256:uax14-table");
    qw_document_builder_set_source(builder, "md", 2048, "uax14-table.md");
    arena = qw_document_builder_arena(builder);
    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_TABLE);
    if (qw_block_init_table(block, 2u, 2u, 1u) != QW_STATUS_OK) {
        return NULL;
    }
    qw_table_cell(block, 0u, 0u)->text =
        qw_arena_strdup(arena, "Name");
    qw_table_cell(block, 0u, 1u)->text =
        qw_arena_strdup(arena, "Value");
    qw_table_cell(block, 1u, 0u)->text =
        qw_arena_strdup(arena, "Row");
    qw_table_cell(block, 1u, 1u)->text = qw_arena_strdup(arena, cell_text);
    return qw_document_builder_finish(builder, &error);
}

static void check_uax14_table_cell(void) {
    static const char unit[] = "\xE4\xBD\xA0\xE5\xA5\xBD";
    char text[577];
    size_t i;
    QwDocument *document;
    QwBuffer output;
    int status = 0;
    for (i = 0u; i < 96u; i++) {
        memcpy(text + i * 2u * 3u, unit, 6u);
    }
    text[96u * 6u] = '\0';
    document = build_uax14_table_document(text);
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    /* Header/Row plus at least three wrapped cell baselines. */
    CHECK(count_tj_rows(&output) >= 4u);
    qw_buffer_free(&output);
    qw_document_free(document);
}

static void check_uax14_figure_alt(void) {
    static const char unit[] = "\xE4\xBD\xA0\xE5\xA5\xBD";
    char text[193];
    size_t i;
    QwDocument *document;
    QwBuffer output;
    int status = 0;
    for (i = 0u; i < 32u; i++) {
        memcpy(text + i * 2u * 3u, unit, 6u);
    }
    text[32u * 6u] = '\0';
    document = build_figure_placeholder_document(text);
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    /* Placeholder alt wraps onto several baselines; then the After run. */
    CHECK(count_tj_rows(&output) >= 4u);
    qw_buffer_free(&output);
    qw_document_free(document);
}

static void check_uax14_line_breaks(void) {
    static const char text[] =
        "alpha-beta-gamma-delta-epsilon-zeta-eta-theta-iota-kappa-lambda-mu-"
        "nu-xi-omicron-pi-rho-sigma-tau-upsilon-phi-chi-psi-omega-"
        "alpha-beta-gamma-delta-epsilon-zeta-eta-theta-iota-kappa-lambda-mu-"
        "nu-xi-omicron-pi-rho-sigma-tau-upsilon-phi-chi-psi-omega-"
        "alpha-beta-gamma-delta-epsilon-zeta-eta-theta-iota-kappa-lambda-mu-"
        "nu-xi-omicron-pi-rho-sigma-tau-upsilon-phi-chi-psi-omega-"
        "alpha-beta-gamma-delta-epsilon-zeta-eta-theta-iota-kappa-lambda-mu-"
        "nu-xi-omicron-pi-rho-sigma-tau-upsilon-phi-chi-psi-omega";
    QwDocument *document = build_uax14_hyphen_document(text);
    QwBuffer output;
    QwTestTextOp *ops;
    const size_t capacity = 256u;
    size_t op_count, i, total_chars = 0u, rows = 0u;
    int status = 0;
    double last_y = 0.0;
    CHECK(document != NULL);
    if (document == NULL) return;
    output = write_pdf(document, &status);
    CHECK(status == QW_STATUS_OK && output.size > 0u);
    ops = (QwTestTextOp *)malloc(capacity * sizeof(QwTestTextOp));
    CHECK(ops != NULL);
    if (ops != NULL) {
        op_count = collect_text_ops(&output, ops, capacity);
        /* Hyphen opportunities must split the run into many text ops. */
        CHECK(op_count > 50u && op_count <= capacity);
        for (i = 0u; i < op_count; ++i) {
            total_chars += ops[i].text_size;
            if (i == 0u || ops[i].y - last_y > 0.01 ||
                last_y - ops[i].y > 0.01) {
                rows++;
                last_y = ops[i].y;
            }
            /* Split piece stays inside the Flow margin box. */
            CHECK(ops[i].x >= 71.99 && ops[i].x <= 524.0 &&
                      ops[i].y >= 71.99 && ops[i].y <= 800.0);
        }
        /* All split pieces are emitted without losing characters. */
        CHECK(total_chars == strlen(text));
        /* The hyphenated run wraps onto several baselines. */
        CHECK(rows >= 4u);
        free(ops);
    }
    qw_buffer_free(&output);
    qw_document_free(document);

    {
        static const char cjk_unit[] =
            "\xE4\xBD\xA0\xE5\xA5\xBD\xE4\xB8\x96\xE7\x95\x8C";
        char cjk_text[385];
        size_t used = 0u;
        size_t k;
        for (k = 0u; k < 32u; ++k) {
            memcpy(cjk_text + used, cjk_unit, 12u);
            used += 12u;
        }
        cjk_text[used] = '\0';
        document = build_uax14_hyphen_document(cjk_text);
        CHECK(document != NULL);
        if (document != NULL) {
            output = write_pdf(document, &status);
            CHECK(status == QW_STATUS_OK && output.size > 0u);
            /* 128 ideographs cannot fit on fewer than three Flow baselines. */
            CHECK(count_tj_rows(&output) >= 3u);
            qw_buffer_free(&output);
            qw_document_free(document);
        }
    }
}
#endif

/* A rejected BMP keeps the placeholder fallback: the write succeeds, the
 * report carries exactly the pdf/image_not_embedded warning class, no image
 * XObject is emitted and the A4 placeholder page is used. */
static void check_bmp_rejected(const uint8_t *bmp, size_t bmp_size) {
    QwError error;
    QwDocumentBuilder *builder;
    QwDocument *document;
    QwSection *section;
    QwBlock *block;
    QwImage image;
    QwBuffer output;
    QwSink sink;
    QwWriteOptions options;
    QwReport *report;
    int status = 0;
    size_t i;
    int saw_warning = 0;

    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    CHECK(builder != NULL);
    if (builder == NULL) return;
    section = qw_builder_add_flow_section(builder);
    CHECK(section != NULL);
    block = section != NULL
                ? qw_flow_section_add_block(section, QW_BLOCK_FIGURE)
                : NULL;
    CHECK(block != NULL);
    memset(&image, 0, sizeof(image));
    image.href = qw_arena_strdup(qw_document_builder_arena(builder),
                                 "media/bmp.bmp");
    image.alt = qw_arena_strdup(qw_document_builder_arena(builder), "BMP");
    image.media_type = qw_arena_strdup(qw_document_builder_arena(builder),
                                       "image/bmp");
    image.data = bmp;
    image.size = bmp_size;
    image.pixel_width = 2;
    image.pixel_height = 2;
    CHECK(block != NULL &&
          qw_block_set_figure(block, &image, NULL) == QW_STATUS_OK);
    document = qw_document_builder_finish(builder, &error);
    CHECK(document != NULL);
    if (document == NULL) return;
    qw_buffer_init(&output);
    qw_write_options_init(&options);
    report = qw_report_create();
    CHECK(report != NULL);
    CHECK(qw_sink_memory(&output, &sink) == QW_STATUS_OK);
    status = qw_write(document, "pdf", &options, &sink, report);
    qw_sink_close(&sink);
    CHECK(status == QW_STATUS_OK);
    CHECK(output.size > 0u);
    for (i = 0; report != NULL && i < qw_report_warning_count(report); i++) {
        const QwWarning *warning = qw_report_warning(report, i);
        if (warning != NULL && warning->code != NULL &&
            strcmp(warning->code, "pdf/image_not_embedded") == 0) {
            saw_warning = 1;
        }
    }
    CHECK(saw_warning);
    CHECK(!buffer_contains(&output, "/Subtype /Image"));
    CHECK(buffer_contains(&output, "/MediaBox [0 0 595 842]"));
    if (report != NULL) qw_report_destroy(report);
    qw_buffer_free(&output);
    qw_document_free(document);
}

static void check_bmp_embedding_dims(const uint8_t *bmp, size_t bmp_size,
                                     unsigned width, unsigned height,
                                     const uint8_t *expected,
                                     size_t expected_size) {
    QwError error;
    QwDocumentBuilder *builder;
    QwDocument *document;
    QwSection *section;
    QwBlock *block;
    QwImage image;
    QwBuffer output;
    int status = 0;

    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    CHECK(builder != NULL);
    if (builder == NULL) return;
    section = qw_builder_add_flow_section(builder);
    CHECK(section != NULL);
    block = section != NULL
                ? qw_flow_section_add_block(section, QW_BLOCK_FIGURE)
                : NULL;
    CHECK(block != NULL);
    memset(&image, 0, sizeof(image));
    image.href = qw_arena_strdup(qw_document_builder_arena(builder),
                                 "media/bmp.bmp");
    image.alt = qw_arena_strdup(qw_document_builder_arena(builder), "BMP");
    image.media_type = qw_arena_strdup(qw_document_builder_arena(builder),
                                       "image/bmp");
    image.data = bmp;
    image.size = bmp_size;
    image.pixel_width = width;
    image.pixel_height = height;
    CHECK(block != NULL &&
          qw_block_set_figure(block, &image, NULL) == QW_STATUS_OK);
    document = qw_document_builder_finish(builder, &error);
    CHECK(document != NULL);
    if (document != NULL) {
        char marker[96];
        output = write_pdf(document, &status);
        CHECK(status == QW_STATUS_OK && output.size > 0u);
        snprintf(marker, sizeof(marker),
                 "/Width %u /Height %u /BitsPerComponent 8", width, height);
        CHECK(buffer_contains(&output, marker));
        CHECK(buffer_contains(&output, "/ColorSpace /DeviceRGB"));
        CHECK(buffer_contains_bytes(&output, expected, expected_size));
        qw_buffer_free(&output);
        qw_document_free(document);
    }
}

static void check_bmp_embedding_data(const uint8_t *bmp, size_t bmp_size,
                                     const uint8_t *expected,
                                     size_t expected_size) {
    check_bmp_embedding_dims(bmp, bmp_size, 2u, 2u, expected, expected_size);
}

static void check_bmp_embedding(void) {
    uint8_t variant[sizeof(qw_test_bmp)];
    static const uint8_t bmp32_rgb[12] = {
        0x8f, 0x9f, 0xbf, 0xcb, 0xc7, 0xc3,
        0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    check_bmp_embedding_data(qw_test_bmp, sizeof(qw_test_bmp),
                             qw_test_bmp_rgb, sizeof(qw_test_bmp_rgb));
    /* Top-down 24-bit: negative height and top row stored first. */
    memcpy(variant, qw_test_bmp, sizeof(variant));
    variant[22] = 0xfeu;
    variant[23] = 0xffu;
    variant[24] = 0xffu;
    variant[25] = 0xffu;
    memcpy(variant + 54u, qw_test_bmp + 62u, 8u);
    memcpy(variant + 62u, qw_test_bmp + 54u, 8u);
    check_bmp_embedding_data(variant, sizeof(variant), qw_test_bmp_rgb,
                             sizeof(qw_test_bmp_rgb));
    /* 32-bit BI_RGB: mixed/partial alpha composites over white; all-opaque
     * rows keep exact BGR colors. */
    memcpy(variant, qw_test_bmp, sizeof(variant));
    variant[28] = 0x20u;
    variant[29] = 0x00u;
    {
        static const uint8_t bmp32_pixels[16] = {
            0x33, 0x22, 0x11, 0xff, 0x66, 0x55, 0x44, 0xff,
            0x80, 0x40, 0x20, 0x80, 0x10, 0x20, 0x30, 0x40};
        memcpy(variant + 54u, bmp32_pixels, sizeof(bmp32_pixels));
    }
    check_bmp_embedding_data(variant, sizeof(variant), bmp32_rgb,
                             sizeof(bmp32_rgb));
    {
        static const uint8_t bmp8[70] = {
            0x42, 0x4d, 0x46, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x3e, 0x00, 0x00, 0x00, 0x28, 0x00, 0x00, 0x00,
            0x02, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01,
            0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x33, 0x22, 0x11, 0x00, 0x66, 0x55, 0x44, 0x00, 0x01,
            0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00};
        static const uint8_t bmp8_rgb[12] = {
            0x11, 0x22, 0x33, 0x44, 0x55, 0x66,
            0x44, 0x55, 0x66, 0x11, 0x22, 0x33};
        check_bmp_embedding_data(bmp8, sizeof(bmp8), bmp8_rgb,
                                 sizeof(bmp8_rgb));
    }
    {
        static const uint8_t bmp4[70] = {
            0x42, 0x4d, 0x46, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x3e, 0x00, 0x00, 0x00, 0x28, 0x00, 0x00, 0x00,
            0x02, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01,
            0x00, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x33, 0x22, 0x11, 0x00, 0x66, 0x55, 0x44, 0x00, 0x10,
            0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00};
        static const uint8_t bmp4_rgb[12] = {
            0x11, 0x22, 0x33, 0x44, 0x55, 0x66,
            0x44, 0x55, 0x66, 0x11, 0x22, 0x33};
        check_bmp_embedding_data(bmp4, sizeof(bmp4), bmp4_rgb,
                                 sizeof(bmp4_rgb));
    }
    {
        static const uint8_t bmp1[70] = {
            0x42, 0x4d, 0x46, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x3e, 0x00, 0x00, 0x00, 0x28, 0x00, 0x00, 0x00,
            0x02, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01,
            0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x33, 0x22, 0x11, 0x00, 0x66, 0x55, 0x44, 0x00, 0x80,
            0x00, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00};
        static const uint8_t bmp1_rgb[12] = {
            0x11, 0x22, 0x33, 0x44, 0x55, 0x66,
            0x44, 0x55, 0x66, 0x11, 0x22, 0x33};
        check_bmp_embedding_data(bmp1, sizeof(bmp1), bmp1_rgb,
                                 sizeof(bmp1_rgb));
    }
    {
        static const uint8_t bmp_rle8[76] = {
            0x42, 0x4d, 0x4c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x3e, 0x00, 0x00, 0x00, 0x28, 0x00, 0x00, 0x00,
            0x02, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01,
            0x00, 0x08, 0x00, 0x01, 0x00, 0x00, 0x00, 0x0e, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x33, 0x22, 0x11, 0x00, 0x66, 0x55, 0x44, 0x00, 0x01,
            0x01, 0x01, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x01,
            0x00, 0x00, 0x00, 0x01};
        static const uint8_t bmp_rle8_rgb[12] = {
            0x11, 0x22, 0x33, 0x44, 0x55, 0x66,
            0x44, 0x55, 0x66, 0x11, 0x22, 0x33};
        check_bmp_embedding_data(bmp_rle8, sizeof(bmp_rle8), bmp_rle8_rgb,
                                 sizeof(bmp_rle8_rgb));
        /* Truncated RLE8 (no end-of-bitmap opcode) is rejected. */
        check_bmp_rejected(bmp_rle8, sizeof(bmp_rle8) - 2u);
    }
    {
        static const uint8_t bmp_rle8_delta[78] = {
            0x42, 0x4d, 0x4e, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x3e, 0x00, 0x00, 0x00, 0x28, 0x00, 0x00, 0x00,
            0x02, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01,
            0x00, 0x08, 0x00, 0x01, 0x00, 0x00, 0x00, 0x10, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x33, 0x22, 0x11, 0x00, 0x66, 0x55, 0x44, 0x00, 0x00,
            0x02, 0x01, 0x00, 0x01, 0x01, 0x00, 0x00, 0x01, 0x00,
            0x01, 0x01, 0x00, 0x00, 0x00, 0x01};
        static const uint8_t bmp_rle8_delta_rgb[12] = {
            0x11, 0x22, 0x33, 0x44, 0x55, 0x66,
            0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
        check_bmp_embedding_data(bmp_rle8_delta, sizeof(bmp_rle8_delta),
                                 bmp_rle8_delta_rgb,
                                 sizeof(bmp_rle8_delta_rgb));
    }
    {
        static const uint8_t bmp_rle8_absolute[80] = {
            0x42, 0x4d, 0x50, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x3e, 0x00, 0x00, 0x00, 0x28, 0x00, 0x00, 0x00,
            0x04, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01,
            0x00, 0x08, 0x00, 0x01, 0x00, 0x00, 0x00, 0x12, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x33, 0x22, 0x11, 0x00, 0x66, 0x55, 0x44, 0x00, 0x00,
            0x04, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04,
            0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01};
        static const uint8_t bmp_rle8_absolute_rgb[24] = {
            0x11, 0x22, 0x33, 0x44, 0x55, 0x66,
            0x11, 0x22, 0x33, 0x44, 0x55, 0x66,
            0x44, 0x55, 0x66, 0x44, 0x55, 0x66,
            0x11, 0x22, 0x33, 0x11, 0x22, 0x33};
        check_bmp_embedding_dims(bmp_rle8_absolute,
                                 sizeof(bmp_rle8_absolute), 4u, 2u,
                                 bmp_rle8_absolute_rgb,
                                 sizeof(bmp_rle8_absolute_rgb));
    }
    {
        static const uint8_t bmp_rle8_absolute_odd[72] = {
            0x42, 0x4d, 0x48, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x3e, 0x00, 0x00, 0x00, 0x28, 0x00, 0x00, 0x00,
            0x03, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
            0x00, 0x08, 0x00, 0x01, 0x00, 0x00, 0x00, 0x0a, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x33, 0x22, 0x11, 0x00, 0x66, 0x55, 0x44, 0x00, 0x00,
            0x03, 0x01, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x01};
        static const uint8_t bmp_rle8_absolute_odd_rgb[9] = {
            0x44, 0x55, 0x66, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
        check_bmp_embedding_dims(
            bmp_rle8_absolute_odd, sizeof(bmp_rle8_absolute_odd), 3u, 1u,
            bmp_rle8_absolute_odd_rgb, sizeof(bmp_rle8_absolute_odd_rgb));
    }
    {
        static const uint8_t bmp_rle4[72] = {
            0x42, 0x4d, 0x48, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x3e, 0x00, 0x00, 0x00, 0x28, 0x00, 0x00, 0x00,
            0x02, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01,
            0x00, 0x04, 0x00, 0x02, 0x00, 0x00, 0x00, 0x0a, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x33, 0x22, 0x11, 0x00, 0x66, 0x55, 0x44, 0x00, 0x02,
            0x10, 0x00, 0x00, 0x02, 0x01, 0x00, 0x00, 0x00, 0x01};
        static const uint8_t bmp_rle4_rgb[12] = {
            0x11, 0x22, 0x33, 0x44, 0x55, 0x66,
            0x44, 0x55, 0x66, 0x11, 0x22, 0x33};
        check_bmp_embedding_data(bmp_rle4, sizeof(bmp_rle4), bmp_rle4_rgb,
                                 sizeof(bmp_rle4_rgb));
    }
    {
        static const uint8_t bmp_rle4_absolute[72] = {
            0x42, 0x4d, 0x48, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x3e, 0x00, 0x00, 0x00, 0x28, 0x00, 0x00, 0x00,
            0x05, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
            0x00, 0x04, 0x00, 0x02, 0x00, 0x00, 0x00, 0x0a, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x33, 0x22, 0x11, 0x00, 0x66, 0x55, 0x44, 0x00, 0x00,
            0x05, 0x10, 0x10, 0x10, 0x00, 0x00, 0x00, 0x00, 0x01};
        static const uint8_t bmp_rle4_absolute_rgb[15] = {
            0x44, 0x55, 0x66, 0x11, 0x22, 0x33, 0x44, 0x55,
            0x66, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
        check_bmp_embedding_dims(
            bmp_rle4_absolute, sizeof(bmp_rle4_absolute), 5u, 1u,
            bmp_rle4_absolute_rgb, sizeof(bmp_rle4_absolute_rgb));
    }
    {
        static const uint8_t bmp_rle4_delta[72] = {
            0x42, 0x4d, 0x48, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x3e, 0x00, 0x00, 0x00, 0x28, 0x00, 0x00, 0x00,
            0x02, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01,
            0x00, 0x04, 0x00, 0x02, 0x00, 0x00, 0x00, 0x0a, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x33, 0x22, 0x11, 0x00, 0x66, 0x55, 0x44, 0x00, 0x00,
            0x02, 0x00, 0x01, 0x02, 0x01, 0x00, 0x00, 0x00, 0x01};
        static const uint8_t bmp_rle4_delta_rgb[12] = {
            0x11, 0x22, 0x33, 0x44, 0x55, 0x66,
            0x11, 0x22, 0x33, 0x11, 0x22, 0x33};
        check_bmp_embedding_data(bmp_rle4_delta, sizeof(bmp_rle4_delta),
                                 bmp_rle4_delta_rgb,
                                 sizeof(bmp_rle4_delta_rgb));
    }
    {
        static const uint8_t bmp_rle4_delta_x[76] = {
            0x42, 0x4d, 0x4c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x3e, 0x00, 0x00, 0x00, 0x28, 0x00, 0x00, 0x00,
            0x02, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01,
            0x00, 0x04, 0x00, 0x02, 0x00, 0x00, 0x00, 0x0e, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x33, 0x22, 0x11, 0x00, 0x66, 0x55, 0x44, 0x00, 0x00,
            0x02, 0x01, 0x00, 0x01, 0x10, 0x00, 0x00, 0x02, 0x01,
            0x00, 0x00, 0x00, 0x01};
        static const uint8_t bmp_rle4_delta_x_rgb[12] = {
            0x11, 0x22, 0x33, 0x44, 0x55, 0x66,
            0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
        check_bmp_embedding_data(bmp_rle4_delta_x,
                                 sizeof(bmp_rle4_delta_x),
                                 bmp_rle4_delta_x_rgb,
                                 sizeof(bmp_rle4_delta_x_rgb));
    }
    {
        static const uint8_t bmp_rle8_delta_y[74] = {
            0x42, 0x4d, 0x4a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x3e, 0x00, 0x00, 0x00, 0x28, 0x00, 0x00, 0x00,
            0x02, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01,
            0x00, 0x08, 0x00, 0x01, 0x00, 0x00, 0x00, 0x0c, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x33, 0x22, 0x11, 0x00, 0x66, 0x55, 0x44, 0x00, 0x00,
            0x02, 0x00, 0x01, 0x01, 0x00, 0x01, 0x01, 0x00, 0x00,
            0x00, 0x01};
        static const uint8_t bmp_rle8_delta_y_rgb[12] = {
            0x11, 0x22, 0x33, 0x44, 0x55, 0x66,
            0x11, 0x22, 0x33, 0x11, 0x22, 0x33};
        check_bmp_embedding_data(bmp_rle8_delta_y,
                                 sizeof(bmp_rle8_delta_y),
                                 bmp_rle8_delta_y_rgb,
                                 sizeof(bmp_rle8_delta_y_rgb));
    }
    {
        static const uint8_t bmp_bitfields16[74] = {
            0x42, 0x4d, 0x4a, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x42, 0x00, 0x00, 0x00, 0x28, 0x00, 0x00, 0x00,
            0x02, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01,
            0x00, 0x10, 0x00, 0x03, 0x00, 0x00, 0x00, 0x08, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0xf8, 0x00, 0x00, 0xe0, 0x07, 0x00, 0x00, 0x1f,
            0x00, 0x00, 0x00, 0x00, 0xf8, 0xe0, 0x07, 0x1f, 0x00,
            0xff, 0xff};
        static const uint8_t bmp_bitfields16_rgb[12] = {
            0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
            0xff, 0x00, 0x00, 0x00, 0xff, 0x00};
        check_bmp_embedding_data(bmp_bitfields16,
                                 sizeof(bmp_bitfields16),
                                 bmp_bitfields16_rgb,
                                 sizeof(bmp_bitfields16_rgb));
        {
            uint8_t overlap[sizeof(bmp_bitfields16)];
            memcpy(overlap, bmp_bitfields16, sizeof(overlap));
            overlap[58] = 0xf8u; /* G mask overlaps R/B masks */
            overlap[59] = 0x00u;
            overlap[60] = 0x00u;
            overlap[61] = 0x00u;
            check_bmp_rejected(overlap, sizeof(overlap));
        }
    }
    {
        static const uint8_t bmp_bitfields32[82] = {
            0x42, 0x4d, 0x52, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x42, 0x00, 0x00, 0x00, 0x28, 0x00, 0x00, 0x00,
            0x02, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x01,
            0x00, 0x20, 0x00, 0x03, 0x00, 0x00, 0x00, 0x10, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0xff, 0x00, 0x00, 0xff, 0x00, 0x00, 0xff,
            0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0x00, 0x00, 0xff,
            0x00, 0x00, 0xff, 0x00, 0x00, 0x00, 0xff, 0xff, 0xff,
            0xff};
        static const uint8_t bmp_bitfields32_rgb[12] = {
            0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
            0xff, 0x00, 0x00, 0x00, 0xff, 0x00};
        check_bmp_embedding_data(bmp_bitfields32,
                                 sizeof(bmp_bitfields32),
                                 bmp_bitfields32_rgb,
                                 sizeof(bmp_bitfields32_rgb));
    }
    {
        static const uint8_t bmp_bitfields32_v2[82] = {
            0x42, 0x4d, 0x52, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x42, 0x00, 0x00, 0x00, 0x34, 0x00, 0x00, 0x00,
            0x02, 0x00, 0x00, 0x00, 0xfe, 0xff, 0xff, 0xff, 0x01,
            0x00, 0x20, 0x00, 0x03, 0x00, 0x00, 0x00, 0x10, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0xff, 0x00, 0x00, 0xff, 0x00, 0x00, 0xff,
            0x00, 0x00, 0x00, 0xff, 0x00, 0x00, 0x00, 0xff, 0xff,
            0xff, 0xff, 0x00, 0x00, 0xff, 0x00, 0x00, 0xff, 0x00,
            0x00};
        static const uint8_t bmp_bitfields32_v2_rgb[12] = {
            0x00, 0x00, 0xff, 0xff, 0xff, 0xff,
            0xff, 0x00, 0x00, 0x00, 0xff, 0x00};
        check_bmp_embedding_data(bmp_bitfields32_v2,
                                 sizeof(bmp_bitfields32_v2),
                                 bmp_bitfields32_v2_rgb,
                                 sizeof(bmp_bitfields32_v2_rgb));
        {
            uint8_t alpha_mask[86];
            memset(alpha_mask, 0, sizeof(alpha_mask));
            memcpy(alpha_mask, bmp_bitfields32_v2,
                   sizeof(bmp_bitfields32_v2));
            alpha_mask[14] = 56u; /* V3 header: alpha mask at offset 66 */
            alpha_mask[10] = 70u; /* pixel offset after the alpha mask */
            alpha_mask[11] = 0u;
            alpha_mask[12] = 0u;
            alpha_mask[13] = 0u;
            memmove(alpha_mask + 70, bmp_bitfields32_v2 + 66, 16u);
            alpha_mask[66] = 0x00u;
            alpha_mask[67] = 0x00u;
            alpha_mask[68] = 0x00u;
            alpha_mask[69] = 0xffu; /* 0xff000000 alpha mask: rejected */
            check_bmp_rejected(alpha_mask, sizeof(alpha_mask));
        }
    }
    /* Strict PDF profile rejections keep the placeholder fallback: a 16-bit
     * BI_RGB image, a truncated header and a non-BM buffer must all stay off
     * the image XObject path. The RLE, BITFIELDS-overlap and V3-alpha-mask
     * rejections live next to their fixtures below. */
    {
        uint8_t truncated_header[20];
        uint8_t rgb16[sizeof(qw_test_bmp)];
        uint8_t non_bmp[sizeof(qw_test_bmp)];

        memcpy(truncated_header, qw_test_bmp, sizeof(truncated_header));
        check_bmp_rejected(truncated_header, sizeof(truncated_header));

        memcpy(rgb16, qw_test_bmp, sizeof(rgb16));
        rgb16[28] = 0x10u; /* bpp 16 with BI_RGB: rejected by the strict PDF set */
        rgb16[29] = 0x00u;
        check_bmp_rejected(rgb16, sizeof(rgb16));

        memcpy(non_bmp, qw_test_bmp, sizeof(non_bmp));
        non_bmp[0] = 'X';
        check_bmp_rejected(non_bmp, sizeof(non_bmp));
    }
}

static void check_writer_bookmarks(void) {
    QwError error;
    QwDocumentBuilder *builder;
    QwDocument *document;
    QwSection *section;
    QwBlock *block;
    QwBuffer output;
    int status = 0;

    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    CHECK(builder != NULL);
    if (builder == NULL) return;
    section = qw_builder_add_flow_section(builder);
    CHECK(section != NULL);
    block = section != NULL
                ? qw_flow_section_add_block(section, QW_BLOCK_HEADING)
                : NULL;
    CHECK(block != NULL);
    if (block != NULL) {
        block->heading_level = 1;
        add_run(builder, block, "Chapter One");
    }
    block = section != NULL
                ? qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH)
                : NULL;
    if (block != NULL) add_run(builder, block, "Body text.");
    block = section != NULL
                ? qw_flow_section_add_block(section, QW_BLOCK_PAGE_BREAK)
                : NULL;
    CHECK(block != NULL);
    block = section != NULL
                ? qw_flow_section_add_block(section, QW_BLOCK_HEADING)
                : NULL;
    if (block != NULL) {
        block->heading_level = 2;
        add_run(builder, block, "Section One");
    }
    block = section != NULL
                ? qw_flow_section_add_block(section, QW_BLOCK_HEADING)
                : NULL;
    if (block != NULL) {
        block->heading_level = 3;
        add_run(builder, block, "Detail");
    }
    block = section != NULL
                ? qw_flow_section_add_block(section, QW_BLOCK_PAGE_BREAK)
                : NULL;
    block = section != NULL
                ? qw_flow_section_add_block(section, QW_BLOCK_HEADING)
                : NULL;
    if (block != NULL) {
        block->heading_level = 1;
        add_run(builder, block, "Chapter Two");
    }
    document = qw_document_builder_finish(builder, &error);
    CHECK(document != NULL);
    if (document != NULL) {
        output = write_pdf(document, &status);
        CHECK(status == QW_STATUS_OK && output.size > 0u);
        CHECK(buffer_contains(&output, "/Type /Outlines"));
        CHECK(buffer_contains(&output, "/Count 4"));
        CHECK(buffer_contains(&output, "/Count 2"));
        CHECK(buffer_contains(&output, "/Count 1"));
        CHECK(buffer_contains(&output, "/Count 0"));
        CHECK(buffer_contains(&output, "/Title (Chapter One)"));
        CHECK(buffer_contains(&output, "/Title (Section One)"));
        CHECK(buffer_contains(&output, "/Title (Detail)"));
        CHECK(buffer_contains(&output, "/Title (Chapter Two)"));
        CHECK(buffer_contains(&output, "/Dest [3 0 R /Fit]"));
        CHECK(buffer_contains(&output, "/Dest [4 0 R /Fit]"));
        CHECK(buffer_contains(&output, "/Dest [5 0 R /Fit]"));
        CHECK(buffer_contains(&output, "/Prev "));
        CHECK(buffer_contains(&output, "/Next "));
        qw_buffer_free(&output);
        qw_document_free(document);
    }
    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    CHECK(builder != NULL);
    if (builder == NULL) return;
    section = qw_builder_add_flow_section(builder);
    block = section != NULL
                ? qw_flow_section_add_block(section, QW_BLOCK_HEADING)
                : NULL;
    if (block != NULL) {
        block->heading_level = 1;
        add_run(builder, block, "中文");
    }
    block = section != NULL
                ? qw_flow_section_add_block(section, QW_BLOCK_HEADING)
                : NULL;
    if (block != NULL) {
        block->heading_level = 1;
        add_run(builder, block, "A😀");
    }
    document = qw_document_builder_finish(builder, &error);
    CHECK(document != NULL);
    if (document != NULL) {
        output = write_pdf(document, &status);
        CHECK(status == QW_STATUS_OK && output.size > 0u);
        CHECK(buffer_contains(&output, "/Type /Outlines"));
        CHECK(buffer_contains(&output, "/Title <FEFF4E2D6587>"));
        CHECK(buffer_contains(&output, "/Title <FEFF0041D83DDE00>"));
        qw_buffer_free(&output);
        qw_document_free(document);
    }
}

int main(void) {
    QwError error;
    QwDocument *document;

    qw_error_clear(&error);
    CHECK(quirewise_pdf_register(&error) == QW_STATUS_OK);
    check_passthrough();
    check_passthrough_profiles();
    check_bmp_embedding();
    check_writer_bookmarks();
    document = build_document();
    CHECK(document != NULL);
    if (document != NULL) {
        check_roundtrip(document);
        qw_document_free(document);
    }
    check_list_geometry();
    check_long_paragraph_pagination();
    check_table_cell_wrapping();
    check_table_header_repeat();
    check_table_tall_row_splits();
    check_table_row_split_partial();
    check_table_row_split_orphan_guard();
    check_table_cell_hard_break();
    check_table_cell_blank_and_trailing_newlines();
    check_crlf_line_endings();
    check_code_tabs_and_lone_cr();
    check_figure_placeholder_alt_wrap();
    check_figure_placeholder_alt_grows();
    check_code_tabs_utf8_columns();
    check_figure_placeholder_alt_breaks();
    check_figure_placeholder_alt_tabs();
    check_figure_placeholder_empty_alt_fallback();
    check_table_cell_multi_run_text();
    check_captions();
    check_footnote_block();
    check_list_markers();
    check_quote_rule_height();
    check_quote_rule_multipage();
    check_list_marker_width();
    check_heading_keeps_with_body();
    check_heading_keeps_with_table();
    check_heading_chain_keeps_together();
    check_heading_wrapped_lines_reserved();
    check_code_block_wrapping();
    check_pdfa();
#ifdef QUIREWISE_PDF_USE_UNICODE_NORMALIZATION
    check_unicode_normalization();
#endif
    check_soft_masks();
#ifdef QUIREWISE_PDF_USE_UAX14_LINE_BREAK
    check_uax14_line_breaks();
    check_uax14_table_cell();
    check_uax14_figure_alt();
#endif
    if (g_failures != 0) {
        fprintf(stderr, "%d pdf writer check(s) failed\n", g_failures);
        return 1;
    }
    printf("quirewise_pdf_write: all checks passed\n");
    return 0;
}
