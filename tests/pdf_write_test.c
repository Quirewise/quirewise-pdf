/* PDF writer round-trip test over a hand-built Flow document. */

#include <stdio.h>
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
    document = build_document();
    CHECK(document != NULL);
    if (document != NULL) {
        check_roundtrip(document);
        qw_document_free(document);
    }
    check_pdfa();
    check_soft_masks();
    if (g_failures != 0) {
        fprintf(stderr, "%d pdf writer check(s) failed\n", g_failures);
        return 1;
    }
    printf("quirewise_pdf_write: all checks passed\n");
    return 0;
}
